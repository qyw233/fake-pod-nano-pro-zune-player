/*
 * SDL2 port layer for SGL - hello world demo (460 x 460, RGB565)
 *
 * Only 3 hooks are platform specific:
 *   flush_area -> memcpy into the SDL frame buffer
 *   sgl_fbdev_flush_ready() -> called when a slice has been consumed
 *   sgl_tick_inc() -> 5 ms periodic timer
 */

#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sgl.h>

#define CONFIG_SGL_PANEL_WIDTH          460
#define CONFIG_SGL_PANEL_HEIGHT         460
#define CONFIG_SGL_PANEL_BUFFER_LINE    92

static SDL_Renderer *m_renderer = NULL;
static SDL_Texture  *m_texture = NULL;
static bool frame_pending = false;

typedef struct sgl_port_sdl2 {
    SDL_Window  *m_window;
    SDL_TimerID  systick;
    SDL_TimerID  anim_systick;
    uint32_t     frame_count;
} sgl_port_sdl2_t;

#if (CONFIG_SGL_FBDEV_PIXEL_DEPTH == 32)
#define  SDL_PIXEL_FORMAT       SDL_PIXELFORMAT_ARGB8888
#elif (CONFIG_SGL_FBDEV_PIXEL_DEPTH == 24)
#define  SDL_PIXEL_FORMAT       SDL_PIXELFORMAT_BGR24
#elif (CONFIG_SGL_FBDEV_PIXEL_DEPTH == 16)
#define  SDL_PIXEL_FORMAT       SDL_PIXELFORMAT_RGB565
#elif (CONFIG_SGL_FBDEV_PIXEL_DEPTH == 8)
#define  SDL_PIXEL_FORMAT       SDL_PIXELFORMAT_RGB332
#endif

sgl_color_t sdl2_frame_buffer[CONFIG_SGL_PANEL_WIDTH * CONFIG_SGL_PANEL_HEIGHT];

static int sdl_create_window(SDL_Window **m_window, SDL_Renderer **m_renderer, const char *title)
{
    if (SDL_CreateWindowAndRenderer(CONFIG_SGL_PANEL_WIDTH, CONFIG_SGL_PANEL_HEIGHT,
                                    SDL_WINDOW_SHOWN, m_window, m_renderer) != 0) {
        return -1;
    }

    SDL_SetWindowTitle(*m_window, title);

    for (int i = 0; i < CONFIG_SGL_PANEL_WIDTH * CONFIG_SGL_PANEL_HEIGHT; i++) {
        sdl2_frame_buffer[i] = SGL_COLOR_WHITE;
    }

    SDL_SetRenderDrawColor(*m_renderer, 0, 0, 0, 255);
    SDL_RenderClear(*m_renderer);
    return 0;
}

static void flush_window_begin(void)
{
    if (m_texture == NULL) {
        m_texture = SDL_CreateTexture(m_renderer, SDL_PIXEL_FORMAT, SDL_TEXTUREACCESS_STREAMING,
                                      CONFIG_SGL_PANEL_WIDTH, CONFIG_SGL_PANEL_HEIGHT);
    }
}

static void flush_window_end(void)
{
    SDL_UpdateTexture(m_texture, NULL, sdl2_frame_buffer,
                      CONFIG_SGL_PANEL_WIDTH * sizeof(sgl_color_t));
    SDL_RenderCopy(m_renderer, m_texture, NULL, NULL);
    SDL_RenderPresent(m_renderer);
    frame_pending = false;
}

static uint32_t anim_systick(uint32_t interval, void *param)
{
    SGL_UNUSED(param);
    sgl_tick_inc(5);
    return interval;
}

static int mouse_event_interrupt(void *userdata, SDL_Event *event)
{
    SGL_UNUSED(userdata);
    /* input is taken straight from SDL by main.c: the gesture engine needs
     * down / move / up instead of SGL's click-only event. */
    SGL_UNUSED(event);
    return 0;
}

/* the settings screen dims the panel; on a real board this is the backlight PWM */
static int brightness_percent(void)
{
    extern int app_brightness(void);

    return app_brightness();
}

