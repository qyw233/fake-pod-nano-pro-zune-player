#include "assets.h"
#include "flash_assets.h"

extern const uint8_t sgl_unicode_start[], sgl_unicode_end[];

const uint8_t *assets_unicode_font(size_t *bytes)
{
    *bytes = (uintptr_t)sgl_unicode_end - (uintptr_t)sgl_unicode_start;
    return sgl_unicode_start;
}

#define FLASH_ASSET(id, width, height) \
    extern const uint8_t sgl_bits_##id[], sgl_low_##id[];
#include "flash_index.inc"
#undef FLASH_ASSET

static const sgl_pixmap_t images[ASSET_COUNT] = {
#define FLASH_ASSET(id, w, h) \
    [id] = { .width = w, .height = h, .format = SGL_PIXMAP_FMT_RGB565, \
             .bitmap.array = sgl_bits_##id },
#include "flash_index.inc"
#undef FLASH_ASSET
};

const sgl_pixmap_t *asset_use(int id)
{
    return (unsigned)id < ASSET_COUNT && images[id].bitmap.array ? &images[id] : NULL;
}

const uint8_t *assets_home_rgb888_low_bits(int id)
{
    static const uint8_t *const low_bits[ASSET_COUNT] = {
#define FLASH_ASSET(id, w, h) [id] = sgl_low_##id,
#include "flash_index.inc"
#undef FLASH_ASSET
    };
    return (unsigned)id < ASSET_COUNT ? low_bits[id] : NULL;
}

uint32_t assets_loaded_bytes(void)
{
    return 0;
}
