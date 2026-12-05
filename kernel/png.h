
#ifndef PNG_H
#define PNG_H

#include <stdint.h>
#include "graphics.h"

/*
 * work must hold:
 *   concatenated IDAT data + decompressed scanlines.
 *
 * The required size depends on the PNG dimensions and compressed size.
 * All memory is supplied by the caller.
 */

int png_load(const uint8_t *data, uint32_t size,
             gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap);

int png_draw(const uint8_t *data, uint32_t size,
             int x, int y,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap);

int png_draw_scaled(const uint8_t *data, uint32_t size,
                    int x, int y, int w, int h,
                    uint32_t *pixels, uint32_t pixel_cap,
                    uint8_t *work, uint32_t work_cap);

int png_draw_file(const char *path, int x, int y,
                  uint8_t *file_buffer, uint32_t file_cap,
                  uint32_t *pixels, uint32_t pixel_cap,
                  uint8_t *work, uint32_t work_cap);

int png_draw_file_scaled(const char *path,
                         int x, int y, int w, int h,
                         uint8_t *file_buffer, uint32_t file_cap,
                         uint32_t *pixels, uint32_t pixel_cap,
                         uint8_t *work, uint32_t work_cap);

#endif
