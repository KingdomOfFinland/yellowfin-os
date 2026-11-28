#ifndef IMG_H
#define IMG_H

#include "graphics.h"

/*
 * Image loader: BMP and PNG from FTFS into a gfx_image (0xAARRGGBB pixels).
 *
 * Fixed buffers (add these to the memory map):
 *   0x02800000  file buffer   4 MiB
 *   0x02C00000  pixel buffer  8 MiB  (2,097,152 pixels, e.g. 1920x1092)
 *   0x03400000  PNG work area 16 MiB (compressed + inflated data)
 *   ends at 0x04400000 (68 MiB), so QEMU needs -m 128M or more.
 *
 * The gfx_image returned by img_load() points into the pixel buffer and is only
 * valid until the next img_load() call.
 */
#ifndef IMG_FILE_ADDR
#define IMG_FILE_ADDR   0x02800000u
#endif
#ifndef IMG_PIXEL_ADDR
#define IMG_PIXEL_ADDR  0x02C00000u
#endif
#ifndef IMG_WORK_ADDR
#define IMG_WORK_ADDR   0x03400000u
#endif

#define IMG_FILE_CAP    (4u  * 1024u * 1024u)
#define IMG_PIXEL_CAP   (2u * 1024u * 1024u)          /* pixels, not bytes */
#define IMG_WORK_CAP    (16u * 1024u * 1024u)

int         img_load(const char *path, gfx_image *out);   /* 1 = ok, 0 = failed (see img_error) */
const char *img_error(void);                              /* reason for the last failure */
const char *img_format(void);                             /* "BMP" or "PNG" after a load */

/* Print "path: PNG 64x64 (6644 bytes)" style info through print(), or the error. Returns 1 on success. */
int         img_describe(const char *path, void (*print)(const char *));

/* Draw the image centred on a cleared screen, scaled down to fit. Needs the VBE graphics mode. */
int         img_show(const char *path);

#endif
