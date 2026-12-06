/* apps/widget_weather.c - weather gadget
 *
 * Background: one of weather/*.png picked from the weather (sunny, clearnight, cloudy,
 * rain, snow, thunder). Temperature: big 7-segment digits like the clock widget.
 * Data: weather.c (IP -> location -> Open-Meteo), refreshed every 15 minutes.
 *
 * If a PNG can't be loaded the widget paints a two-tone fallback in the same colors,
 * so everything else works before the image loader is wired (see the ADAPTER below).
 */
#include "widget_weather.h"
#include "weather.h"
#include "glass.h"      /* gfx_text, gfx_text_width, gfx_blend_rect, gfx_blit_scaled, gfx_image */
#include "timer.h"      /* timer_ticks */
#include "img.h"        /* img_load(), FTFS PNG decoder */

extern void busy_begin(void);       /* hourglass cursor, from deskt.c */
extern void busy_end(void);

#define WX_W          256           /* 1.6 : 1, like the 384x240 PNGs */
#define WX_H          160
#define BG_W          384           /* size of the PNG files */
#define BG_H          240
#define WX_DIR        "weather/"    /* where the PNGs live in FTFS */

#define REFRESH_TICKS (15 * 60 * 100)   /* 100 Hz timer: every 15 minutes */
#define RETRY_TICKS   (60 * 100)        /* after an error: try again in a minute */

#define DIG_W         26            /* big temperature digits */
#define DIG_H         46
#define DIG_T         5
#define GHOST_ALPHA   16

/* ===================================================================== *
 * ADAPTER: load a PNG from FTFS into `px` (w*h pixels, 0xAARRGGBB or whatever your
 * gfx_image expects) and make `img` point at it, so that gfx_blit_scaled(img, ...) draws it.
 * Return 1 on success, 0 on failure. Until this is filled in, the widget uses its
 * fallback colors. Build with -DWX_NO_LOADER_STUB to supply your own (tests).
 * ===================================================================== */
#ifndef WX_NO_LOADER_STUB
/* ---------- FTFS image loader ---------- */

static int wx_load_image(const char *path, gfx_image *img,
                         unsigned int *px, int w, int h)
{
    gfx_image decoded;
    unsigned int i;
    unsigned int count;

    if (!path || !img || !px || w <= 0 || h <= 0)
        return 0;

    /* Decode PNG/BMP from FTFS using the existing image subsystem. */
    if (!img_load(path, &decoded))
        return 0;

    /* Weather backgrounds must match the expected dimensions. */
    if ((int)decoded.w != w || (int)decoded.h != h || !decoded.px)
        return 0;

    /*
     * img_load() uses a shared pixel buffer.
     * Copy the image into bg_px so it remains valid after future loads.
     */
    count = (unsigned int)w * (unsigned int)h;

    for (i = 0; i < count; i++)
        px[i] = decoded.px[i];

    img->w = decoded.w;
    img->h = decoded.h;
    img->px = px;

    return 1;
}
#endif

/* ---------- shared state (one weather for all instances) ---------- */

enum { WXS_LOADING, WXS_OK, WXS_ERR };

static weather_t wx;
static int       wx_state = WXS_LOADING;
static int       wx_err;
static int       wx_need;           /* an update is wanted */
static int       wx_drawn;          /* a frame was drawn since it was wanted: safe to block now */
static unsigned  wx_next;           /* timer tick of the next automatic update */

static unsigned int bg_px[BG_W * BG_H];
static gfx_image    bg_img;
static int          bg_idx = -1;    /* which file is loaded */
static int          bg_ok;

static const char *const bg_files[] = {
    "sunny.png", "clearnight.png", "cloudy.png", "rain.png", "snow.png", "thunder.png"
};
/* fallback colors: top and bottom of each picture */
static const unsigned int bg_top[] = { 0x3790FF, 0x020242, 0xFFFFFF, 0xB8B8B8, 0xB8B8B8, 0xB8B8B8 };
static const unsigned int bg_bot[] = { 0x348FFF, 0x000042, 0x6CAAFF, 0x526984, 0x526984, 0x526984 };

static int bg_index(int kind, int day)
{
    switch (kind) {
    case WK_SUNNY:   return day ? 0 : 1;
    case WK_RAIN:    return 3;
    case WK_SNOW:    return 4;
    case WK_THUNDER: return 5;
    default:         return 2;      /* clouds and fog */
    }
}

static void bg_select(void)
{
    int idx = bg_index(weather_kind(wx.code), wx.is_day);

    if (idx == bg_idx)
        return;
    {
        char path[40];
        int n = 0, i;
        for (i = 0; WX_DIR[i]; i++) path[n++] = WX_DIR[i];
        for (i = 0; bg_files[idx][i]; i++) path[n++] = bg_files[idx][i];
        path[n] = 0;
        bg_ok = wx_load_image(path, &bg_img, bg_px, BG_W, BG_H);
    }
    bg_idx = idx;
}

/* ---------- 7-segment drawing (same shapes as the clock) ---------- */

