/*
 * web_text.c - text-mode browser: the "web" shell command
 * YellowfinOS
 *
 * Fetches a page, lays it out in character cells and prints it a screenful at
 * a time. Links are numbered ("[3]") and followed with "web 3".
 *
 *   web <url>        open a page (https:// is assumed when there is no scheme)
 *   web <n>          follow link n
 *   web more | m     next screenful
 *   web back | b     previous page
 *   web links | l    list the links on the page
 *   web rows <n>     screenful size (default 22)
 *   web cols <n>     line width (default 80), re-wraps the page
 *
 * Output goes through the kernel's console functions kputs/kputc/kputu. They
 * are declared here under other names (bound to those symbols with asm labels)
 * so this file never clashes with the kernel's own prototypes.
 */

#include "web.h"
#include "http_fetch.h"
#include "url.h"
#include "tls/tls.h"
#include "console.h"

extern void out_s(const char *s) __asm__("kputs");
extern void out_c(char c)        __asm__("kputc");
extern void out_u(u32 v)         __asm__("kputu");

#define COLS_MAX   120
#define ROWS_MAX   50
#define HIST_MAX   8

static int  cols = 80;
static int  page_rows = 22;
static int  page_h;                     /* total rows of the laid out page */
static int  top_row;                    /* first row not yet shown */
static char cur_url[URL_MAX];
static char hist[HIST_MAX][URL_MAX];
static int  hist_n;
static char rowbuf[ROWS_MAX][COLS_MAX + 1];

/* ---- backend metrics: one cell per character ---------------------------------- */

static int m_text_w(const char *s, int len, int style, int size)
{
    (void)s;
    (void)style;
    (void)size;
    return len;
}

static int m_line_h(int style, int size)
{
    (void)style;
    (void)size;
    return 1;
}

static const web_metrics_t metrics = {
    m_text_w, m_line_h,
    2,          /* unit: list indent */
    1,          /* gap between paragraphs: one blank row */
    1,          /* number the links */
    1           /* no bigger headings */
};

/* ---- little helpers ------------------------------------------------------------- */

static int starts(const char *s, const char *p)
{
    while (*p) {
        char a = *s, b = *p;

        if (a >= 'A' && a <= 'Z')
            a = (char)(a + 32);
        if (a != b)
            return 0;
        s++;
        p++;
    }
    return 1;
}

static int word_is(const char *a, const char *w)
{
    while (*w) {
        if (*a != *w)
            return 0;
        a++;
        w++;
    }
    return *a == 0 || *a == ' ';
}

static int all_digits(const char *a, int *value)
{
    int v = 0;

    if (*a < '0' || *a > '9')
        return 0;
    while (*a >= '0' && *a <= '9') {
        v = v * 10 + (*a - '0');
        if (v > 100000)
            v = 100000;
        a++;
    }
    while (*a == ' ')
        a++;
    if (*a)
        return 0;
    *value = v;
    return 1;
}

static void copy(char *dst, int cap, const char *src)
{
    int i;

    for (i = 0; src[i] && i < cap - 1; i++)
        dst[i] = src[i];
    dst[i] = 0;
}

/* ---- drawing rows ------------------------------------------------------------------ */

static void show_rows(int r0, int r1)
{
    int i, k, r;

    if (r1 - r0 > ROWS_MAX)
        r1 = r0 + ROWS_MAX;
    for (r = 0; r < r1 - r0; r++) {
        for (k = 0; k < cols; k++)
            rowbuf[r][k] = ' ';
        rowbuf[r][cols] = 0;
    }

    for (i = 0; i < web_item_count(); i++) {
        const web_item_t *it = web_item(i);
        const char *txt;
        int row = it->y - r0, x = it->x;

        if (it->y < r0 || it->y >= r1)
            continue;
        txt = web_item_text(it);

        if (it->kind == WI_RULE) {
            for (k = 0; k < (int)it->w && x + k < cols; k++)
                if (x + k >= 0)
                    rowbuf[row][x + k] = '-';
        } else {
            for (k = 0; k < it->len && x + k < cols; k++) {
                char c = txt[k];

                if (x + k < 0)
                    continue;
                if ((it->style & WS_HEADING) && c >= 'a' && c <= 'z')
                    c = (char)(c - 32);
                rowbuf[row][x + k] = c;
            }
        }
    }

    for (r = 0; r < r1 - r0; r++) {
        int end = cols;

        while (end > 0 && rowbuf[r][end - 1] == ' ')
            end--;
        rowbuf[r][end] = 0;
        out_s(rowbuf[r]);
        out_c('\n');
    }
}

