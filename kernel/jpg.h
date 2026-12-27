#ifndef JPG_H
#define JPG_H

#include <stdint.h>
#include "graphics.h"

/* Baseline JPEG (grey or YCbCr). Returns 1 on success, else see jpg_last_error.
   work holds the decoded colour planes: about 3 bytes per pixel at most. */
int jpg_load(const uint8_t *data, uint32_t size, gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap);

extern const char *jpg_last_error;

#endif