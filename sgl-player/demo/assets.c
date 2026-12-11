/*
 * assets.c - RGB565 asset cache for the PC (SDL2) build.
 *
 * Covers are big (460x460 = 423 KB, 200x200 = 80 KB), so the cache keeps only
 * what the page in front of the user needs: assets_set() is called once per
 * frame with the ids the current (and, during a page transition, the previous)
 * view draws, and everything else is freed. On the ESP32 the same .bin files
 * are embedded as read-only, flash-mapped bitmaps.
 */
#include "assets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sgl_pixmap_t s_pix[ASSET_COUNT];
static uint8_t     *s_data[ASSET_COUNT];
static const char  *s_dir = "assets";
static uint32_t     s_loaded_bytes;
static uint32_t     s_loads;
static uint8_t     *s_unicode_font;
static size_t       s_unicode_font_bytes;

static size_t asset_bytes(int id)
{
    return (size_t)asset_table[id].w * asset_table[id].h * 2u;
}

static bool load(int id)
{
    char path[512];
    size_t bytes = asset_bytes(id);
    FILE *f;
    uint8_t *buf;

    snprintf(path, sizeof(path), "%s/%s", s_dir, asset_table[id].file);
    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "[assets] missing %s\n", path);
        return false;
    }
    buf = (uint8_t *)malloc(bytes);
    if (buf == NULL || fread(buf, 1, bytes, f) != bytes) {
        fprintf(stderr, "[assets] short read %s\n", path);
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);

    s_data[id] = buf;
    s_loaded_bytes += (uint32_t)bytes;
    s_loads++;
    memset(&s_pix[id], 0, sizeof(s_pix[id]));
    s_pix[id].width  = asset_table[id].w;
    s_pix[id].height = asset_table[id].h;
    s_pix[id].format = SGL_PIXMAP_FMT_RGB565;
    s_pix[id].bitmap.array = buf;
    return true;
}

static void unload(int id)
{
    if (s_data[id] == NULL) return;
    s_loaded_bytes -= (uint32_t)asset_bytes(id);
    free(s_data[id]);
    s_data[id] = NULL;
    s_pix[id].bitmap.array = NULL;
}

void assets_init(const char *dir)
{
    if (dir != NULL) s_dir = dir;
    if (s_unicode_font == NULL) {
        char path[512];
        snprintf(path, sizeof(path), "%s/unicode_outlines.bin", s_dir);
        FILE *file = fopen(path, "rb");
        if (file != NULL) {
            if (fseek(file, 0, SEEK_END) == 0) {
                const long bytes = ftell(file);
                if (bytes > 0 && fseek(file, 0, SEEK_SET) == 0) {
                    uint8_t *data = malloc((size_t)bytes);
                    if (data != NULL && fread(data, 1, (size_t)bytes, file) == (size_t)bytes) {
                        s_unicode_font = data;
                        s_unicode_font_bytes = (size_t)bytes;
                    } else {
                        free(data);
                    }
                }
            }
            fclose(file);
        }
    }
    s_loaded_bytes = 0;
    s_loads = 0;
    for (int i = 0; i < ASSET_COUNT; i++) {
        s_data[i] = NULL;
        memset(&s_pix[i], 0, sizeof(s_pix[i]));
    }
}

const uint8_t *assets_unicode_font(size_t *bytes)
{
    *bytes = s_unicode_font_bytes;
    return s_unicode_font;
}

const sgl_pixmap_t *asset_use(int id)
{
    if (id < 0 || id >= ASSET_COUNT) return NULL;
    if (s_data[id] == NULL && !load(id)) return NULL;
    return &s_pix[id];
}

void assets_set(const int *ids, int n)
{
    bool keep[ASSET_COUNT];

    memset(keep, 0, sizeof(keep));
    for (int i = 0; i < n; i++)
        if (ids[i] >= 0 && ids[i] < ASSET_COUNT) keep[ids[i]] = true;

    for (int i = 0; i < ASSET_COUNT; i++) {
        if (keep[i] && s_data[i] == NULL) load(i);
        else if (!keep[i] && s_data[i] != NULL) unload(i);
    }
}

void assets_clear(void)
{
    for (int i = 0; i < ASSET_COUNT; i++) unload(i);
}

uint32_t assets_loaded_bytes(void) { return s_loaded_bytes; }
