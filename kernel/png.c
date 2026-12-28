#include "png.h"
#include "ftfs.h"
#include "miniz_tinfl.h"

#include <stdint.h>
#include <stddef.h>

#define PNG_SIG_SIZE 8u
#define PNG_MAX_DIM  16384u     /* width and height limit; keeps every size calculation inside 32 bits */

/* Reason for the last failure, for the shell `img` command. */
const char *png_last_error = "";
#define PNG_FAIL(msg) do { png_last_error = (msg); return 0; } while (0)

static const uint8_t png_signature[8] = {
    137, 80, 78, 71, 13, 10, 26, 10
};

static uint32_t png_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static uint16_t png_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int png_type(const uint8_t *p, const char *s)
{
    return p[0] == (uint8_t)s[0] &&
           p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] &&
           p[3] == (uint8_t)s[3];
}

static uint32_t png_crc_table[256];
static int png_crc_ready;

static void png_crc_init(void)
{
    uint32_t n, k, c;

    for (n = 0; n < 256; n++) {
        c = n;
        for (k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        png_crc_table[n] = c;
    }
    png_crc_ready = 1;
}

static uint32_t png_crc_update(uint32_t crc,
                               const uint8_t *data,
                               uint32_t size)
{
    uint32_t i;

    if (!png_crc_ready)
        png_crc_init();

    for (i = 0; i < size; i++)
        crc = png_crc_table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);

    return crc;
}

static uint32_t png_crc(const uint8_t *type,
                        const uint8_t *data,
                        uint32_t size)
{
    uint32_t crc = 0xFFFFFFFFu;

    crc = png_crc_update(crc, type, 4);
    crc = png_crc_update(crc, data, size);

    return crc ^ 0xFFFFFFFFu;
}

static uint8_t png_paeth(uint8_t a, uint8_t b, uint8_t c)
{
    int p  = (int)a + (int)b - (int)c;
    int pa = p - (int)a;
    int pb = p - (int)b;
    int pc = p - (int)c;

    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;

    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

/* Adam7 pass geometry. Without interlacing there is a single pass covering everything. */
static const uint8_t adam_x0[7] = { 0, 4, 0, 2, 0, 1, 0 };
static const uint8_t adam_y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
static const uint8_t adam_dx[7] = { 8, 8, 4, 4, 2, 2, 1 };
static const uint8_t adam_dy[7] = { 8, 8, 8, 4, 4, 2, 2 };

/*
 * Parse PNG chunks, validate their CRCs, and collect metadata.
 * IDAT bytes are counted here and copied in a second pass.
 */

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t idat_size;
    uint32_t row_bytes;
    uint32_t raw_size;

    uint8_t color_type;
    uint8_t channels;
    uint8_t depth;          /* bits per sample: 1, 2, 4, 8 or 16 */
    uint8_t interlace;      /* 0 = none, 1 = Adam7 */
    uint32_t bpp;           /* bytes per pixel for filtering, at least 1 */

    uint8_t palette[256][3];
    uint8_t palette_alpha[256];
    uint32_t palette_argb[256];     /* filled just before pixel conversion */
    uint32_t palette_count;
    uint32_t alpha_count;

    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];

    int has_transparent_gray;
    int has_transparent_rgb;
    int has_ihdr;
    int has_plte;
    int has_trns;
    int has_idat;
    int idat_ended;
    int has_iend;
} png_info;

static void png_pass_size(const png_info *info, uint32_t pass,
                          uint32_t *pw, uint32_t *ph)
{
    if (!info->interlace) {
        *pw = info->width;
        *ph = info->height;
        return;
    }

    *pw = (info->width  > adam_x0[pass])
        ? (info->width  - adam_x0[pass] + adam_dx[pass] - 1u) / adam_dx[pass] : 0u;
    *ph = (info->height > adam_y0[pass])
        ? (info->height - adam_y0[pass] + adam_dy[pass] - 1u) / adam_dy[pass] : 0u;
}

