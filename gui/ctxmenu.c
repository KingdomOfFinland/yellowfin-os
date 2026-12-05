#include "ctxmenu.h"
#include "glass.h"

#define PADL   28     /* left gutter (room for icons later) */
#define PADR   24
#define PADV   4
#define ITEM_H 24
#define SEP_H  9
#define SHADOW 5
#define MIN_W  190

#define KEY_UP   0x80
#define KEY_DOWN 0x81

static const struct ctx_item *it;
static int count, is_open, hov = -1;
static int mx0, my0, mw, mh;

static int is_sep(int i)     { return it[i].label == 0; }
static int is_enabled(int i) { return !is_sep(i) && !(it[i].flags & CTXF_DISABLED); }
static int item_h(int i)     { return is_sep(i) ? SEP_H : ITEM_H; }

static int item_y(int i)
{
    int y = my0 + PADV, k;

    for (k = 0; k < i; k++)
        y += item_h(k);
    return y;
}

static int inside_menu(int px, int py)
{
    return px >= mx0 && py >= my0 && px < mx0 + mw && py < my0 + mh;
}

/* index of the item under the pointer, or -1 */
static int idx_at(int px, int py)
{
    int i, y;

    if (!inside_menu(px, py))
        return -1;
    y = my0 + PADV;
    for (i = 0; i < count; i++) {
        if (py >= y && py < y + item_h(i))
            return i;
        y += item_h(i);
    }
    return -1;
}

void ctx_open(int x, int y, const struct ctx_item *items, int n)
{
    int i, tw, maxw = 0, limit;

    it = items;
    count = n;
    hov = -1;

    mh = PADV * 2;
    for (i = 0; i < n; i++) {
        mh += item_h(i);
        if (!is_sep(i)) {
            tw = gfx_text_width(it[i].label);
            if (tw > maxw) maxw = tw;
        }
    }
    mw = maxw + PADL + PADR;
    if (mw < MIN_W) mw = MIN_W;

    limit = (int)gfx_h() - GLASS_TASKBAR_H;
    if (x + mw + SHADOW > (int)gfx_w()) x = (int)gfx_w() - mw - SHADOW;
    if (y + mh + SHADOW > limit)        y = limit - mh - SHADOW;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    mx0 = x;
    my0 = y;
    is_open = 1;
}

void ctx_close(void)   { is_open = 0; hov = -1; }
int  ctx_is_open(void) { return is_open; }

void ctx_rect(int *x, int *y, int *w, int *h)
{
    *x = mx0;
    *y = my0;
    *w = mw + SHADOW;
    *h = mh + SHADOW;
}

void ctx_draw(void)
{
    int i;

    if (!is_open) return;

    gfx_blend_rect(mx0 + SHADOW, my0 + SHADOW, mw, mh, 0x000000, 70);   /* shadow */
    gfx_blend_rect(mx0, my0, mw, mh, 0xF2F7FC, 238);                    /* body */
    gfx_frame(mx0, my0, mw, mh, 0x2A4A70);
    gfx_frame(mx0 + 1, my0 + 1, mw - 2, mh - 2, 0xDCEBFA);

    for (i = 0; i < count; i++) {
        int y = item_y(i);

        if (is_sep(i)) {
            gfx_rect(mx0 + PADL, y + SEP_H / 2, mw - PADL - 8, 1, 0xA8BCD2);
            continue;
        }
        if (i == hov) {
            gfx_blend_rect(mx0 + 3, y, mw - 6, ITEM_H, 0x78B4F0, 110);
            gfx_frame(mx0 + 3, y, mw - 6, ITEM_H, 0x8FC0F0);
        }
        gfx_text(mx0 + PADL, y + 4, it[i].label, is_enabled(i) ? 0x10243C : 0x8A9AAA);
    }
}

int ctx_hover(int mx, int my)
{
    int h = idx_at(mx, my);

    if (h >= 0 && !is_enabled(h))
        h = -1;
    if (h == hov)
        return 0;
    hov = h;
    return 1;
}

static int pick(int i)
{
    int id = it[i].id;

    ctx_close();
    return id;
}

int ctx_click(int mx, int my)
{
    int i;

    if (!is_open)
        return CTX_OUTSIDE;
    if (!inside_menu(mx, my)) {
        ctx_close();
        return CTX_OUTSIDE;
    }
    i = idx_at(mx, my);
    if (i < 0 || !is_enabled(i))
        return CTX_STAY;
    return pick(i);
}

int ctx_key(int k)
{
    int i, step;

    if (!is_open)
        return CTX_OUTSIDE;

    if (k == 27) {
        ctx_close();
        return CTX_OUTSIDE;
    }
    if (k == '\n') {
        if (hov >= 0)
            return pick(hov);
        return CTX_STAY;
    }
    if (k == KEY_UP || k == KEY_DOWN) {
        step = (k == KEY_DOWN) ? 1 : -1;
        i = hov;
        for (int tries = 0; tries < count; tries++) {
            i += step;
            if (i < 0) i = count - 1;
            if (i >= count) i = 0;
            if (is_enabled(i)) { hov = i; break; }
        }
    }
    return CTX_STAY;
}
