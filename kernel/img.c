#include "img.h"
#include "ftfs.h"
#include "bmp.h"
#include "png.h"
#include "jpg.h"

#include <stdint.h>

extern const char *bmp_last_error;      /* from bmp.c */
extern const char *png_last_error;      /* from png.c */

extern int  gfx_init(void);             /* from graphics.c (safe to repeat if graphics.h has them) */
extern uint32_t gfx_w(void);
extern uint32_t gfx_h(void);
extern void gfx_rect(int x, int y, int w, int h, uint32_t c);
extern void gfx_flip(void);

static const char *img_err = "";
static const char *img_fmt = "";
static u32 img_size;

const char *img_error(void)  { return img_err; }
const char *img_format(void) { return img_fmt; }

int img_load(const char *path, gfx_image *out)
{
    u32 size = 0;
    int is_dir = 0, n;
    uint8_t *file = (uint8_t *)IMG_FILE_ADDR;

    img_err = "";
    img_fmt = "";
    img_size = 0;

    if (!path || !*path || !out) {
        img_err = "img: no file name given";
        return 0;
    }
    if (ftfs_stat(path, &size, &is_dir) != FTFS_OK) {
        img_err = "img: file not found";
        return 0;
    }
    if (is_dir) {
        img_err = "img: that is a directory";
        return 0;
    }
    if (size > IMG_FILE_CAP) {
        img_err = "img: file bigger than the 4 MiB file buffer";
        return 0;
    }

    n = ftfs_read_path(path, file, IMG_FILE_CAP);
    if (n < 0 || (u32)n != size) {
        img_err = "img: read error";
        return 0;
    }
    img_size = size;

    if (size >= 2 && file[0] == 'B' && file[1] == 'M') {
        img_fmt = "BMP";
        if (bmp_load(file, size, out, (uint32_t *)IMG_PIXEL_ADDR, IMG_PIXEL_CAP))
            return 1;
        img_err = bmp_last_error;
        return 0;
    }

    if (size >= 8 && file[0] == 0x89 && file[1] == 'P' && file[2] == 'N' && file[3] == 'G') {
        img_fmt = "PNG";
        if (png_load(file, size, out, (uint32_t *)IMG_PIXEL_ADDR, IMG_PIXEL_CAP,
                     (uint8_t *)IMG_WORK_ADDR, IMG_WORK_CAP))
            return 1;
        img_err = png_last_error;
        return 0;
    }

    if (size >= 2 && file[0] == 0xFF && file[1] == 0xD8) {
        img_fmt = "JPG";
        if (jpg_load(file, size, out, (uint32_t *)IMG_PIXEL_ADDR, IMG_PIXEL_CAP,
                     (uint8_t *)IMG_WORK_ADDR, IMG_WORK_CAP))
            return 1;
        img_err = jpg_last_error;
        return 0;
    }

    img_err = "img: unknown format (need a BMP, PNG or JPG file)";
    return 0;
}

/* ---- tiny string builders, so this file needs nothing from the kernel ---- */

static char *cat(char *d, const char *s)
{
    while (*s)
        *d++ = *s++;
    *d = 0;
    return d;
}

static char *cat_u(char *d, u32 n)
{
    char t[11];
    int i = 0;

    if (!n)
        t[i++] = '0';
    while (n) { t[i++] = (char)('0' + n % 10); n /= 10; }
    while (i)
        *d++ = t[--i];
    *d = 0;
    return d;
}

static char *cat_hex(char *d, u32 v)
{
    int i;

    for (i = 28; i >= 0; i -= 4)
        *d++ = "0123456789ABCDEF"[(v >> i) & 15];
    *d = 0;
    return d;
}

int img_describe(const char *path, void (*print)(const char *))
{
    gfx_image im;
    char line[96], *e;

    if (!img_load(path, &im)) {
        e = cat(line, img_error());
        if (img_format()[0]) {
            e = cat(e, " [");
            e = cat(e, img_format());
            e = cat(e, "]");
        }
        print(line);
        return 0;
    }

    e = cat(line, path);
    e = cat(e, ": ");
    e = cat(e, img_format());
    e = cat(e, " ");
    e = cat_u(e, (u32)im.w);
    e = cat(e, "x");
    e = cat_u(e, (u32)im.h);
    e = cat(e, ", ");
    e = cat_u(e, img_size);
    cat(e, " bytes");
    print(line);

    /* first, centre and last pixel as AARRGGBB, handy for checking colours and alpha */
    e = cat(line, "  first=");
    e = cat_hex(e, im.px[0]);
    e = cat(e, " centre=");
    e = cat_hex(e, im.px[(im.h / 2) * im.w + im.w / 2]);
    e = cat(e, " last=");
    cat_hex(e, im.px[im.w * im.h - 1]);
    print(line);
    return 1;
}

int img_show(const char *path)
{
    gfx_image im;
    int sw, sh, w, h;

    if (!img_load(path, &im))
        return 0;

    if (!gfx_init()) {
        img_err = "img: no graphics mode (boot the yellowfin.img build, not -kernel)";
        return 0;
    }

    sw = (int)gfx_w();
    sh = (int)gfx_h();
    w = im.w;
    h = im.h;

    if (w > sw) { h = h * sw / w; w = sw; }
    if (h > sh) { w = w * sh / h; h = sh; }
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    gfx_rect(0, 0, sw, sh, 0x101820);
    if (w == im.w && h == im.h)
        gfx_blit(&im, (sw - w) / 2, (sh - h) / 2);
    else
        gfx_blit_scaled(&im, (sw - w) / 2, (sh - h) / 2, w, h);
    gfx_flip();
    return 1;
}