static int png_parse(const uint8_t *data, uint32_t size,
                     png_info *info)
{
    uint32_t pos = PNG_SIG_SIZE;

    if (!data || !info || size < PNG_SIG_SIZE)
        PNG_FAIL("png: file too small");

    if (data[0] != png_signature[0] ||
        data[1] != png_signature[1] ||
        data[2] != png_signature[2] ||
        data[3] != png_signature[3] ||
        data[4] != png_signature[4] ||
        data[5] != png_signature[5] ||
        data[6] != png_signature[6] ||
        data[7] != png_signature[7])
        PNG_FAIL("png: not a PNG (bad signature)");

    /* Initialize metadata and palette alpha. */
    {
        uint32_t i;

        for (i = 0; i < sizeof(*info); i++)
            ((uint8_t *)info)[i] = 0;

        for (i = 0; i < 256; i++)
            info->palette_alpha[i] = 255;
    }

    while (pos <= size && size - pos >= 12) {
        uint32_t length = png_be32(data + pos);
        const uint8_t *type = data + pos + 4;
        const uint8_t *chunk = data + pos + 8;
        uint32_t stored_crc;
        uint32_t actual_crc;
        uint32_t next;

        if (length > size - pos - 12)
            PNG_FAIL("png: chunk runs past end of file");

        stored_crc = png_be32(chunk + length);
        actual_crc = png_crc(type, chunk, length);

        if (stored_crc != actual_crc)
            PNG_FAIL("png: chunk CRC mismatch");

        next = pos + 12 + length;

        if (!info->has_ihdr) {
            if (!png_type(type, "IHDR") || length != 13)
                PNG_FAIL("png: first chunk is not IHDR");
        }

        if (png_type(type, "IHDR")) {
            uint8_t depth;

            if (info->has_ihdr || length != 13)
                PNG_FAIL("png: bad IHDR");

            info->width = png_be32(chunk);
            info->height = png_be32(chunk + 4);
            depth = chunk[8];
            info->color_type = chunk[9];

            info->depth = depth;
            info->interlace = chunk[12];

            if (!info->width || !info->height)
                PNG_FAIL("png: zero size");
            if (info->width > PNG_MAX_DIM || info->height > PNG_MAX_DIM)
                PNG_FAIL("png: image too large");
            if (chunk[10] != 0 || chunk[11] != 0)
                PNG_FAIL("png: bad compression or filter method");
            if (chunk[12] > 1)
                PNG_FAIL("png: bad interlace method");

            switch (info->color_type) {
                case 0: info->channels = 1; break;
                case 2: info->channels = 3; break;
                case 3: info->channels = 1; break;
                case 4: info->channels = 2; break;
                case 6: info->channels = 4; break;
                default: PNG_FAIL("png: unknown colour type");
            }

            /* Legal bit depths per colour type. */
            if (info->color_type == 0) {
                if (depth != 1 && depth != 2 && depth != 4 &&
                    depth != 8 && depth != 16)
                    PNG_FAIL("png: bad bit depth");
            } else if (info->color_type == 3) {
                if (depth != 1 && depth != 2 && depth != 4 && depth != 8)
                    PNG_FAIL("png: bad bit depth");
            } else if (depth != 8 && depth != 16) {
                PNG_FAIL("png: bad bit depth");
            }

            info->bpp = ((uint32_t)info->channels * depth + 7u) / 8u;

            info->has_ihdr = 1;
        }
        else if (png_type(type, "PLTE")) {
            uint32_t i;
            uint32_t count;

            if (info->has_plte || info->has_idat ||
                length == 0 || length > 768 ||
                (length % 3) != 0)
                PNG_FAIL("png: bad PLTE");

            count = length / 3;

            for (i = 0; i < count; i++) {
                info->palette[i][0] = chunk[i * 3 + 0];
                info->palette[i][1] = chunk[i * 3 + 1];
                info->palette[i][2] = chunk[i * 3 + 2];
            }

            info->palette_count = count;
            info->has_plte = 1;
        }
        else if (png_type(type, "tRNS")) {
            uint32_t i;

            if (info->has_trns || info->has_idat)
                PNG_FAIL("png: bad tRNS position");

            if (info->color_type == 0 && length == 2) {
                info->transparent_gray = png_be16(chunk);
                info->has_transparent_gray = 1;
            }
            else if (info->color_type == 2 && length == 6) {
                info->transparent_rgb[0] = png_be16(chunk);
                info->transparent_rgb[1] = png_be16(chunk + 2);
                info->transparent_rgb[2] = png_be16(chunk + 4);
                info->has_transparent_rgb = 1;
            }
            else if (info->color_type == 3 &&
                     info->has_plte &&
                     length <= info->palette_count) {
                for (i = 0; i < length; i++)
                    info->palette_alpha[i] = chunk[i];

                info->alpha_count = length;
            }
            else {
                PNG_FAIL("png: bad tRNS");
            }

            info->has_trns = 1;
        }
        else if (png_type(type, "IDAT")) {
            if (info->idat_ended)
                PNG_FAIL("png: IDAT chunks not consecutive");

            if (length > 0xFFFFFFFFu - info->idat_size)
                PNG_FAIL("png: IDAT too large");

            info->idat_size += length;
            info->has_idat = 1;
        }
        else if (png_type(type, "IEND")) {
            if (length != 0 || !info->has_idat)
                PNG_FAIL("png: bad IEND");

            info->has_iend = 1;
            pos = next;
            break;
        }
        else {
            /* IDAT chunks must be consecutive. */
            if (info->has_idat)
                info->idat_ended = 1;

            /* Unknown critical chunks are unsupported. */
            if (!(type[0] & 0x20))
                PNG_FAIL("png: unsupported critical chunk");
        }

        if (info->has_idat && !png_type(type, "IDAT") &&
            !png_type(type, "IEND"))
            info->idat_ended = 1;

        pos = next;
    }

    if (!info->has_ihdr || !info->has_idat || !info->has_iend)
        PNG_FAIL("png: missing IHDR, IDAT or IEND");

    if (info->color_type == 3 && !info->has_plte)
        PNG_FAIL("png: palette image without PLTE");

    /* Total filtered data size: sum of every pass (one pass when not interlaced). */
    {
        uint32_t pass, total = 0;
        uint32_t passes = info->interlace ? 7u : 1u;

        for (pass = 0; pass < passes; pass++) {
            uint32_t pw, ph, rb;

            png_pass_size(info, pass, &pw, &ph);
            if (!pw || !ph)
                continue;

            rb = (pw * info->channels * info->depth + 7u) / 8u;
            if (pass == 0)
                info->row_bytes = rb;               /* informational */
            total += ph * (rb + 1u);
        }
        info->raw_size = total;
    }

    return 1;
}

