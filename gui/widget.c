/* gui/widget.c - Yellowfin desktop widgets */
#include "widget.h"
#include "glass.h"      /* gfx_w/gfx_h/gfx_text/gfx_text_width/gfx_blend_rect, GLASS_TASKBAR_H */
#include "widget_clock.h"
#include "widget_weather.h"

/* =====================================================================
 * ADAPTER: the only place that touches the graphics code.
 * Colors are 0xRRGGBB, alpha is 0..255 (like gfx_blend_rect in deskt.c).
 * ===================================================================== */
#define W_FILL(x, y, w, h, rgb, a)  gfx_blend_rect((x), (y), (w), (h), (rgb), (a))
#define W_TEXT(x, y, s, rgb)        gfx_text((x), (y), (s), (rgb))
#define W_TEXT_W(s)                 gfx_text_width(s)
#define W_SCREEN_W()                ((int)gfx_w())
#define W_SCREEN_H()                ((int)gfx_h() - GLASS_TASKBAR_H)   /* usable height */
/* ===================================================================== */

static const widget_type_t *types[WIDGET_TYPES_MAX];
static int n_types;

static widget_t slots[WIDGET_MAX];
static int zorder[WIDGET_MAX];   /* slot indices, last = topmost */
static int n_z;

static widget_t *drag_w;
static int drag_dx, drag_dy;
static int dirty_x, dirty_y, dirty_w, dirty_h;

/* ---------- registry ---------- */

int widget_register(const widget_type_t *t)
{
    if (!t || n_types >= WIDGET_TYPES_MAX) return -1;
    types[n_types] = t;
    return n_types++;
}

int widget_type_count(void) { return n_types; }

const widget_type_t *widget_type_get(int i)
{
    return (i >= 0 && i < n_types) ? types[i] : 0;
}

/* ---------- instances ---------- */

static int slot_index(const widget_t *w) { return (int)(w - slots); }

static void z_raise(int slot)
{
    int i, pos = -1;
    for (i = 0; i < n_z; i++) if (zorder[i] == slot) { pos = i; break; }
    if (pos < 0 || pos == n_z - 1) return;
    for (i = pos; i < n_z - 1; i++) zorder[i] = zorder[i + 1];
    zorder[n_z - 1] = slot;
}

static int clampi(int v, int lo, int hi)
{
    if (v > hi) v = hi;
    if (v < lo) v = lo;
    return v;
}

widget_t *widget_add(int type_index, int x, int y)
{
    int i;
    const widget_type_t *t = widget_type_get(type_index);
    if (!t) return 0;
    for (i = 0; i < WIDGET_MAX; i++) {
        if (!slots[i].used) {
            widget_t *w = &slots[i];
            int k;
            w->used = 1;
            w->type = t;
            w->hover = 0;
            w->data = 0;
            for (k = 0; k < 8; k++) w->user[k] = 0;
            w->x = clampi(x, 0, W_SCREEN_W() - t->w);   /* keep it fully visible */
            w->y = clampi(y, 0, W_SCREEN_H() - t->h);
            zorder[n_z++] = i;
            if (t->init) t->init(w);
            return w;
        }
    }
    return 0;
}

void widget_remove(widget_t *w)
{
    int i, slot, pos = -1;
    if (!w || !w->used) return;
    slot = slot_index(w);
    if (w->type && w->type->destroy) w->type->destroy(w);
    for (i = 0; i < n_z; i++) if (zorder[i] == slot) { pos = i; break; }
    if (pos >= 0) {
        for (i = pos; i < n_z - 1; i++) zorder[i] = zorder[i + 1];
        n_z--;
    }
    if (drag_w == w) drag_w = 0;
    w->used = 0;
}

widget_t *widget_at(int mx, int my)
{
    int i;
    for (i = n_z - 1; i >= 0; i--) {
        widget_t *w = &slots[zorder[i]];
        if (mx >= w->x && mx < w->x + w->type->w &&
            my >= w->y && my < w->y + w->type->h)
            return w;
    }
    return 0;
}

/* ---------- frame hooks ---------- */

int widget_tick(void)
{
    int i, redraw = 0;
    for (i = 0; i < n_z; i++) {
        widget_t *w = &slots[zorder[i]];
        if (w->type->tick && w->type->tick(w)) redraw = 1;
    }
    return redraw;
}

void widget_draw_all(void)
{
    int i;
    for (i = 0; i < n_z; i++) {            /* bottom to top */
        widget_t *w = &slots[zorder[i]];
        if (w->type->draw) w->type->draw(w, w->x, w->y);
    }
}

/* ---------- mouse ---------- */

int widget_dragging(void) { return drag_w != 0; }

void widget_dirty_rect(int *x, int *y, int *w, int *h)
{
    *x = dirty_x; *y = dirty_y; *w = dirty_w; *h = dirty_h;
}

int widget_mouse_move(int mx, int my)
{
    int i, changed = 0;
    widget_t *top = widget_at(mx, my);

    for (i = 0; i < WIDGET_MAX; i++) {
        if (slots[i].used) {
            int now = (&slots[i] == top);
            if (slots[i].hover != now) { slots[i].hover = now; changed = 1; }
        }
    }

    if (drag_w) {
        int ww = drag_w->type->w, hh = drag_w->type->h;
        int ox = drag_w->x, oy = drag_w->y;
        int nx = clampi(mx - drag_dx, 0, W_SCREEN_W() - ww);
        int ny = clampi(my - drag_dy, 0, W_SCREEN_H() - hh);

        if (nx != ox || ny != oy) {
            int x0 = (ox < nx ? ox : nx) - 2;
            int y0 = (oy < ny ? oy : ny) - 2;
            int x1 = (ox > nx ? ox : nx) + ww + 2;
            int y1 = (oy > ny ? oy : ny) + hh + 2;
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > W_SCREEN_W()) x1 = W_SCREEN_W();
            if (y1 > W_SCREEN_H()) y1 = W_SCREEN_H();
            dirty_x = x0; dirty_y = y0; dirty_w = x1 - x0; dirty_h = y1 - y0;
            drag_w->x = nx;
            drag_w->y = ny;
            changed = 1;
        }
    }
    return changed;
}

