
#ifndef BMP_H
#define BMP_H

#include <stdint.h>
#include "graphics.h"

/* Returns 1 on success, 0 on invalid or unsupported BMP.
   pixels is caller-owned storage for decoded 0xAARRGGBB pixels.
   pixel_cap is measured in pixels, not bytes. */
int bmp_load(const uint8_t *data, uint32_t size,
             gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap);

/* Decode and draw at native size. */
int bmp_draw(const uint8_t *data, uint32_t size,
             int x, int y,
             uint32_t *pixels, uint32_t pixel_cap);

/* Decode and draw scaled to the requested dimensions. */
int bmp_draw_scaled(const uint8_t *data, uint32_t size,
                    int x, int y, int w, int h,
                    uint32_t *pixels, uint32_t pixel_cap);

/* Load a BMP stored in FTFS.
   Both buffers are supplied by the caller. */
int bmp_draw_file(const char *path, int x, int y,
                  uint8_t *file_buffer, uint32_t file_cap,
                  uint32_t *pixels, uint32_t pixel_cap);

int bmp_draw_file_scaled(const char *path,
                         int x, int y, int w, int h,
                         uint8_t *file_buffer, uint32_t file_cap,
                         uint32_t *pixels, uint32_t pixel_cap);

#endif