/* Copy all consecutive IDAT chunks into one buffer. */
static int png_copy_idat(const uint8_t *data, uint32_t size,
                         uint8_t *out, uint32_t expected)
{
    uint32_t pos = PNG_SIG_SIZE;
    uint32_t written = 0;
    int in_idat = 0;
    int ended = 0;

    while (pos <= size && size - pos >= 12) {
        uint32_t length = png_be32(data + pos);
        const uint8_t *type = data + pos + 4;
        const uint8_t *chunk = data + pos + 8;

        if (length > size - pos - 12)
            return 0;

        if (png_type(type, "IDAT")) {
            if (ended || length > expected - written)
                return 0;

            in_idat = 1;

            {
                uint32_t i;

                for (i = 0; i < length; i++)
                    out[written + i] = chunk[i];
            }

            written += length;
        }
        else if (in_idat) {
            ended = 1;
        }

        pos += 12 + length;

        if (png_type(type, "IEND"))
            break;
    }

    return written == expected;
}

/* Reverse PNG filters in-place for one pass (or the whole image).
   One tight loop per filter type instead of testing the filter for every byte. */
static int png_unfilter(uint8_t *raw,
                        uint32_t height,
                        uint32_t row_bytes,
                        uint32_t bpp)
{
    uint32_t y;

    for (y = 0; y < height; y++) {
        uint8_t *row = raw + y * (row_bytes + 1u);
        uint8_t *cur = row + 1;
        const uint8_t *prev = (y > 0)
            ? raw + (y - 1u) * (row_bytes + 1u) + 1
            : (const uint8_t *)0;

        uint8_t filter = row[0];
        uint32_t x, first = (bpp < row_bytes) ? bpp : row_bytes;

        if (filter > 4)
            PNG_FAIL("png: bad scanline filter type");

        if (filter == 0)
            continue;

        if (!prev) {                       /* first row: "up" and "upper left" are zero */
            if (filter == 2)
                continue;
            if (filter == 3) {
                for (x = bpp; x < row_bytes; x++)
                    cur[x] = (uint8_t)(cur[x] + (cur[x - bpp] >> 1));
            } else {                       /* 1, and 4 (Paeth with up = 0 picks left) */
                for (x = bpp; x < row_bytes; x++)
                    cur[x] = (uint8_t)(cur[x] + cur[x - bpp]);
            }
            continue;
        }

        if (filter == 1) {
            for (x = bpp; x < row_bytes; x++)
                cur[x] = (uint8_t)(cur[x] + cur[x - bpp]);
        }
        else if (filter == 2) {
            for (x = 0; x < row_bytes; x++)
                cur[x] = (uint8_t)(cur[x] + prev[x]);
        }
        else if (filter == 3) {
            for (x = 0; x < first; x++)
                cur[x] = (uint8_t)(cur[x] + (prev[x] >> 1));
            for (x = bpp; x < row_bytes; x++)
                cur[x] = (uint8_t)(cur[x] +
                    (((uint32_t)cur[x - bpp] + prev[x]) >> 1));
        }
        else {                             /* 4: Paeth */
            for (x = 0; x < first; x++)
                cur[x] = (uint8_t)(cur[x] + prev[x]);   /* left = upper left = 0 -> picks up */
            for (x = bpp; x < row_bytes; x++)
                cur[x] = (uint8_t)(cur[x] +
                    png_paeth(cur[x - bpp], prev[x], prev[x - bpp]));
        }
    }

    return 1;
}

