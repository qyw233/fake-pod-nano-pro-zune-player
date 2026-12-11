/*
 * main.c - 460x460 SGL player demo, PC / SDL2.
 *
 * Mouse = finger: tap, long press, drag, swipe (left/right on the library
 * switches tabs, right on a page goes back, up on the artwork opens lyrics,
 * down closes it, drag on the right edge changes the volume).
 *
 * Keys (debug only):  space play/pause, n/p next/prev, c controls, l lyrics,
 * v volume, h back, Esc quit, F12 snapshot, 1 home.
 */
#include <SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sgl.h>

#include "app.h"
#include "assets.h"
#include "model.h"
#include "tour.h"
#include "ui.h"

typedef struct sgl_port_sdl2 sgl_port_sdl2_t;

sgl_port_sdl2_t *sgl_port_sdl2_init(void);
void sgl_port_sdl2_deinit(sgl_port_sdl2_t *dev);
void sgl_port_sdl2_frame_present(void);
void sgl_port_save_bmp(const char *path);

int main(int argc, char **argv)
{
    bool quit = false, once = false, do_tour = false, bench = false;
    bool shot_done = false, timing = false, do_test = false;
    const char *shot_path = "player.bmp";
    const char *assets_dir = "assets";
    const char *tour_prefix = "tour";
    int ref = 0, delay = 900, tour_gap = 110, pin_ms = -1, bench_frames = 0, tour_script = 0;
    uint64_t bench_ns = 0;
    uint32_t start_ms, last_ms;
    SDL_Event ev;
    sgl_port_sdl2_t *dev;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--once") == 0) once = true;
        else if (strcmp(argv[i], "--tour") == 0) do_tour = true;
        else if (strncmp(argv[i], "--tour-prefix=", 14) == 0) tour_prefix = argv[i] + 14;
        else if (strcmp(argv[i], "--bench") == 0) bench = true;
        else if (strcmp(argv[i], "--test") == 0) do_test = true;
        else if (strcmp(argv[i], "--timing") == 0) timing = true;
        else if (strncmp(argv[i], "--ref=", 6) == 0) ref = atoi(argv[i] + 6);
        else if (strncmp(argv[i], "--shot=", 7) == 0) shot_path = argv[i] + 7;
        else if (strncmp(argv[i], "--assets=", 9) == 0) assets_dir = argv[i] + 9;
        else if (strncmp(argv[i], "--delay=", 8) == 0) delay = atoi(argv[i] + 8);
        else if (strncmp(argv[i], "--pin=", 6) == 0) pin_ms = atoi(argv[i] + 6);
        else if (strncmp(argv[i], "--tour=", 7) == 0) { do_tour = true; tour_prefix = argv[i] + 7; }
        else if (strcmp(argv[i], "--tour2") == 0) { do_tour = true; tour_script = 1; }
        else if (strncmp(argv[i], "--tour-gap=", 11) == 0) tour_gap = atoi(argv[i] + 11);
    }
    if (ref > 0) pin_ms = (pin_ms < 0) ? 84000 : pin_ms;

    dev = sgl_port_sdl2_init();
    if (dev == NULL) {
        fprintf(stderr, "sgl_port_sdl2_init failed\n");
        return -1;
    }
    assets_init(assets_dir);
    model_init();
    if (app_init() == NULL) {
        fprintf(stderr, "app_init failed\n");
        return -1;
    }
    if (ref > 0) app_debug_state(ref);
    if (do_tour) tour_start(tour_script, tour_prefix, (uint32_t)tour_gap);

    app_force_full();
    sgl_task_handler();
    sgl_port_sdl2_frame_present();

    start_ms = last_ms = SDL_GetTicks();
    while (!quit) {
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT:
                quit = true;
                break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_ESCAPE) quit = true;
                else if (ev.key.keysym.sym == SDLK_F12) sgl_port_save_bmp(shot_path);
                else app_key(ev.key.keysym.sym);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) app_input_down(ev.button.x, ev.button.y);
                break;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.button == SDL_BUTTON_LEFT) app_input_up(ev.button.x, ev.button.y);
                break;
            case SDL_MOUSEMOTION:
                if (ev.motion.state & SDL_BUTTON_LMASK) app_input_move(ev.motion.x, ev.motion.y);
                break;
            case SDL_MOUSEWHEEL:
                app_input_wheel(-ev.wheel.y * 48);
                break;
            default:
                break;
            }
        }

        {
            uint32_t now = SDL_GetTicks();
            uint32_t dt = now - last_ms;

            last_ms = now;
            if (dt > 100) dt = 100;
            app_tick(dt);
            if (pin_ms >= 0) pl_debug_set_state(pin_ms, pl_is_playing());
        }

        app_refresh();

        uint64_t t0 = SDL_GetPerformanceCounter();
        sgl_task_handler();
        uint64_t render_ns = SDL_GetPerformanceCounter() - t0;
        sgl_port_sdl2_frame_present();

        if (bench) {
            bench_ns += render_ns;
            bench_frames++;
            if (bench_frames <= 120) app_force_full();
            else if (bench_frames == 120) {
                printf("[bench] full repaint : %.3f ms/frame\n",
                       (double)bench_ns / SDL_GetPerformanceFrequency() * 1000.0 / 120.0);
                bench_ns = 0;
                fflush(stdout);
            } else if (bench_frames <= 240) {
                pl_debug_set_state(pl_position_ms() + 1000, pl_is_playing());
                app_refresh();
            } else {
                printf("[bench] progress step: %.3f ms/frame\n",
                       (double)bench_ns / SDL_GetPerformanceFrequency() * 1000.0 / 120.0);
                printf("[bench] resident bytes : %u KB\n", app_asset_bytes() / 1024u);
                fflush(stdout);
                quit = true;
            }
        }

        if (do_tour && tour_poll(SDL_GetTicks())) {
            printf("[tour] done\n");
            fflush(stdout);
            quit = true;
        }

        if (do_test) {
            static int stage;
            uint32_t t = SDL_GetTicks() - start_ms;

            if (stage == 0 && t > 300) { app_input_down(100, 160); stage = 1; }
            else if (stage == 1 && t > 380) { app_input_up(100, 160); stage = 2; }
            else if (stage == 2 && t > 900) {
                printf("[test] view after tapping 'music': %d (depth %d)\n",
                       app_view_kind(), app_stack_depth());
                fflush(stdout);
                stage = 3;
                quit = true;
            }
        }

        if (!shot_done && SDL_GetTicks() - start_ms > (uint32_t)delay) {
            sgl_port_save_bmp(shot_path);
            printf("[ui] snapshot %s (view %d, depth %d, assets %u KB)\n", shot_path,
                   app_view_kind(), app_stack_depth(), app_asset_bytes() / 1024u);
            fflush(stdout);
            shot_done = true;
            if (once) quit = true;
        }

        SDL_Delay(4);
    }

    if (timing) {
        printf("[timing] assets %u KB\n", app_asset_bytes() / 1024u);
        fflush(stdout);
    }
    sgl_port_sdl2_deinit(dev);
    return 0;
}

