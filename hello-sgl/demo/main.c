/*
 * SGL hello world on PC (SDL2 simulator), 460 x 460, RGB565.
 *
 * Mouse = touch.  ESC or the window close button quits.
 * A BMP snapshot is written to hello_460x460.bmp shortly after startup.
 */

#include <SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <sgl.h>
#include <sgl_font.h>

#define PANEL_W 460
#define PANEL_H 460

typedef struct sgl_port_sdl2 sgl_port_sdl2_t;

sgl_port_sdl2_t *sgl_port_sdl2_init(void);
void sgl_port_sdl2_deinit(sgl_port_sdl2_t *dev);
void sgl_port_sdl2_frame_present(void);
void sgl_port_save_bmp(const char *path);

static sgl_obj_t *g_counter;
static int g_clicks;

static void on_button_clicked(sgl_event_t *e)
{
    if (e->type != SGL_EVENT_CLICKED) {
        return;
    }

    g_clicks++;
    {
        static char count_buf[32];
        snprintf(count_buf, sizeof(count_buf), "clicks: %d", g_clicks);
        sgl_label_set_text(g_counter, count_buf);
    }
    printf("[ui] button clicked, count = %d\n", g_clicks);
    fflush(stdout);
}

static sgl_obj_t *make_label(sgl_obj_t *parent, int x, int y, int w, int h,
                             const char *text, const sgl_font_t *font,
                             sgl_color_t color)
{
    sgl_obj_t *l = sgl_label_create(parent);

    sgl_obj_set_pos(l, (int16_t)x, (int16_t)y);
    sgl_obj_set_size(l, (int16_t)w, (int16_t)h);
    sgl_label_set_font(l, font);
    sgl_label_set_text_align(l, SGL_ALIGN_CENTER);
    sgl_label_set_text(l, text);
    sgl_label_set_text_color(l, color);

    return l;
}

int main(int argc, char **argv)
{
    bool quit = false;
    bool snapshot_done = false;
    bool autoclick = false;
    bool clicked_done = false;
    bool clicked_shot = false;
    uint32_t start_ms;
    SDL_Event ev;
    sgl_port_sdl2_t *dev;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--autoclick") == 0) {
            autoclick = true;
        }
    }

    dev = sgl_port_sdl2_init();
    if (dev == NULL) {
        fprintf(stderr, "sgl_port_sdl2_init failed\n");
        return -1;
    }

    printf("SGL screen: %d x %d, color depth %d bpp\n",
           SGL_SCREEN_WIDTH, SGL_SCREEN_HEIGHT, CONFIG_SGL_FBDEV_PIXEL_DEPTH);

    sgl_obj_t *scr = sgl_screen_act();

    /* page background */
    sgl_obj_t *bg = sgl_rect_create(scr);
    sgl_obj_set_pos(bg, 0, 0);
    sgl_obj_set_size(bg, PANEL_W, PANEL_H);
    sgl_rect_set_color(bg, sgl_rgb(0xF3, 0xF6, 0xFB));
    sgl_rect_set_radius(bg, 0);
    sgl_rect_set_border_width(bg, 0);

    /* top accent bar */
    sgl_obj_t *bar = sgl_rect_create(scr);
    sgl_obj_set_pos(bar, 0, 0);
    sgl_obj_set_size(bar, PANEL_W, 6);
    sgl_rect_set_color(bar, sgl_rgb(0x25, 0x63, 0xEB));
    sgl_rect_set_radius(bar, 0);
    sgl_rect_set_border_width(bar, 0);

    /* white card */
    sgl_obj_t *card = sgl_rect_create(scr);
    sgl_obj_set_pos(card, 40, 74);
    sgl_obj_set_size(card, 380, 330);
    sgl_rect_set_color(card, sgl_rgb(0xFF, 0xFF, 0xFF));
    sgl_rect_set_radius(card, 18);
    sgl_rect_set_border_width(card, 1);
    sgl_rect_set_border_color(card, sgl_rgb(0xE2, 0xE8, 0xF0));

    /* title / subtitle */
    make_label(scr, 0, 108, PANEL_W, 52, "Hello, SGL!", &consolas32, sgl_rgb(0x11, 0x18, 0x27));
    make_label(scr, 0, 164, PANEL_W, 26,
               "Small Graphics Library on PC - SDL2", &consolas14, sgl_rgb(0x6B, 0x72, 0x80));

    /* button */
    sgl_obj_t *btn = sgl_button_create(scr);
    sgl_obj_set_pos(btn, 130, 210);
    sgl_obj_set_size(btn, 200, 56);
    sgl_button_set_radius(btn, 14);
    sgl_button_set_color(btn, sgl_rgb(0x25, 0x63, 0xEB));
    sgl_button_set_border_width(btn, 0);
    sgl_button_set_font(btn, &consolas23);
    sgl_button_set_text_color(btn, sgl_rgb(0xFF, 0xFF, 0xFF));
    sgl_button_set_text(btn, "Click me  +1");
    sgl_obj_set_event_cb(btn, on_button_clicked, NULL);

    /* counter */
    g_counter = make_label(scr, 0, 282, PANEL_W, 36, "clicks: 0",
                           &consolas23, sgl_rgb(0x25, 0x63, 0xEB));

    /* divider */
    sgl_obj_t *line = sgl_rect_create(scr);
    sgl_obj_set_pos(line, 190, 330);
    sgl_obj_set_size(line, 80, 2);
    sgl_rect_set_color(line, sgl_rgb(0xE5, 0xE7, 0xEB));
    sgl_rect_set_radius(line, 1);
    sgl_rect_set_border_width(line, 0);

    /* footer hint */
    make_label(scr, 0, 344, PANEL_W, 24,
               "460 x 460  |  mouse = touch  |  ESC to quit",
               &consolas14, sgl_rgb(0x9C, 0xA3, 0xAF));

    /* make sure the whole screen is painted once at startup */
    sgl_obj_set_dirty(scr);

    start_ms = SDL_GetTicks();

    while (!quit) {
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                quit = true;
            } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
                quit = true;
            }
        }

        sgl_task_handler();
        sgl_port_sdl2_frame_present();

        if (!snapshot_done && SDL_GetTicks() - start_ms > 1200) {
            sgl_port_save_bmp("hello_460x460.bmp");
            printf("[ui] snapshot written: hello_460x460.bmp\n");
            snapshot_done = true;
        }

        /* --autoclick: exercise the SGL event path without OS input injection */
        if (autoclick && !clicked_done && SDL_GetTicks() - start_ms > 1500) {
            sgl_event_pos_input(230, 238, true);
            SDL_Delay(60);
            sgl_event_pos_input(230, 238, false);
            clicked_done = true;
            printf("[ui] autoclick sent at (230,238)\n");
            fflush(stdout);
        }

        if (autoclick && clicked_done && !clicked_shot && SDL_GetTicks() - start_ms > 1900) {
            sgl_port_save_bmp("hello_clicked.bmp");
            printf("[ui] snapshot written: hello_clicked.bmp\n");
            fflush(stdout);
            clicked_shot = true;
        }

        SDL_Delay(5);
    }

    sgl_port_sdl2_deinit(dev);
    return 0;
}
