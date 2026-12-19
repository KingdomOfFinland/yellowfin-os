#include "msgbox.h"
#include "wiman.h"
#include "glass.h"        /* brings in the gfx_* drawing functions, like wiman.c */
#include "img.h"
#include <stdint.h>

#define MB_MAX_LINES 6
#define MB_LINE_LEN  80
#define MB_PAD       20
#define MB_ICON      32
#define MB_LINE_H    18
#define MB_BTN_W     80
#define MB_BTN_H     26
#define MB_MIN_W     300
#define MB_MAX_W     520

static char mb_title[40];
static char mb_line[MB_MAX_LINES][MB_LINE_LEN];
static int  mb_lines;
static int  mb_icon;

/* ---- icons ----
   Three RGBA PNGs from FTFS, decoded once at desktop start into private
   32x32 buffers. They must NOT be decoded later on demand: img_load() uses one
   shared pixel buffer, so a later load would overwrite whatever the Explorer
   image viewer is showing. If a file is missing, a flat placeholder is drawn. */
static const char *const mb_path[3] = {
    "icons/error.png", "icons/info.png", "icons/warn.png"     /* change to where you install them */
};
static uint32_t   mb_px[3][MB_ICON * MB_ICON];
static gfx_image  mb_img[3];
static int        mb_ok[3];

void msgbox_init(void)
{
    for (int i = 0; i < 3; i++) {
        gfx_image im;

        mb_ok[i] = 0;
        if (!img_load(mb_path[i], &im) || im.w < 1 || im.h < 1)
            continue;

        /* copy out of the shared buffer; nearest-neighbour if not 32x32 */
        for (int y = 0; y < MB_ICON; y++)
            for (int x = 0; x < MB_ICON; x++)
                mb_px[i][y * MB_ICON + x] =
                    im.px[(y * im.h / MB_ICON) * im.w + (x * im.w / MB_ICON)];

        mb_img[i].w = MB_ICON;
        mb_img[i].h = MB_ICON;
        mb_img[i].px = mb_px[i];
        mb_ok[i] = 1;
    }
}

static void mb_draw_icon(int x, int y)
{
    unsigned col;
    const char *ch;

    if (mb_icon >= 0 && mb_icon < 3 && mb_ok[mb_icon]) {
        gfx_blit(&mb_img[mb_icon], x, y);              /* alpha-blends */
        return;
    }

    /* placeholder: flat coloured square with a letter */
    if (mb_icon == MB_ERROR)      { col = 0xC83030; ch = "X"; }
    else if (mb_icon == MB_WARN)  { col = 0xE0B020; ch = "!"; }
    else                          { col = 0x3070C8; ch = "i"; }

    gfx_rect(x, y, MB_ICON, MB_ICON, col);
    gfx_frame(x, y, MB_ICON, MB_ICON, 0xFFFFFF);
    gfx_text(x + (MB_ICON - gfx_text_width(ch)) / 2, y + 8, ch, 0xFFFFFF);
}

/* ---- text setup ---- */

static void copy_str(char *d, const char *s, int max)
{
    int i = 0;

    while (s && s[i] && i < max - 1) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

static void split_text(const char *s)
{
    int col = 0;

    mb_lines = 1;
    mb_line[0][0] = 0;

    for (; s && *s; s++) {
        if (*s == '\n') {
            if (mb_lines >= MB_MAX_LINES)
                break;
            mb_line[mb_lines][0] = 0;
            mb_lines++;
            col = 0;
        } else if (col < MB_LINE_LEN - 1) {
            mb_line[mb_lines - 1][col++] = *s;
            mb_line[mb_lines - 1][col] = 0;
        }
    }
}

/* ---- public ---- */

void msgbox_show(int icon, const char *title, const char *text)
{
    int i, tw = 0, w, h, textw;

    mb_icon = icon;
    copy_str(mb_title, title ? title : "Yellowfin OS", sizeof(mb_title));
    split_text(text);

    for (i = 0; i < mb_lines; i++) {
        int lw = gfx_text_width(mb_line[i]);
        if (lw > tw)
            tw = lw;
    }

    textw = tw;
    w = MB_PAD + MB_ICON + 16 + textw + MB_PAD;
    if (w < MB_MIN_W) w = MB_MIN_W;
    if (w > MB_MAX_W) w = MB_MAX_W;

    h = GLASS_TITLE_H + MB_PAD;
    h += (mb_lines * MB_LINE_H > MB_ICON) ? mb_lines * MB_LINE_H : MB_ICON;
    h += MB_PAD + MB_BTN_H + 14;

    /* wm_open reuses an already open box of this kind, so close the old one
       first to get the new size */
    for (i = 0; i < WM_MAX; i++) {
        struct wm_win *p = wm_get(i);
        if (p->used && p->kind == WIN_MSGBOX)
            wm_close(i);
    }

    wm_open(WIN_MSGBOX, mb_title, w, h);
}

static void btn_rect(int x, int y, int w, int h, int *bx, int *by)
{
    *bx = x + w - MB_BTN_W - 16;
    *by = y + h - MB_BTN_H - 14;
}

void msgbox_draw(int x, int y, int w, int h)
{
    int i, bx, by, ty = y + GLASS_TITLE_H + MB_PAD;
    int th = mb_lines * MB_LINE_H;

    mb_draw_icon(x + MB_PAD, ty);

    /* centre the text block against the icon when it is shorter */
    if (th < MB_ICON)
        ty += (MB_ICON - th) / 2;

    for (i = 0; i < mb_lines; i++)
        gfx_text(x + MB_PAD + MB_ICON + 16, ty + i * MB_LINE_H, mb_line[i], 0x14283E);

    btn_rect(x, y, w, h, &bx, &by);
    gfx_blend_rect(bx, by, MB_BTN_W, MB_BTN_H, 0xA0C8F0, 170);
    gfx_frame(bx, by, MB_BTN_W, MB_BTN_H, 0xFFFFFF);
    gfx_text(bx + (MB_BTN_W - gfx_text_width("OK")) / 2, by + (MB_BTN_H - 16) / 2,
             "OK", 0x10243A);
}

int msgbox_click(int mx, int my, int x, int y, int w, int h)
{
    int bx, by;

    btn_rect(x, y, w, h, &bx, &by);
    return mx >= bx && my >= by && mx < bx + MB_BTN_W && my < by + MB_BTN_H;
}

int msgbox_key(int k)
{
    return k == '\n' || k == '\r' || k == 27 || k == ' ';
}