/* Read sample number i of an unfiltered row: 1, 2, 4, 8 or 16 bits, returned unscaled. */
static uint32_t png_sample(const uint8_t *row, uint32_t i, uint32_t depth)
{
    if (depth == 8)
        return row[i];

    if (depth == 16)
        return ((uint32_t)row[i * 2u] << 8) | row[i * 2u + 1u];

    {
        uint32_t bit = i * depth;
        uint32_t shift = 8u - depth - (bit & 7u);

        return (row[bit >> 3] >> shift) & ((1u << depth) - 1u);
    }
}

/* Scale an unscaled sample to 0..255. */
static uint8_t png_to8(uint32_t v, uint32_t depth)
{
    if (depth == 8)  return (uint8_t)v;
    if (depth == 16) return (uint8_t)(v >> 8);
    if (depth == 4)  return (uint8_t)(v * 17u);
    if (depth == 2)  return (uint8_t)(v * 85u);
    return (uint8_t)(v * 255u);                      /* 1 bit */
}

int png_load(const uint8_t *data, uint32_t size,
             gfx_image *out,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap)
{
    png_info info;
    uint32_t pixel_count;
    uint32_t required_work;
    uint8_t *compressed;
    uint8_t *raw;
    size_t decoded_size;
    uint32_t pass, passes, offset;

    png_last_error = "";

    if (!data || !out || !pixels || !work)
        PNG_FAIL("png: null argument");

    if (!png_parse(data, size, &info))
        return 0;

    pixel_count = info.width * info.height;       /* both are <= PNG_MAX_DIM */

    if (pixel_count > pixel_cap)
        PNG_FAIL("png: image bigger than the pixel buffer");

    if (info.idat_size > 0xFFFFFFFFu - info.raw_size)
        PNG_FAIL("png: image too large");

    required_work = info.idat_size + info.raw_size;

    if (required_work > work_cap)
        PNG_FAIL("png: image bigger than the work buffer");

    compressed = work;
    raw = work + info.idat_size;

    if (!png_copy_idat(data, size, compressed, info.idat_size))
        PNG_FAIL("png: could not collect IDAT data");

    decoded_size = tinfl_decompress_mem_to_mem(
        raw,
        info.raw_size,
        compressed,
        info.idat_size,
        TINFL_FLAG_PARSE_ZLIB_HEADER |
        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
    );

    if (decoded_size != (size_t)info.raw_size)
        PNG_FAIL("png: inflate failed or wrong decompressed size");

    passes = info.interlace ? 7u : 1u;
    offset = 0;

    for (pass = 0; pass < passes; pass++) {
        uint32_t pw, ph, rb, y;
        uint8_t *pdata;

        png_pass_size(&info, pass, &pw, &ph);
        if (!pw || !ph)
            continue;

        rb = (pw * info.channels * info.depth + 7u) / 8u;
        pdata = raw + offset;
        offset += ph * (rb + 1u);

        if (!png_unfilter(pdata, ph, rb, info.bpp))
            return 0;

        /* Fast paths: the common non-interlaced 8-bit layouts, no per-pixel branching. */
        if (!info.interlace && info.depth == 8 &&
            (info.color_type == 6 ||
             (info.color_type == 2 && !info.has_transparent_rgb) ||
             info.color_type == 3)) {
            if (info.color_type == 3) {
                uint32_t i;

                for (i = 0; i < 256; i++) {
                    if (i < info.palette_count)
                        info.palette_argb[i] =
                            ((uint32_t)info.palette_alpha[i] << 24) |
                            ((uint32_t)info.palette[i][0] << 16) |
                            ((uint32_t)info.palette[i][1] << 8) |
                            (uint32_t)info.palette[i][2];
                    else
                        info.palette_argb[i] = 0xFFFFFFFFu;     /* checked below */
                }
            }

            for (y = 0; y < ph; y++) {
                const uint8_t *s8 = pdata + y * (rb + 1u) + 1;
                uint32_t *dst = pixels + y * info.width;
                uint32_t x;

                if (info.color_type == 6) {
                    for (x = 0; x < pw; x++, s8 += 4)
                        dst[x] = ((uint32_t)s8[3] << 24) | ((uint32_t)s8[0] << 16) |
                                 ((uint32_t)s8[1] << 8) | (uint32_t)s8[2];
                } else if (info.color_type == 2) {
                    for (x = 0; x < pw; x++, s8 += 3)
                        dst[x] = 0xFF000000u | ((uint32_t)s8[0] << 16) |
                                 ((uint32_t)s8[1] << 8) | (uint32_t)s8[2];
                } else {
                    for (x = 0; x < pw; x++) {
                        if (s8[x] >= info.palette_count)
                            PNG_FAIL("png: palette index out of range");
                        dst[x] = info.palette_argb[s8[x]];
                    }
                }
            }
            continue;
        }

        for (y = 0; y < ph; y++) {
            const uint8_t *src = pdata + y * (rb + 1u) + 1;
            uint32_t oy = info.interlace ? (adam_y0[pass] + y * adam_dy[pass]) : y;
            uint32_t x;

            for (x = 0; x < pw; x++) {
                uint32_t ox = info.interlace ? (adam_x0[pass] + x * adam_dx[pass]) : x;
                uint32_t d = info.depth;
                uint8_t r = 0, g = 0, b = 0, a = 255;

                if (info.color_type == 0) {
                    uint32_t v = png_sample(src, x, d);

                    r = g = b = png_to8(v, d);
                    if (info.has_transparent_gray && info.transparent_gray == v)
                        a = 0;
                }
                else if (info.color_type == 2) {
                    uint32_t vr = png_sample(src, x * 3u + 0u, d);
                    uint32_t vg = png_sample(src, x * 3u + 1u, d);
                    uint32_t vb = png_sample(src, x * 3u + 2u, d);

                    r = png_to8(vr, d);
                    g = png_to8(vg, d);
                    b = png_to8(vb, d);

                    if (info.has_transparent_rgb &&
                        info.transparent_rgb[0] == vr &&
                        info.transparent_rgb[1] == vg &&
                        info.transparent_rgb[2] == vb)
                        a = 0;
                }
                else if (info.color_type == 3) {
                    uint32_t index = png_sample(src, x, d);

                    if (index >= info.palette_count)
                        PNG_FAIL("png: palette index out of range");

                    r = info.palette[index][0];
                    g = info.palette[index][1];
                    b = info.palette[index][2];
                    a = info.palette_alpha[index];
                }
                else if (info.color_type == 4) {
                    r = g = b = png_to8(png_sample(src, x * 2u + 0u, d), d);
                    a = png_to8(png_sample(src, x * 2u + 1u, d), d);
                }
                else {                                    /* 6: RGBA */
                    r = png_to8(png_sample(src, x * 4u + 0u, d), d);
                    g = png_to8(png_sample(src, x * 4u + 1u, d), d);
                    b = png_to8(png_sample(src, x * 4u + 2u, d), d);
                    a = png_to8(png_sample(src, x * 4u + 3u, d), d);
                }

                pixels[oy * info.width + ox] =
                    ((uint32_t)a << 24) |
                    ((uint32_t)r << 16) |
                    ((uint32_t)g << 8) |
                    (uint32_t)b;
            }
        }
    }

    out->w = (int)info.width;
    out->h = (int)info.height;
    out->px = pixels;

    return 1;
}

