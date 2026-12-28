/* control.c - Yellowfin Control Panel */
#include "control.h"
#include "graphics.h"

enum { P_HOME, P_LOOK, P_RES, P_SYS };

static int page, cx, cy, cw;

static const char *const home[] = { "Personalization", "Screen resolution", "System" };
static const char *const look[] = { "Moonsky", "Suncastle", "Default" };
/* same order as res_w / res_h in deskt.c */
static const char *const res[] = { "1920 x 1080", "1600 x 900", "1360 x 768",
                                   "1280 x 720", "1024 x 600", "1024 x 576" };
static const char *const sys[] = { "About this version (fishver)" };

static const char *const *items(int *n, int *h)
{
    *h = 30;
    if (page == P_HOME) { *n = 3; *h = 56; return home; }
    if (page == P_LOOK) { *n = 3; return look; }
    if (page == P_RES)  { *n = 6; return res; }
    *n = 1;
    return sys;
}

static int hit(int mx, int my, int x, int y, int w, int h)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static void button(int x, int y, int w, int h, const char *s)
{
    gfx_rect(x, y, w, h, 0x00707070);
    gfx_rect(x + 1, y + 1, w - 2, h - 2, 0x00FFFFFF);
    gfx_text(x + 12, y + (h - 14) / 2, s, 0x00202020);
}

void control_open(void) { page = P_HOME; }

void control_draw(int x, int y, int w, int h)
{
    int n, ih, i;
    const char *const *list = items(&n, &ih);

    cx = x; cy = y; cw = w;
    gfx_rect(x, y, w, h, 0x00F0F0F0);
    gfx_text(x + 20, y + 14, page == P_HOME ? "Control Panel" : home[page - 1], 0x00003399);

    for (i = 0; i < n; i++)
        button(x + 20, y + 44 + i * (ih + 8), w - 40, ih, list[i]);

    if (page != P_HOME)
        button(x + w - 100, y + 8, 80, 26, "< Back");
}

int control_click(int mx, int my)
{
    int n, ih, i;

    items(&n, &ih);
    if (page != P_HOME && hit(mx, my, cx + cw - 100, cy + 8, 80, 26)) {
        page = P_HOME;
        return CTL_REDRAW;
    }
    for (i = 0; i < n; i++) {
        if (!hit(mx, my, cx + 20, cy + 44 + i * (ih + 8), cw - 40, ih))
            continue;
        if (page == P_HOME) { page = i + 1; return CTL_REDRAW; }
        if (page == P_LOOK) return CTL_WALL + i;
        if (page == P_RES)  return CTL_RES + i;
        return CTL_FISHVER;
    }
    return CTL_NONE;
}