int widget_mouse_button(int mx, int my, int button, int down)
{
    widget_t *w;

    if (!down) {                       /* release */
        if (drag_w) { drag_w = 0; return 1; }
        return 0;
    }

    w = widget_at(mx, my);
    if (!w) return 0;

    z_raise(slot_index(w));

    if (button == 1) {
        if (w->type->click && w->type->click(w, mx - w->x, my - w->y))
            return 1;
        drag_w = w;                    /* not handled -> drag the widget */
        drag_dx = mx - w->x;
        drag_dy = my - w->y;
        return 1;
    }
    return 1;                          /* right button: caller shows the menu */
}

/* ---------- drawing helpers ---------- */

/* corner insets for a radius-6 rounded rectangle, outermost row first */
static const unsigned char corner_ins[6] = { 4, 2, 1, 1, 0, 0 };
#define PANEL_R 6

/* distance (in rows) from the nearest horizontal edge, capped at PANEL_R */
static int edge_dist(int i, int h)
{
    if (i < PANEL_R) return i;
    if (i >= h - PANEL_R) return h - 1 - i;
    return PANEL_R;
}

static int inset_for(int d)
{
    return d < PANEL_R ? corner_ins[d] : 0;
}

void widget_draw_panel(int x, int y, int w, int h)
{
    const unsigned int body = 0x101828;   /* dark blue-ish glass, alpha 192 */
    int i;

    if (h < 2 * PANEL_R || w < 2 * PANEL_R) return;

    for (i = 0; i < h; i++) {             /* body */
        int s = inset_for(edge_dist(i, h));
        W_FILL(x + s, y + i, w - 2 * s, 1, body, 192);
    }

    for (i = 0; i < h; i++) {             /* faint light border */
        int d = edge_dist(i, h);
        int s = inset_for(d);
        if (i == 0 || i == h - 1) {
            W_FILL(x + s, y + i, w - 2 * s, 1, 0xFFFFFF, 80);
        } else {
            int s_in = inset_for(d + 1 > PANEL_R ? PANEL_R : d + 1);
            int span = (d < PANEL_R) ? (s - s_in + 1) : 1;
            if (span < 1) span = 1;
            W_FILL(x + s, y + i, span, 1, 0xFFFFFF, 80);
            W_FILL(x + w - s - span, y + i, span, 1, 0xFFFFFF, 80);
        }
    }
}

void widget_text_ellipsis(int x, int y, int maxw, const char *s, unsigned int rgb)
{
    char buf[128];
    int n = 0;

    while (s[n] && n < 120) { buf[n] = s[n]; n++; }
    buf[n] = 0;

    if (W_TEXT_W(buf) <= maxw) { W_TEXT(x, y, buf, rgb); return; }

    while (n > 0) {                    /* trim until "text..." fits */
        n--;
        buf[n] = '.'; buf[n + 1] = '.'; buf[n + 2] = '.'; buf[n + 3] = 0;
        if (W_TEXT_W(buf) <= maxw) break;
    }
    W_TEXT(x, y, buf, rgb);
}

/* =====================================================================
 * Built-in test widget: checks drawing, hover, click, drag and the
 * ellipsis helper before any real widget exists.
 * ===================================================================== */

static void test_draw(widget_t *w, int x, int y)
{
    char num[16];
    int v = w->user[0], n = 0;

    widget_draw_panel(x, y, w->type->w, w->type->h);
    W_TEXT(x + 12, y + 10, "Test widget", 0xFFFFFF);
    widget_text_ellipsis(x + 12, y + 32, w->type->w - 24,
                         "This is a very long line to test the ellipsis helper",
                         w->hover ? 0xFFE890 : 0xB0B8C8);

    if (v == 0) num[n++] = '0';
    else {
        char t[12];
        int k = 0;
        while (v > 0 && k < 11) { t[k++] = (char)('0' + v % 10); v /= 10; }
        while (k > 0) num[n++] = t[--k];
    }
    num[n] = 0;
    W_TEXT(x + 12, y + 56, "Clicks:", 0xB0B8C8);
    W_TEXT(x + 12 + W_TEXT_W("Clicks: "), y + 56, num, 0xFFFFFF);
}

/* the bottom strip counts a click; elsewhere falls through to a drag */
static int test_click(widget_t *w, int lx, int ly)
{
    (void)lx;
    if (ly >= w->type->h - 32) { w->user[0]++; return 1; }
    return 0;
}

const widget_type_t widget_type_test = {
    "Test widget", 220, 90,
    0, test_draw, test_click, 0, 0
};

/* ---------- init ---------- */

void widget_init(void)
{
    int i;
    n_types = 0;
    n_z = 0;
    drag_w = 0;
    for (i = 0; i < WIDGET_MAX; i++) slots[i].used = 0;
    widget_register(&widget_type_test);
    widget_register(&widget_type_rss);      /* whatever yours is called */
    widget_register(&widget_type_clock);    /* add this */
	widget_register(&widget_type_weather);
}