static void show_page(void)
{
    int r1 = top_row + page_rows;

    if (r1 > page_h)
        r1 = page_h;
    show_rows(top_row, r1);

    out_s("-- rows ");
    out_u((u32)(top_row + 1));
    out_s("-");
    out_u((u32)r1);
    out_s(" of ");
    out_u((u32)page_h);
    if (r1 < page_h)
        out_s(" | web more");
    if (web_link_count()) {
        out_s(" | web 1-");
        out_u((u32)web_link_count());
        out_s(" opens a link");
    }
    out_s(" --\n");
    top_row = r1;
}

static void relayout(void)
{
    page_h = web_layout(cols, &metrics);
    if (web_truncated())
        out_s("(page too large: showing the first part)\n");
}

/* ---- loading ---------------------------------------------------------------------------- */

static http_info_t *cur_info;
static int type_checked, type_ok, type_plain;

/* Called with the body pieces; looks at the Content-Type once, before the
   first piece, so images and other binaries never fill the page buffer. */
static void load_sink(const u8 *d, u16 n)
{
    if (!type_checked) {
        const char *t = cur_info ? cur_info->content_type : "";

        type_checked = 1;
        type_ok = 1;
        type_plain = 0;
        if (t[0] && !starts(t, "text/html") && !starts(t, "application/xhtml")) {
            if (starts(t, "text/") || starts(t, "application/json") ||
                starts(t, "application/xml") || starts(t, "application/javascript"))
                type_plain = 1;
            else
                type_ok = 0;
        }
    }
    if (type_ok)
        web_feed(d, n);
}

static void print_error(int r)
{
    switch (r) {
    case HTTP_ERR_DNS:     out_s("DNS lookup failed"); break;
    case HTTP_ERR_CONNECT: out_s("could not connect (timed out)"); break;
    case HTTP_ERR_REFUSED: out_s("connection refused"); break;
    case HTTP_ERR_REQUEST: out_s("not a valid http(s) URL"); break;
    case HTTP_ERR_SEND:    out_s("send failed"); break;
    case HTTP_ERR_RESET:   out_s("connection reset by peer"); break;
    case HTTP_ERR_TIMEOUT: out_s("timed out"); break;
    case HTTP_ERR_REDIR:   out_s("too many redirects"); break;
    case HTTP_ERR_PROTO:   out_s("bad or unsupported response"); break;
    case HTTP_ERR_TLS:
        out_s("TLS failed: ");
        out_s(tls_last_error());
        break;
    default:               out_s("error"); break;
    }
    out_c('\n');
}

static void goto_fragment(const char *frag)
{
    int ay;

    if (!frag[0])
        return;
    ay = web_anchor_y(frag);
    if (ay >= 0)
        top_row = ay;
    else
        out_s("(no such anchor on this page)\n");
}