int png_draw(const uint8_t *data, uint32_t size,
             int x, int y,
             uint32_t *pixels, uint32_t pixel_cap,
             uint8_t *work, uint32_t work_cap)
{
    gfx_image image;

    if (!png_load(data, size, &image,
                  pixels, pixel_cap, work, work_cap))
        return 0;

    gfx_blit(&image, x, y);
    return 1;
}

int png_draw_scaled(const uint8_t *data, uint32_t size,
                    int x, int y, int w, int h,
                    uint32_t *pixels, uint32_t pixel_cap,
                    uint8_t *work, uint32_t work_cap)
{
    gfx_image image;

    if (w <= 0 || h <= 0)
        return 0;

    if (!png_load(data, size, &image,
                  pixels, pixel_cap, work, work_cap))
        return 0;

    gfx_blit_scaled(&image, x, y, w, h);
    return 1;
}

static int png_read_file(const char *path,
                         uint8_t *file_buffer,
                         uint32_t file_cap,
                         uint32_t *file_size)
{
    u32 size;
    int is_dir;
    int result;

    if (!path || !file_buffer || !file_size)
        return 0;

    if (ftfs_stat(path, &size, &is_dir) != FTFS_OK)
        PNG_FAIL("png: file not found");

    if (is_dir || size > file_cap)
        PNG_FAIL("png: not a file, or bigger than the file buffer");

    result = ftfs_read_path(path, file_buffer, file_cap);

    if (result < 0 || (uint32_t)result != size)
        PNG_FAIL("png: read error");

    *file_size = size;
    return 1;
}

int png_draw_file(const char *path, int x, int y,
                  uint8_t *file_buffer, uint32_t file_cap,
                  uint32_t *pixels, uint32_t pixel_cap,
                  uint8_t *work, uint32_t work_cap)
{
    uint32_t file_size;

    if (!png_read_file(path, file_buffer,
                       file_cap, &file_size))
        return 0;

    return png_draw(file_buffer, file_size, x, y,
                    pixels, pixel_cap, work, work_cap);
}

int png_draw_file_scaled(const char *path,
                         int x, int y, int w, int h,
                         uint8_t *file_buffer, uint32_t file_cap,
                         uint32_t *pixels, uint32_t pixel_cap,
                         uint8_t *work, uint32_t work_cap)
{
    uint32_t file_size;

    if (!png_read_file(path, file_buffer,
                       file_cap, &file_size))
        return 0;

    return png_draw_scaled(file_buffer, file_size,
                           x, y, w, h,
                           pixels, pixel_cap,
                           work, work_cap);
}