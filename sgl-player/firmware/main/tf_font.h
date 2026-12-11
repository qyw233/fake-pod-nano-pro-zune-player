#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void unicode_font_open_tf(void);
void tf_font_open(const uint8_t *embedded, size_t embedded_bytes, size_t file_bytes);
/* The returned buffer is reused on the next read by the UI task. */
const uint8_t *tf_font_read_page(uint32_t offset, size_t bytes);
bool tf_font_redraw_due(void);

#ifdef __cplusplus
}
#endif