static void panel_flush_area(sgl_area_t *area, sgl_color_t *src)
{
    sgl_color_t *dest = sdl2_frame_buffer;
    int16_t w = area->x2 - area->x1 + 1;
    int16_t h = area->y2 - area->y1 + 1;
    int br = brightness_percent();

    dest += (area->x1 + area->y1 * CONFIG_SGL_PANEL_WIDTH);

    if (br >= 100) {
        for (int i = 0; i < h; i++) {
            memcpy(dest, src, (size_t)w * sizeof(sgl_color_t));
            dest += CONFIG_SGL_PANEL_WIDTH;
            src += w;
        }
    } else {
        for (int i = 0; i < h; i++) {
            for (int x = 0; x < w; x++) {
                sgl_color_t c = src[x];
                unsigned r = (unsigned)c.ch.red * (unsigned)br / 100u;
                unsigned g = (unsigned)c.ch.green * (unsigned)br / 100u;
                unsigned b = (unsigned)c.ch.blue * (unsigned)br / 100u;

                dest[x] = sgl_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
            }
            dest += CONFIG_SGL_PANEL_WIDTH;
            src += w;
        }
    }

    frame_pending = true;
    sgl_fbdev_flush_ready();
}

static sgl_color_t panel_buffer0[CONFIG_SGL_PANEL_WIDTH * CONFIG_SGL_PANEL_BUFFER_LINE];
static sgl_color_t panel_buffer1[CONFIG_SGL_PANEL_WIDTH * CONFIG_SGL_PANEL_BUFFER_LINE];

static void log_stdout(const char *str)
{
    printf("%s", str);
    fflush(stdout);
}

/* --- dump the current frame to a 24-bit BMP, useful on headless CI --- */
static void wr16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

void sgl_port_save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return;
    }

    const int w = CONFIG_SGL_PANEL_WIDTH;
    const int h = CONFIG_SGL_PANEL_HEIGHT;
    const int row = (w * 3 + 3) & ~3;
    const uint32_t data_size = (uint32_t)row * h;
    uint8_t hdr[54];

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B';
    hdr[1] = 'M';
    wr32(hdr + 2, 54 + data_size);
    wr32(hdr + 10, 54);
    wr32(hdr + 14, 40);
    wr32(hdr + 18, (uint32_t)w);
    wr32(hdr + 22, (uint32_t)h);
    wr16(hdr + 26, 1);
    wr16(hdr + 28, 24);
    wr32(hdr + 34, data_size);

    fwrite(hdr, 1, sizeof(hdr), f);

    uint8_t *line = (uint8_t *)malloc((size_t)row);
    if (line == NULL) {
        fclose(f);
        return;
    }

    for (int y = h - 1; y >= 0; y--) {
        uint8_t *p = line;
        for (int x = 0; x < w; x++) {
            sgl_color_t c = sdl2_frame_buffer[y * w + x];
            *p++ = (uint8_t)(c.ch.blue << 3);
            *p++ = (uint8_t)(c.ch.green << 2);
            *p++ = (uint8_t)(c.ch.red << 3);
        }
        memset(p, 0, (size_t)(row - w * 3));
        fwrite(line, 1, (size_t)row, f);
    }

    free(line);
    fclose(f);
}

sgl_port_sdl2_t *sgl_port_sdl2_init(void)
{
    sgl_port_sdl2_t *dev = NULL;

    sgl_fbinfo_t fbinfo = {
        .xres = CONFIG_SGL_PANEL_WIDTH,
        .yres = CONFIG_SGL_PANEL_HEIGHT,
        .flush_area = panel_flush_area,
        .buffer[0] = panel_buffer0,
        .buffer[1] = panel_buffer1,
        .buffer_size = SGL_ARRAY_SIZE(panel_buffer0),
    };

    sgl_logdev_register(log_stdout);
    sgl_fbdev_register(&fbinfo);

    dev = (sgl_port_sdl2_t *)malloc(sizeof(sgl_port_sdl2_t));
    if (dev == NULL) {
        return NULL;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        free(dev);
        return NULL;
    }

    if (sdl_create_window(&dev->m_window, &m_renderer, "SGL Player - 460x460") < 0) {
        free(dev);
        return NULL;
    }

    flush_window_begin();

    dev->systick = 0;
    dev->anim_systick = SDL_AddTimer(5, anim_systick, dev);
    dev->frame_count = 0;

    sgl_init();

    SDL_AddEventWatch(mouse_event_interrupt, NULL);

    return dev;
}

void sgl_port_sdl2_frame_present(void)
{
    if (frame_pending) {
        flush_window_end();
    }
}

void sgl_port_sdl2_deinit(sgl_port_sdl2_t *dev)
{
    if (dev != NULL) {
        if (dev->anim_systick != 0) {
            SDL_RemoveTimer(dev->anim_systick);
        }
        if (dev->systick != 0) {
            SDL_RemoveTimer(dev->systick);
        }
        free(dev);
    }

    if (m_texture != NULL) {
        SDL_DestroyTexture(m_texture);
        m_texture = NULL;
    }
    SDL_DestroyRenderer(m_renderer);
    m_renderer = NULL;
    SDL_Quit();
}
