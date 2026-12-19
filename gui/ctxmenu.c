#include "ctxmenu.h"
#include "glass.h"

#define PADL   28     /* icon gutter */
#define TEXTX  8      /* gap between gutter and label */
#define PADR   28     /* room for the submenu arrow */
#define PADV   2
#define ITEM_H 22
#define SEP_H  7
#define SHADOW 4
#define MIN_W  190

#define KEY_UP   0x80
#define KEY_DOWN 0x81

static const struct ctx_item *it;
static int count, is_open, hov = -1;
static int mx0, my0, mw, mh;

static int is_sep(int i)     { return it[i].label == 0; }
static int is_enabled(int i) { return !is_sep(i) && !(it[i].flags & CTXF_DISABLED); }
static int item_h(int i)     { return is_sep(i) ? SEP_H : ITEM_H; }

static const char *xpm_ico_screen[] = {
"16 16 5 1",
"  c None",
"k c #2B3A4A",
"b c #4A9BE0",
"l c #A8D4F5",
"g c #8A97A5",
"                ",
" kkkkkkkkkkkkkk ",
" kbbbbbbbbbbbbk ",
" kbllllbbbbbbbk ",
" kblllbbbbbbbbk ",
" kbllbbbbbbbbbk ",
" kbbbbbbbbbbbbk ",
" kbbbbbbbbbbbbk ",
" kbbbbbbbbbbbbk ",
" kbbbbbbbbbbbbk ",
" kkkkkkkkkkkkkk ",
"       kk       ",
"       gg       ",
"     kkkkkk     ",
"    kggggggk    ",
"    kkkkkkkk    "
};

static const char *xpm_ico_widgets[] = {
"16 16 4 1",
"  c None",
"k c #2B3A4A",
"t c #3FB6A8",
"w c #FFFFFF",
"     kkkkkk     ",
"   kkttttttkk   ",
"  kttwwwwwwttk  ",
" kttwwwwwwwwttk ",
" ktwwwwkwwwwwtk ",
"kttwwwwkwwwwwttk",
"ktwwwwwkwwwwwwtk",
"ktwwwwwkkkkwwwtk",
"ktwwwwwwwwwwwwtk",
"kttwwwwwwwwwwttk",
" ktwwwwwwwwwwtk ",
" kttwwwwwwwwttk ",
"  kttwwwwwwttk  ",
"   kkttttttkk   ",
"     kkkkkk     ",
"                "
};

static const char *xpm_ico_personalize[] = {
"16 16 7 1",
"  c None",
"k c #5A3B1E",
"p c #E8C08A",
"R c #E04040",
"B c #3C78D8",
"Y c #F2C94C",
"G c #4CAF50",
"                ",
"     kkkkkkk    ",
"   kkppppppppk  ",
"  kpppppppppppk ",
" kppRRppppBBpppk",
"kppRRpppppBBppk ",
"kpppppppppppppk ",
"kppYYpppkkkppppk",
"kppYYppkkkkkpppk",
"kpppppppkkkkppk ",
"kppGGpppppppppk ",
" kpGGppppppppk  ",
"  kppppppppkk   ",
"   kkppppkk     ",
"     kkkk       ",
"                "
};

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
    mw = maxw + PADL + TEXTX + PADR;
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

static int lerp(int a, int b, int i, int n)
{
    return a + (b - a) * i / (n > 1 ? n - 1 : 1);
}

static unsigned int grad(unsigned int c0, unsigned int c1, int i, int n)
{
    int r = lerp((c0 >> 16) & 255, (c1 >> 16) & 255, i, n);
    int g = lerp((c0 >> 8) & 255,  (c1 >> 8) & 255,  i, n);
    int b = lerp(c0 & 255,         c1 & 255,         i, n);
    return (unsigned int)((r << 16) | (g << 8) | b);
}

static int xpm_num(const char **p)
{
    int n = 0;
    while (**p == ' ') (*p)++;
    while (**p >= '0' && **p <= '9') { n = n * 10 + (**p - '0'); (*p)++; }
    return n;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    return (c | 32) - 'a' + 10;
}

