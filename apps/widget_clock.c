/* apps/widget_clock.c - 7-segment digital clock gadget (HH:MM, small seconds)
 *
 * Needs desktop_time_now() from deskt.c: it returns LOCAL time (the same
 * UTC -> Finland + summer time conversion the tray clock uses).
 */
#include "widget_clock.h"
#include "glass.h"      /* gfx_blend_rect */
#include "timer.h"      /* timer_ticks */

extern void desktop_time_now(int *h, int *m, int *s);

#define CLK_W        236
#define CLK_H        92

#define BIG_W        34             /* big HH:MM digits */
#define BIG_H        54
#define BIG_T        6              /* segment thickness */
#define SM_W         14             /* small seconds digits */
#define SM_H         24
#define SM_T         3

#define COL_BIG      0xA8F0FF       /* lit segments */
#define COL_SEC      0x6FC4D8
#define GHOST_ALPHA  22             /* unlit segments, 0..255 */
#define POLL_TICKS   10             /* ~0.1 s at 100 Hz: check the RTC this often */

/* ---------- segments ---------- */

static void seg_h(int x, int y, int len, int t, int on, unsigned rgb)
{
    int i;
    for (i = 0; i < t; i++) {                         /* pointed left/right ends */
        int e = i < t - 1 - i ? i : t - 1 - i;          /* distance from the nearest edge */
        int in = (t - 1) / 2 - e;                       /* edge rows are shorter: pointed ends */
        gfx_blend_rect(x + in, y + i, len - 2 * in, 1, rgb, on ? 255 : GHOST_ALPHA);
    }
}

static void seg_v(int x, int y, int len, int t, int on, unsigned rgb)
{
    int j;
    for (j = 0; j < t; j++) {                         /* pointed top/bottom ends */
        int e = j < t - 1 - j ? j : t - 1 - j;
        int in = (t - 1) / 2 - e;
        gfx_blend_rect(x + j, y + in, 1, len - 2 * in, rgb, on ? 255 : GHOST_ALPHA);
    }
}

/* bit0=a(top) 1=b(upper right) 2=c(lower right) 3=d(bottom) 4=e(lower left) 5=f(upper left) 6=g(middle) */
static const unsigned char seg_mask[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

static void digit(int x, int y, int w, int h, int t, int d, unsigned rgb)
{
    int m = (d >= 0 && d <= 9) ? seg_mask[d] : 0;
    int half = h / 2;
    int xh = x + t + 1,            lh = w - 2 * t - 2;                    /* horizontal bars */
    int yu = y + t + 1,            lu = half - t / 2 - t - 2;             /* upper verticals */
    int yl = y + half + t / 2 + 1, ll = h - half - t / 2 - t - 2;         /* lower verticals */
    int xr = x + w - t;

    seg_h(xh, y,                lh, t, m & 0x01, rgb);   /* a */
    seg_v(xr, yu,               lu, t, m & 0x02, rgb);   /* b */
    seg_v(xr, yl,               ll, t, m & 0x04, rgb);   /* c */
    seg_h(xh, y + h - t,        lh, t, m & 0x08, rgb);   /* d */
    seg_v(x,  yl,               ll, t, m & 0x10, rgb);   /* e */
    seg_v(x,  yu,               lu, t, m & 0x20, rgb);   /* f */
    seg_h(xh, y + half - t / 2, lh, t, m & 0x40, rgb);   /* g */
}

static void colon(int x, int y, int h, int t, int on, unsigned rgb)
{
    int a = on ? 255 : GHOST_ALPHA;
    gfx_blend_rect(x, y + h / 3 - t / 2,       t, t, rgb, a);
    gfx_blend_rect(x, y + (2 * h) / 3 - t / 2, t, t, rgb, a);
}

/* ---------- widget ---------- */

/* user[0..2] = h, m, s shown; user[3] = tick of the last RTC poll */

static void clock_init(widget_t *w)
{
    desktop_time_now(&w->user[0], &w->user[1], &w->user[2]);
    w->user[3] = (int)timer_ticks();
}

static int clock_tick(widget_t *w)
{
    int h, m, s;

    if ((unsigned)((unsigned)timer_ticks() - (unsigned)w->user[3]) < POLL_TICKS)
        return 0;
    w->user[3] = (int)timer_ticks();

    desktop_time_now(&h, &m, &s);
    if (h == w->user[0] && m == w->user[1] && s == w->user[2])
        return 0;
    w->user[0] = h; w->user[1] = m; w->user[2] = s;
    return 1;                                        /* the second changed: redraw */
}

static void clock_draw(widget_t *w, int x, int y)
{
    int h = w->user[0], m = w->user[1], s = w->user[2];
    int by = y + (CLK_H - BIG_H) / 2;

    widget_draw_panel(x, y, CLK_W, CLK_H);

    digit(x + 14,  by, BIG_W, BIG_H, BIG_T, h / 10, COL_BIG);
    digit(x + 54,  by, BIG_W, BIG_H, BIG_T, h % 10, COL_BIG);
    colon(x + 95,  by, BIG_H, BIG_T, (s & 1) == 0, COL_BIG);      /* blinks every second */
    digit(x + 108, by, BIG_W, BIG_H, BIG_T, m / 10, COL_BIG);
    digit(x + 148, by, BIG_W, BIG_H, BIG_T, m % 10, COL_BIG);

    digit(x + 190, by + BIG_H - SM_H, SM_W, SM_H, SM_T, s / 10, COL_SEC);
    digit(x + 208, by + BIG_H - SM_H, SM_W, SM_H, SM_T, s % 10, COL_SEC);
}

const widget_type_t widget_type_clock = {
    "Clock", CLK_W, CLK_H,
    clock_init, clock_draw, 0 /* drag anywhere */, clock_tick, 0
};