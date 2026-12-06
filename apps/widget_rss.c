
/* apps/widget_rss.c - Iltalehti RSS desktop widget */

#include "widget.h"
#include "feed.h"
#include "glass.h"

#define RSS_URL "https://www.iltalehti.fi/rss.xml"

#define W_FILL(x,y,w,h,c,a) gfx_blend_rect((x),(y),(w),(h),(c),(a))
#define W_TEXT(x,y,s,c)     gfx_text((x),(y),(s),(c))
#define W_TEXT_W(s)         gfx_text_width(s)

#define RSS_W 360
#define RSS_H 250
#define RSS_PER_PAGE 4

typedef struct {
    int active;
    int result;
    feed_t feed;
} rss_state_t;

/* One independent feed buffer per possible widget instance. */
static rss_state_t rss_states[WIDGET_MAX];

static void rss_refresh(rss_state_t *s)
{
    if (!s) return;

    s->result = feed_fetch(RSS_URL, &s->feed);
}

/* Find a free state buffer for this widget. */
static void rss_init(widget_t *w)
{
    int i;

    w->user[0] = 0;
    w->data = 0;

    for (i = 0; i < WIDGET_MAX; i++) {
        if (!rss_states[i].active) {
            rss_states[i].active = 1;
            rss_states[i].result = 0;
            rss_states[i].feed.count = 0;

            w->data = &rss_states[i];

            /* Initial fetch: only happens when the widget is created. */
            rss_refresh(&rss_states[i]);
            return;
        }
    }
}

static void rss_destroy(widget_t *w)
{
    rss_state_t *s = (rss_state_t *)w->data;

    if (s) {
        s->active = 0;
        s->feed.count = 0;
    }

    w->data = 0;
}

static int rss_page_count(const rss_state_t *s)
{
    if (!s || s->feed.count <= 0) return 1;
    return (s->feed.count + RSS_PER_PAGE - 1) / RSS_PER_PAGE;
}

static void rss_draw(widget_t *w, int x, int y)
{
    rss_state_t *s = (rss_state_t *)w->data;
    int page, pages, first, i;

    widget_draw_panel(x, y, RSS_W, RSS_H);

    W_TEXT(x + 13, y + 10, "Iltalehti", 0xFFFFFF);
    W_TEXT(x + 13, y + 29, "Latest news", 0x9EACC0);

    /* Refresh button */
    W_FILL(x + RSS_W - 91, y + 8, 78, 23, 0x30445F, 220);
    W_TEXT(x + RSS_W - 80, y + 15, "Refresh", 0xFFFFFF);

    W_FILL(x + 10, y + 56, RSS_W - 20, 1, 0xFFFFFF, 55);

    if (!s) {
        W_TEXT(x + 13, y + 75, "Widget unavailable", 0xFFAAAA);
        return;
    }

    if (s->result < 0) {
        W_TEXT(x + 13, y + 76, "Could not load news:", 0xFFAAAA);
        widget_text_ellipsis(
            x + 13, y + 96, RSS_W - 26,
            feed_error_str(s->result), 0xFFFFFF
        );
        W_TEXT(x + 13, y + 126, "Press Refresh to try again.", 0xB0B8C8);
        return;
    }

    if (s->feed.count <= 0) {
        W_TEXT(x + 13, y + 76, "No news available.", 0xB0B8C8);
        return;
    }

    pages = rss_page_count(s);
    page = w->user[0];

    if (page < 0) page = 0;
    if (page >= pages) page = pages - 1;
    w->user[0] = page;

    first = page * RSS_PER_PAGE;

    for (i = 0; i < RSS_PER_PAGE; i++) {
        int index = first + i;
        int iy = y + 65 + i * 38;
        const feed_item_t *it;

        if (index >= s->feed.count) break;

        it = &s->feed.items[index];

        /* News headline */
        widget_text_ellipsis(
            x + 13, iy, RSS_W - 26,
            it->title, 0xFFFFFF
        );

        /* Date */
        if (it->date[0])
            widget_text_ellipsis(
                x + 13, iy + 17, RSS_W - 26,
                it->date, 0x91A4BD
            );

        if (i != RSS_PER_PAGE - 1)
            W_FILL(x + 13, iy + 34, RSS_W - 26, 1,
                   0xFFFFFF, 30);
    }

    /* Navigation footer */
    W_FILL(x + 10, y + RSS_H - 35, RSS_W - 20, 1,
           0xFFFFFF, 55);

    W_TEXT(x + 13, y + RSS_H - 24, "< Prev", 0xFFFFFF);

    {
        char page_text[24];
        int n = 0;
        int a = page + 1;
        int b = pages;
        char tmp[10];
        int k = 0;

        page_text[n++] = 'P';
        page_text[n++] = 'a';
        page_text[n++] = 'g';
        page_text[n++] = 'e';
        page_text[n++] = ' ';

        do {
            tmp[k++] = (char)('0' + a % 10);
            a /= 10;
        } while (a && k < 9);

        while (k) page_text[n++] = tmp[--k];

        page_text[n++] = '/';

        k = 0;
        do {
            tmp[k++] = (char)('0' + b % 10);
            b /= 10;
        } while (b && k < 9);

        while (k) page_text[n++] = tmp[--k];

        page_text[n] = 0;

        W_TEXT(x + 145, y + RSS_H - 24,
               page_text, 0xB0B8C8);
    }

    W_TEXT(x + RSS_W - 65, y + RSS_H - 24,
           "Next >", 0xFFFFFF);
}

static int rss_click(widget_t *w, int lx, int ly)
{
    rss_state_t *s = (rss_state_t *)w->data;
    int pages;

    if (!s) return 0;

    /* Refresh button */
    if (lx >= RSS_W - 96 && lx < RSS_W - 8 &&
        ly >= 5 && ly < 36) {
        rss_refresh(s);
        w->user[0] = 0;
        return 1;
    }

    /* Previous page */
    if (ly >= RSS_H - 32 && lx >= 5 && lx < 90) {
        if (w->user[0] > 0) {
            w->user[0]--;
        }
        return 1;
    }

    /* Next page */
    if (ly >= RSS_H - 32 && lx >= RSS_W - 90 &&
        lx < RSS_W - 5) {
        pages = rss_page_count(s);

        if (w->user[0] + 1 < pages) {
            w->user[0]++;
        }
        return 1;
    }

    /* Other areas can still be used to drag the widget. */
    return 0;
}

const widget_type_t widget_type_rss = {
    "RSS News",
    RSS_W,
    RSS_H,
    rss_init,
    rss_draw,
    rss_click,
    0,
    rss_destroy
};
