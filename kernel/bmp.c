
#include "bmp.h"
#include "ftfs.h"

#include <stdint.h>
#include <limits.h>

/* Reason for the last failure, for the shell `img` command. */
const char *bmp_last_error = "";
#define BMP_FAIL(msg) do { bmp_last_error = (msg); return 0; } while (0)

#define BMP_MAX_DIM 16384u

/* Little-endian readers */

static uint16_t bmp_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t bmp_u32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static int32_t bmp_i32(const uint8_t *p)
{
    return (int32_t)bmp_u32(p);
}

/* A colour channel described by a bit mask (BI_BITFIELDS, or the 16-bit default). */
struct bmp_chan {
    uint32_t mask;
    uint32_t shift;
    uint32_t max;       /* largest value the channel can hold; 0 = channel absent */
};

static void bmp_chan_init(struct bmp_chan *c, uint32_t mask)
{
    uint32_t shift = 0, v;

    c->mask = mask;
    c->shift = 0;
    c->max = 0;

    if (!mask)
        return;

    while (!((mask >> shift) & 1u))
        shift++;

    v = mask >> shift;
    c->shift = shift;
    c->max = v;         /* masks are contiguous runs of ones, so mask >> shift == 2^bits - 1 */
}

static uint8_t bmp_chan_get(const struct bmp_chan *c, uint32_t pixel)
{
    uint32_t v = (pixel & c->mask) >> c->shift;

    if (c->max == 255u)
        return (uint8_t)v;

    return (uint8_t)((v * 255u + c->max / 2u) / c->max);
}

/*
 * Decode an uncompressed Windows BMP.
 *
 * Supports:
 *   1, 4 and 8-bit palette images (BI_RGB)
 *   16-bit (555 by default, any masks with BI_BITFIELDS)
 *   24-bit BI_RGB
 *   32-bit BI_RGB (alpha ignored) and BI_BITFIELDS (alpha used when the file has an alpha mask)
 *   BITMAPINFOHEADER and larger DIB headers, top-down and bottom-up
 * Not supported: RLE4/RLE8, JPEG/PNG-in-BMP, OS/2 core headers.
 *
 * Output: 0xAARRGGBB pixels.
 */

int bmp_load(const uint8_t *data, uint32_t size,
             gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap)
{
    uint32_t pixel_offset, dib_size, compression, width, height, bpp;
    uint32_t row_size, pixel_count, row, col, colors_used, palette_count = 0;
    uint64_t calculated_row_size, required_size;
    int32_t signed_width, signed_height;
    uint16_t planes;

    const uint8_t *palette = 0;
    struct bmp_chan cr, cg, cb, ca;

    if (!data || !out || !pixels)
        BMP_FAIL("bmp: null argument");

    bmp_last_error = "";

    if (size < 54)
        BMP_FAIL("bmp: file too small");

    if (data[0] != 'B' || data[1] != 'M')
        BMP_FAIL("bmp: not a BMP (no BM signature)");

    pixel_offset = bmp_u32(data + 10);
    dib_size = bmp_u32(data + 14);

    if (dib_size < 40)
        BMP_FAIL("bmp: old OS/2 header not supported");

    if (dib_size > size - 14)
        BMP_FAIL("bmp: header runs past end of file");

    if (pixel_offset < 14 + dib_size || pixel_offset > size)
        BMP_FAIL("bmp: bad pixel data offset");

    signed_width = bmp_i32(data + 18);
    signed_height = bmp_i32(data + 22);

    planes = bmp_u16(data + 26);
    bpp = bmp_u16(data + 28);
    compression = bmp_u32(data + 30);
    colors_used = bmp_u32(data + 46);

    if (planes != 1)
        BMP_FAIL("bmp: planes is not 1");

    if (compression != 0 && compression != 3 && compression != 6)
        BMP_FAIL("bmp: compressed BMP (RLE/JPEG/PNG) not supported");

    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        BMP_FAIL("bmp: unsupported bits per pixel");

    if ((compression == 3 || compression == 6) && bpp != 16 && bpp != 32)
        BMP_FAIL("bmp: bitfields only valid for 16 or 32 bpp");

    if (signed_width <= 0 || signed_height == 0)
        BMP_FAIL("bmp: bad size");

    if (signed_height == INT32_MIN)
        BMP_FAIL("bmp: bad size");

    width = (uint32_t)signed_width;
    height = (uint32_t)(signed_height < 0 ? -signed_height : signed_height);

    if (width > BMP_MAX_DIM || height > BMP_MAX_DIM)
        BMP_FAIL("bmp: image too large");

    pixel_count = width * height;

    if (pixel_count > pixel_cap)
        BMP_FAIL("bmp: image bigger than the pixel buffer");

    /* Channel masks. */
    if (bpp == 16 || bpp == 32) {
        uint32_t mr, mg, mb, ma = 0;

        if (compression == 0) {
            if (bpp == 16) { mr = 0x7C00u; mg = 0x03E0u; mb = 0x001Fu; }
            else           { mr = 0x00FF0000u; mg = 0x0000FF00u; mb = 0x000000FFu; }
        } else {
            /* Masks sit right after a 40-byte header, or inside V2+ headers at the same place. */
            uint32_t need = (dib_size >= 52) ? 0u : 12u;

            if (14u + 40u + 12u > size || (dib_size == 40 && 14u + 40u + need > pixel_offset))
                BMP_FAIL("bmp: missing bitfield masks");

            mr = bmp_u32(data + 14 + 40);
            mg = bmp_u32(data + 14 + 44);
            mb = bmp_u32(data + 14 + 48);

            if (dib_size >= 56)
                ma = bmp_u32(data + 14 + 52);
            else if (compression == 6 && dib_size == 40 && 14u + 40u + 16u <= pixel_offset)
                ma = bmp_u32(data + 14 + 52);
        }

        bmp_chan_init(&cr, mr);
        bmp_chan_init(&cg, mg);
        bmp_chan_init(&cb, mb);
        bmp_chan_init(&ca, ma);

        if (!cr.max || !cg.max || !cb.max)
            BMP_FAIL("bmp: empty colour mask");
    }

    /* Palette for 1/4/8 bpp. */
    if (bpp <= 8) {
        uint32_t maxcols = 1u << bpp;
        uint32_t pal_off = 14u + dib_size;

        palette_count = colors_used ? colors_used : maxcols;
        if (palette_count > maxcols)
            palette_count = maxcols;

        if (pal_off + palette_count * 4u > pixel_offset)
            BMP_FAIL("bmp: palette runs past pixel data");

        palette = data + pal_off;
    }

    /* BMP rows are padded to four-byte boundaries. */
    calculated_row_size = (((uint64_t)width * bpp + 31u) / 32u) * 4u;

    if (calculated_row_size > UINT32_MAX)
        BMP_FAIL("bmp: bad row size");

    row_size = (uint32_t)calculated_row_size;
    required_size = (uint64_t)row_size * height;

    if (required_size > size - pixel_offset)
        BMP_FAIL("bmp: file is truncated (pixel data shorter than header says)");

    for (row = 0; row < height; row++) {
        uint32_t output_row = (signed_height < 0) ? row : height - 1u - row;
        const uint8_t *src = data + pixel_offset + row * row_size;
        uint32_t *dst = pixels + output_row * width;

        for (col = 0; col < width; col++) {
            uint8_t r, g, b, a = 255;

            if (bpp == 24) {
                const uint8_t *p = src + col * 3u;

                b = p[0]; g = p[1]; r = p[2];
            }
            else if (bpp == 32) {
                uint32_t v = bmp_u32(src + col * 4u);

                r = bmp_chan_get(&cr, v);
                g = bmp_chan_get(&cg, v);
                b = bmp_chan_get(&cb, v);
                if (ca.max)
                    a = bmp_chan_get(&ca, v);
            }
            else if (bpp == 16) {
                uint32_t v = bmp_u16(src + col * 2u);

                r = bmp_chan_get(&cr, v);
                g = bmp_chan_get(&cg, v);
                b = bmp_chan_get(&cb, v);
                if (ca.max)
                    a = bmp_chan_get(&ca, v);
            }
            else {
                uint32_t idx;
                const uint8_t *e;

                if (bpp == 8)
                    idx = src[col];
                else if (bpp == 4)
                    idx = (col & 1u) ? (src[col >> 1] & 0x0Fu) : (src[col >> 1] >> 4);
                else
                    idx = (src[col >> 3] >> (7u - (col & 7u))) & 1u;

                if (idx >= palette_count) {
                    r = g = b = 0;                    /* out-of-range index: black */
                } else {
                    e = palette + idx * 4u;
                    b = e[0]; g = e[1]; r = e[2];
                }
            }

            dst[col] = ((uint32_t)a << 24) |
                       ((uint32_t)r << 16) |
                       ((uint32_t)g << 8) |
                       (uint32_t)b;
        }
    }

    out->w = (int)width;
    out->h = (int)height;
    out->px = pixels;

    return 1;
}

