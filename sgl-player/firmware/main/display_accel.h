#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DISPLAY_PPA_LYRICS = 1U << 0,
    DISPLAY_PPA_SCRIMS = 1U << 1,
    DISPLAY_PPA_COVER_SCALE = 1U << 2,
    DISPLAY_FULL_LYRIC_BACKDROP = 1U << 3,
};

struct sgl_surf;
struct sgl_area;

bool display_option(unsigned flag);
/* Update on the UI task. A settings caller should schedule app_force_full(). */
void display_set_options(unsigned flags);
unsigned display_options(void);

void display_ppa_frame(struct sgl_surf *surface, size_t buffer_bytes);
uint8_t *display_ppa_mask(struct sgl_surf *surface, const struct sgl_area *rect);
bool display_ppa_blend(struct sgl_surf *surface, const struct sgl_area *rect, uint32_t rgb, unsigned feature);
bool display_ppa_album_preview(struct sgl_surf *surface, const struct sgl_area *clip,
                               const struct sgl_area *rect, const uint8_t *pixels, unsigned side);

#ifdef __cplusplus
}
#endif