static void seg_h(int x, int y, int len, int t, int on, unsigned rgb)
{
    int i;
    for (i = 0; i < t; i++) {
        int e = i < t - 1 - i ? i : t - 1 - i;
        int in = (t - 1) / 2 - e;
        gfx_blend_rect(x + in, y + i, len - 2 * in, 1, rgb, on ? 255 : GHOST_ALPHA);
    }
}

static void seg_v(int x, int y, int len, int t, int on, unsigned rgb)
{
    int j;
    for (j = 0; j < t; j++) {
        int e = j < t - 1 - j ? j : t - 1 - j;
        int in = (t - 1) / 2 - e;
        gfx_blend_rect(x + j, y + in, 1, len - 2 * in, rgb, on ? 255 : GHOST_ALPHA);
    }
}

static const unsigned char seg_mask[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

static void digit(int x, int y, int d, unsigned rgb)
{
    int w = DIG_W, h = DIG_H, t = DIG_T;
    int m = (d >= 0 && d <= 9) ? seg_mask[d] : 0;
    int half = h / 2;
    int xh = x + t + 1,            lh = w - 2 * t - 2;
    int yu = y + t + 1,            lu = half - t / 2 - t - 2;
    int yl = y + half + t / 2 + 1, ll = h - half - t / 2 - t - 2;
    int xr = x + w - t;

    seg_h(xh, y,                lh, t, m & 0x01, rgb);
    seg_v(xr, yu,               lu, t, m & 0x02, rgb);
    seg_v(xr, yl,               ll, t, m & 0x04, rgb);
    seg_h(xh, y + h - t,        lh, t, m & 0x08, rgb);
    seg_v(x,  yl,               ll, t, m & 0x10, rgb);
    seg_v(x,  yu,               lu, t, m & 0x20, rgb);
    seg_h(xh, y + half - t / 2, lh, t, m & 0x40, rgb);
}

static void minus(int x, int y, unsigned rgb)
{
    seg_h(x, y + DIG_H / 2 - DIG_T / 2, 20, DIG_T, 1, rgb);
}

static void degree_ring(int x, int y, unsigned rgb)       /* 7x7 ring */
{
    static const unsigned char rows[7] = { 0x1C, 0x22, 0x41, 0x41, 0x41, 0x22, 0x1C };
    int r, c;
    for (r = 0; r < 7; r++)
        for (c = 0; c < 7; c++)
            if (rows[r] & (0x40 >> c))
                gfx_blend_rect(x + c, y + r, 1, 1, rgb, 255);
}

/* ---------- text ---------- */

static void shadow(int x, int y, const char *s, unsigned rgb)
{
    gfx_text(x + 1, y + 1, s, 0x0A1424);
    gfx_text(x, y, s, rgb);
}

static void shadow_fit(int x, int y, int maxw, const char *s, unsigned rgb)
{
    widget_text_ellipsis(x + 1, y + 1, maxw, s, 0x0A1424);
    widget_text_ellipsis(x, y, maxw, s, rgb);
}

static void put(char *out, int *n, const char *s)
{
    while (*s && *n < 40) out[(*n)++] = *s++;
    out[*n] = 0;
}

/* ---------- updating ---------- */

static void wx_update(void)
{
    int r;

    busy_begin();
    r = weather_update(&wx);              /* locates first if needed (blocks for a moment) */
    busy_end();

    wx_need = 0;
    wx_drawn = 0;
    wx_next = timer_ticks() + (r == 0 ? REFRESH_TICKS : RETRY_TICKS);
    if (r == 0) {
        wx_state = WXS_OK;
        wx_err = 0;
        bg_select();
    } else {
        wx_state = WXS_ERR;
        wx_err = r;
    }
}

static void wx_init(widget_t *w)
{
    (void)w;
    if (!wx.valid) {
        wx_state = WXS_LOADING;
        wx_need = 1;
        wx_drawn = 0;
    }
}

static int wx_tick(widget_t *w)
{
    (void)w;
    if (!wx_need && wx_state != WXS_LOADING && (int)(timer_ticks() - wx_next) >= 0) {
        wx_need = 1;                      /* time for the next update: show "Updating..." first */
        wx_drawn = 0;
        return 1;
    }
    if (wx_need && wx_drawn) {            /* the "Loading/Updating" frame is on screen */
        wx_update();
        return 1;
    }
    return 0;
}

/* Refresh button, top right */
#define BTN_X (WX_W - 72)
#define BTN_Y 6
#define BTN_W 66
#define BTN_H 20

static int wx_click(widget_t *w, int lx, int ly)
{
    (void)w;
    if (!wx_need && lx >= BTN_X && lx < BTN_X + BTN_W && ly >= BTN_Y && ly < BTN_Y + BTN_H) {
        wx_need = 1;
        wx_drawn = 0;
        return 1;
    }
    return 0;                             /* anywhere else drags the widget */
}

/* ---------- drawing ---------- */

static void draw_background(int x, int y)
{
    int idx = bg_idx < 0 ? 2 : bg_idx;

    if (bg_ok) {
        gfx_blit_scaled(&bg_img, x, y, WX_W, WX_H);
    } else {                              /* two-tone fallback, 20 bands */
        int i;
        for (i = 0; i < 20; i++) {
            unsigned a = bg_top[idx], b = bg_bot[idx];
            int r = (int)((a >> 16) & 255) + ((int)((b >> 16) & 255) - (int)((a >> 16) & 255)) * i / 19;
            int g = (int)((a >> 8) & 255)  + ((int)((b >> 8) & 255)  - (int)((a >> 8) & 255))  * i / 19;
            int bl = (int)(a & 255)        + ((int)(b & 255)         - (int)(a & 255))         * i / 19;
            gfx_blend_rect(x, y + i * (WX_H / 20), WX_W, WX_H / 20,
                           ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)bl, 255);
        }
    }
    if (idx == 2 && weather_kind(wx.code) == WK_FOG)
        gfx_blend_rect(x, y, WX_W, WX_H, 0xB8C0CC, 100);           /* haze over the clouds */
    if (idx == 2 && !wx.is_day)
        gfx_blend_rect(x, y, WX_W, WX_H, 0x050A24, 160);           /* night over the daytime clouds */
}