static void draw_xpm(int x, int y, const char *const *xpm)
{
    const char *p = xpm[0];
    int w = xpm_num(&p), h = xpm_num(&p), nc = xpm_num(&p), cpp = xpm_num(&p);
    char key[32];
    unsigned int col[32];
    int solid[32];
    int i, px, py, k;

    if (cpp != 1 || nc > 32) return;

    for (i = 0; i < nc; i++) {
        const char *s = xpm[1 + i];
        key[i] = s[0];
        solid[i] = 0;
        col[i] = 0;
        for (s++; *s && *s != '#' && *s != 'N'; s++) ;
        if (*s == '#') {
            for (k = 1; k <= 6; k++)
                col[i] = (col[i] << 4) | (unsigned int)hexv(s[k]);
            solid[i] = 1;
        }
    }

    for (py = 0; py < h; py++) {
        const char *row = xpm[1 + nc + py];
        for (px = 0; px < w && row[px]; px++)
            for (i = 0; i < nc; i++)
                if (row[px] == key[i]) {
                    if (solid[i]) gfx_rect(x + px, y + py, 1, 1, col[i]);
                    break;
                }
    }
}

void ctx_draw(void)
{
    int i, s;

    if (!is_open) return;

    /* soft shadow: stacked faint layers, the body covers the inner part */
    for (s = 1; s <= SHADOW; s++)
        gfx_blend_rect(mx0 + s, my0 + s, mw, mh, 0x000000, 16);

    /* body + border */
    gfx_rect(mx0, my0, mw, mh, 0xF1F1F1);
    gfx_frame(mx0, my0, mw, mh, 0x979797);
    gfx_frame(mx0 + 1, my0 + 1, mw - 2, mh - 2, 0xFAFAFA);

    /* gutter divider: gray line with a white line beside it */
    gfx_rect(mx0 + PADL - 2, my0 + 2, 1, mh - 4, 0xE2E3E3);
    gfx_rect(mx0 + PADL - 1, my0 + 2, 1, mh - 4, 0xFFFFFF);

    for (i = 0; i < count; i++) {
        int y = item_y(i);

        if (is_sep(i)) {
            gfx_rect(mx0 + PADL, y + SEP_H / 2,     mw - PADL - 3, 1, 0xE2E3E3);
            gfx_rect(mx0 + PADL, y + SEP_H / 2 + 1, mw - PADL - 3, 1, 0xFFFFFF);
            continue;
        }

        if (i == hov) {
            int hx = mx0 + 2, hw = mw - 4, r;

            for (r = 0; r < ITEM_H; r++)
                gfx_rect(hx, y + r, hw, 1, grad(0xF6FAFE, 0xD9EAFB, r, ITEM_H));
            gfx_frame(hx, y, hw, ITEM_H, 0xB8D6FB);
            /* knock out the 4 corner pixels for the rounded look */
            gfx_rect(hx, y, 1, 1, 0xF1F1F1);
            gfx_rect(hx + hw - 1, y, 1, 1, 0xF1F1F1);
            gfx_rect(hx, y + ITEM_H - 1, 1, 1, 0xF1F1F1);
            gfx_rect(hx + hw - 1, y + ITEM_H - 1, 1, 1, 0xF1F1F1);
        }

		        if (it[i].icon)
            draw_xpm(mx0 + 5, y + 3, it[i].icon);
	
        gfx_text(mx0 + PADL + TEXTX, y + 4, it[i].label,
                 is_enabled(i) ? 0x000000 : 0x6D6D6D);

#ifdef CTXF_SUBMENU
        if (it[i].flags & CTXF_SUBMENU) {
            int cy = y + ITEM_H / 2, c;
            for (c = 0; c < 4; c++)
                gfx_rect(mx0 + mw - 14 + c, cy - (3 - c), 1, (3 - c) * 2 + 1,
                         is_enabled(i) ? 0x000000 : 0x6D6D6D);
        }
#endif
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