/* Drawing */

int bmp_draw(const uint8_t *data, uint32_t size,
             int x, int y,
             uint32_t *pixels, uint32_t pixel_cap)
{
    gfx_image image;

    if (!bmp_load(data, size, &image, pixels, pixel_cap))
        return 0;

    gfx_blit(&image, x, y);
    return 1;
}

int bmp_draw_scaled(const uint8_t *data, uint32_t size,
                    int x, int y, int w, int h,
                    uint32_t *pixels, uint32_t pixel_cap)
{
    gfx_image image;

    if (w <= 0 || h <= 0)
        return 0;

    if (!bmp_load(data, size, &image, pixels, pixel_cap))
        return 0;

    gfx_blit_scaled(&image, x, y, w, h);
    return 1;
}

/* FTFS integration */

static int bmp_read_file(const char *path,
                         uint8_t *file_buffer,
                         uint32_t file_cap,
                         uint32_t *file_size)
{
    u32 size;
    int is_dir;
    int result;

    if (!path || !file_buffer || !file_size)
        return 0;

    if (ftfs_stat(path, &size, &is_dir) != FTFS_OK) {
        bmp_last_error = "bmp: file not found";
        return 0;
    }

    if (is_dir || size > file_cap) {
        bmp_last_error = "bmp: not a file, or bigger than the file buffer";
        return 0;
    }

    result = ftfs_read_path(path, file_buffer, file_cap);

    if (result < 0 || (uint32_t)result != size) {
        bmp_last_error = "bmp: read error";
        return 0;
    }

    *file_size = size;
    return 1;
}

int bmp_draw_file(const char *path, int x, int y,
                  uint8_t *file_buffer, uint32_t file_cap,
                  uint32_t *pixels, uint32_t pixel_cap)
{
    uint32_t file_size;

    if (!bmp_read_file(path, file_buffer, file_cap, &file_size))
        return 0;

    return bmp_draw(file_buffer, file_size,
                    x, y, pixels, pixel_cap);
}

int bmp_draw_file_scaled(const char *path,
                         int x, int y, int w, int h,
                         uint8_t *file_buffer, uint32_t file_cap,
                         uint32_t *pixels, uint32_t pixel_cap)
{
    uint32_t file_size;

    if (!bmp_read_file(path, file_buffer, file_cap, &file_size))
        return 0;

    return bmp_draw_scaled(file_buffer, file_size,
                           x, y, w, h,
                           pixels, pixel_cap);
}