static void draw_temperature(int x, int y, int c10)
{
    int t = weather_round(c10), neg = t < 0, a = neg ? -t : t, cx = x;

    if (a > 99) a = 99;
    if (neg) { minus(cx, y, 0xFFFFFF); cx += 24; }
    if (a >= 10) { digit(cx, y, a / 10, 0xFFFFFF); cx += DIG_W + 6; }
    digit(cx, y, a % 10, 0xFFFFFF);
    cx += DIG_W + 6;
    degree_ring(cx, y + 2, 0xFFFFFF);
    shadow(cx + 10, y + 1, "C", 0xFFFFFF);
}

static void wx_draw(widget_t *w, int x, int y)
{
    char line[48];
    int n;
    (void)w;

    wx_drawn = 1;                         /* a frame with the current state is on screen */

    if (wx_state == WXS_LOADING || (wx_state == WXS_ERR && !wx.valid)) {
        widget_draw_panel(x, y, WX_W, WX_H);
        if (wx_state == WXS_LOADING) {
            shadow(x + 16, y + WX_H / 2 - 16, "Loading weather...", 0xFFFFFF);
            shadow(x + 16, y + WX_H / 2 + 6,  "locating via IP address", 0xB8C8E0);
        } else {
            shadow(x + 16, y + WX_H / 2 - 16, "Weather unavailable", 0xFFFFFF);
            shadow(x + 16, y + WX_H / 2 + 6,  weather_error_str(wx_err), 0xFFC8C8);
        }
        if (!wx_need) {
            gfx_blend_rect(x + BTN_X, y + BTN_Y, BTN_W, BTN_H, 0x08142C, 110);
            shadow(x + BTN_X + 8, y + BTN_Y + 2, "Refresh", 0xFFFFFF);
        }
        return;
    }

    draw_background(x, y);

    /* readable text over any picture */
    gfx_blend_rect(x, y, WX_W, 32, 0x08142C, 90);
    gfx_blend_rect(x, y + WX_H - 46, WX_W, 46, 0x08142C, 125);
    gfx_blend_rect(x, y, WX_W, 1, 0xFFFFFF, 70);
    gfx_blend_rect(x, y + WX_H - 1, WX_W, 1, 0xFFFFFF, 70);
    gfx_blend_rect(x, y, 1, WX_H, 0xFFFFFF, 70);
    gfx_blend_rect(x + WX_W - 1, y, 1, WX_H, 0xFFFFFF, 70);

    shadow_fit(x + 10, y + 9, BTN_X - 16, wx.city, 0xFFFFFF);

    if (wx_need) {
        shadow(x + BTN_X + 2, y + BTN_Y + 2, "Updating...", 0xD8E8F8);
    } else {
        gfx_blend_rect(x + BTN_X, y + BTN_Y, BTN_W, BTN_H, 0x08142C, 110);
        shadow(x + BTN_X + 8, y + BTN_Y + 2, "Refresh", 0xFFFFFF);
    }

    draw_temperature(x + 16, y + 40, wx.temp_c10);

    shadow(x + 10, y + WX_H - 42, weather_code_text(wx.code), 0xFFFFFF);

    n = 0;
    put(line, &n, "Wind ");
    {
        char t[12];
        weather_temp_str(wx.wind_ms10, t);
        put(line, &n, t);
    }
    put(line, &n, " m/s");
    shadow(x + 10, y + WX_H - 22, line, 0xD8E8F8);
    shadow(x + WX_W - 10 - gfx_text_width("Open-Meteo"), y + WX_H - 22, "Open-Meteo", 0x9FB4D0);

    if (wx_state == WXS_ERR)              /* old data on screen, last update failed */
        shadow(x + WX_W - 10 - gfx_text_width("offline"), y + WX_H - 42, "offline", 0xFFC8C8);
}

const widget_type_t widget_type_weather = {
    "Weather", WX_W, WX_H,
    wx_init, wx_draw, wx_click, wx_tick, 0
};