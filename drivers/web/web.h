#ifndef WEB_H
#define WEB_H

/*
 * web.h - HTML parser and layout engine
 * YellowfinOS
 *
 * Feed it a page, lay it out for a width, and read back a display list: text
 * runs, rules and bullets with positions, styles and link numbers. It knows
 * nothing about fonts or screens. A backend (the text console in web_text.c,
 * a window later) supplies the text measuring and draws the items.
 */

#include "e1000.h"                  /* u8, u16, u32 */

/* Text style bits (web_item_t.style) */
#define WS_BOLD       1
#define WS_ITALIC     2
#define WS_MONO       4
#define WS_UNDERLINE  8
#define WS_HEADING   16             /* part of an h1..h6 */

/* Colors (web_item_t.color): the backend picks the real values */
#define WC_TEXT  0
#define WC_LINK  1
#define WC_DIM   2                  /* image alt text, [n] link numbers */

/* Item kinds */
#define WI_TEXT    1                /* text run */
#define WI_RULE    2                /* <hr>: horizontal line across w */
#define WI_BULLET  3                /* list bullet; text is the glyph to draw */

typedef struct {
    u8   kind;
    u8   style;
    u8   size;                      /* 1 = normal, 2..4 = headings */
    u8   color;
    short x;                        /* in the backend's units, from the left */
    unsigned short w, h;
    int  y;                         /* from the top of the page */
    unsigned int text;              /* offset into the text pool */
    unsigned short len;
    short link;                     /* link number (0-based) or -1 */
} web_item_t;

typedef struct {
    /* Width of s[0..len) in the backend's units when drawn in this style. */
    int (*text_w)(const char *s, int len, int style, int size);
    /* Height of one line of this style. */
    int (*line_h)(int style, int size);
    int unit;                       /* list indent / bullet column width */
    int gap_block;                  /* space between paragraphs */
    int link_numbers;               /* 1: add a dim "[n]" after every link */
    int max_size;                   /* largest heading size the backend draws */
} web_metrics_t;

/* ---- loading ---- */
void web_begin(void);                           /* start a new page */
void web_feed(const u8 *data, u16 len);         /* an http_sink_t */
void web_set_plain(int plain);                  /* 1: show as preformatted text */
int  web_truncated(void);                       /* 1: page was too big, cut off */

/* ---- layout (can be repeated, for example after a resize) ---- */
/* Lays the page out for width and returns its height. */
int  web_layout(int width, const web_metrics_t *m);

/* ---- results ---- */
const char *web_title(void);                    /* "" if none */
const char *web_base(void);                     /* <base href>, "" if none */
int  web_item_count(void);
const web_item_t *web_item(int i);
const char *web_item_text(const web_item_t *it);   /* NUL-terminated */
int  web_link_count(void);
const char *web_link_href(int link);            /* as written in the page */
int  web_anchor_y(const char *id);              /* y of #id, or -1 */
int  web_hit_link(int x, int y);                /* link at that point, or -1 */

#endif