static void navigate(const char *url, int push)
{
    http_info_t info;
    url_t u;
    int r;
    char frag[48];

    frag[0] = 0;
    if (url_parse(url, &u) == 0)
        copy(frag, sizeof(frag), u.frag);

    out_s("Loading ");
    out_s(url);
    out_s(" ...\n");

    web_begin();
    type_checked = 0;
    type_ok = 1;
    type_plain = 0;
    cur_info = &info;
    info.content_type[0] = 0;
    r = http_fetch(url, load_sink, &info);
    cur_info = 0;

    if (r != HTTP_OK) {
        out_s("--- ");
        print_error(r);
        page_h = 0;                             /* the old page is gone */
        top_row = 0;
        return;
    }
    if (info.redirects) {
        out_s("(redirected to ");
        out_s(info.final_url);
        out_s(")\n");
    }
    if (info.status != 200) {
        out_s("HTTP status ");
        out_u((u32)info.status);
        out_c('\n');
    }
    if (!type_ok) {
        out_s("--- cannot show ");
        out_s(info.content_type);
        out_s(" yet (");
        out_u(info.body_bytes);
        out_s(" bytes)\n");
        page_h = 0;
        top_row = 0;
        return;
    }

    if (push && cur_url[0]) {
        int k;

        if (hist_n == HIST_MAX) {
            for (k = 1; k < HIST_MAX; k++)
                copy(hist[k - 1], URL_MAX, hist[k]);
            hist_n--;
        }
        copy(hist[hist_n++], URL_MAX, cur_url);
    }
    copy(cur_url, URL_MAX, info.final_url);

    web_set_plain(type_plain);
    relayout();
    top_row = 0;
    goto_fragment(frag);

    if (web_title()[0]) {
        out_s("== ");
        out_s(web_title());
        out_s(" ==\n");
    }
    show_page();
}

/* ---- commands ------------------------------------------------------------------------------ */

static void follow(int n)
{
    char base[URL_MAX], target[URL_MAX];
    const char *href;

    if (n < 1 || n > web_link_count()) {
        out_s("no such link (this page has ");
        out_u((u32)web_link_count());
        out_s(")\n");
        return;
    }
    href = web_link_href(n - 1);

    if (href[0] == '#') {                       /* same page */
        goto_fragment(href + 1);
        show_page();
        return;
    }

    copy(base, sizeof(base), cur_url);
    if (web_base()[0] && url_resolve(cur_url, web_base(), target, sizeof(target)) == 0)
        copy(base, sizeof(base), target);

    if (url_resolve(base, href, target, sizeof(target))) {
        out_s("link [");
        out_u((u32)n);
        out_s("] is not an http(s) link: ");
        out_s(href);
        out_c('\n');
        return;
    }
    navigate(target, 1);
}

static void list_links(void)
{
    int i, n = web_link_count();

    for (i = 0; i < n; i++) {
        out_c('[');
        out_u((u32)(i + 1));
        out_s("] ");
        out_s(web_link_href(i));
        out_c('\n');
    }
    if (!n)
        out_s("no links\n");
}

int web_cmd(const char *a)
{
    int v;

    while (*a == ' ')
        a++;

    if (!*a) {
        out_s("usage: web <url> | web <n> | web more | back | links | rows <n> | cols <n>\n");
        return 0;
    }

    if (word_is(a, "more") || word_is(a, "m")) {
        if (top_row >= page_h)
            out_s("end of page\n");
        else
            show_page();
    } else if (word_is(a, "back") || word_is(a, "b")) {
        if (!hist_n) {
            out_s("no previous page\n");
        } else {
            char prev[URL_MAX];

            hist_n--;
            copy(prev, sizeof(prev), hist[hist_n]);
            navigate(prev, 0);
        }
    } else if (word_is(a, "links") || word_is(a, "l")) {
        list_links();
    } else if (word_is(a, "rows") || word_is(a, "cols")) {
        const char *p = a + 4;

        while (*p == ' ')
            p++;
        if (all_digits(p, &v)) {
            if (a[0] == 'r')
                page_rows = v < 5 ? 5 : (v > ROWS_MAX ? ROWS_MAX : v);
            else
                cols = v < 20 ? 20 : (v > COLS_MAX ? COLS_MAX : v);
            if (a[0] == 'c' && cur_url[0]) {
                int keep = top_row;

                relayout();
                top_row = keep > page_h ? 0 : keep;
            }
            out_s("ok\n");
        } else {
            out_s("rows ");
            out_u((u32)page_rows);
            out_s(", cols ");
            out_u((u32)cols);
            out_c('\n');
        }
    } else if (all_digits(a, &v)) {
        follow(v);
    } else {
        char url[URL_MAX];
        int n = 0;

        if (!starts(a, "http://") && !starts(a, "https://")) {
            const char *pre = "https://";

            while (*pre)
                url[n++] = *pre++;
        }
        while (*a && *a != ' ' && n < URL_MAX - 1)
            url[n++] = *a++;
        url[n] = 0;
        navigate(url, 1);
    }
    return 0;
}
