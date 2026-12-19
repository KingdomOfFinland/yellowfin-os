#include "browser.h"
#include "graphics.h"
#include "glass.h"
#include "html/html.h"
#include "http_fetch.h"
#include "url.h"

#define BROWSER_HTML_CAP  49152
#define BROWSER_TEXT_CAP  24576
#define BROWSER_URL_CAP   URL_MAX
#define BROWSER_LINE_CAP  192

static char page_html[BROWSER_HTML_CAP];
static char page_text[BROWSER_TEXT_CAP];
static char address[BROWSER_URL_CAP];
static char page_title[96];
static char status_text[96];

static unsigned html_used;
static unsigned text_used;
static int html_overflow;
static int text_overflow;
static int address_focus;
static int page_scroll;
static int page_loaded;
static int page_error;

static unsigned b_len(const char *s)
{
    unsigned n = 0;
    while (s && s[n]) n++;
    return n;
}

static void b_copy(char *d, unsigned cap, const char *s)
{
    unsigned i = 0;
    if (!cap) return;
    if (!s) s = "";
    while (s[i] && i + 1 < cap) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

static void browser_sink(const u8 *data, u16 length)
{
    unsigned i;
    for (i = 0; i < length; i++) {
        if (html_used + 1 >= BROWSER_HTML_CAP) {
            html_overflow = 1;
            break;
        }
        page_html[html_used++] = (char)data[i];
    }
    page_html[html_used] = 0;
}

static void text_sink(char c)
{
    if (text_used + 1 >= BROWSER_TEXT_CAP) {
        text_overflow = 1;
        return;
    }
    page_text[text_used++] = c;
    page_text[text_used] = 0;
}

static void title_sink(const char *title)
{
    b_copy(page_title, sizeof(page_title), title);
}

static void browser_load(void)
{
    http_info_t info;
    int r;

    html_used = 0;
    text_used = 0;
    html_overflow = 0;
    text_overflow = 0;
    page_html[0] = 0;
    page_text[0] = 0;
    page_title[0] = 0;
    page_scroll = 0;
    page_error = 0;
    page_loaded = 0;
    b_copy(status_text, sizeof(status_text), "connecting...");

    r = http_fetch(address, browser_sink, &info);
    if (r != HTTP_OK) {
        b_copy(status_text, sizeof(status_text), "could not load page (network / HTTP error)");
        page_error = 1;
        return;
    }

    if (html_overflow) {
        b_copy(status_text, sizeof(status_text), "page too large for browser buffer");
        page_error = 1;
        return;
    }

    page_html[html_used] = 0;
    html_render(page_html, text_sink, title_sink);

    if (text_overflow)
        b_copy(status_text, sizeof(status_text), "page loaded; displayed text was truncated");
    else {
        char *p = status_text;
        const char *prefix = "HTTP ";
        unsigned n = 0;
        while (*prefix && n + 1 < sizeof(status_text))
            status_text[n++] = *prefix++;
        if (info.status >= 100 && info.status <= 599) {
            int v = info.status;
            status_text[n++] = (char)('0' + (v / 100) % 10);
            status_text[n++] = (char)('0' + (v / 10) % 10);
            status_text[n++] = (char)('0' + v % 10);
            status_text[n] = 0;
        } else status_text[n] = 0;
        (void)p;
    }

    if (!page_title[0])
        b_copy(page_title, sizeof(page_title), address);
    if (info.final_url[0])
        b_copy(address, sizeof(address), info.final_url);

    page_loaded = 1;
}

void browser_reset(void)
{
    page_html[0] = 0;
    page_text[0] = 0;
    address[0] = 0;
    page_title[0] = 0;
    b_copy(status_text, sizeof(status_text), "enter a URL above");
    html_used = text_used = 0;
    html_overflow = text_overflow = 0;
    address_focus = 0;
    page_scroll = 0;
    page_loaded = 0;
    page_error = 0;
}

void browser_open(void)
{
    if (!address[0])
        b_copy(address, sizeof(address), "https://example.com/");
    address_focus = 0;
    browser_load();
}

static int make_line(const char *src, char *out, int cap, int max_width,
                     int *consumed)
{
    int n = 0, width = 0, used = 0;
    while (src[used] && src[used] != '\n') {
        char trial[BROWSER_LINE_CAP];
        int tw;
        if (n + 1 >= cap) break;
        for (int i = 0; i < n; i++) trial[i] = out[i];
        trial[n] = src[used];
        trial[n + 1] = 0;
        tw = gfx_text_width(trial);
        if (n > 0 && tw > max_width) break;
        out[n++] = src[used++];
        width = tw;
    }
    (void)width;
    if (src[used] == '\n') used++;
    if (n == 0 && src[used] && src[used] != '\n')
        out[n++] = src[used++];
    out[n] = 0;
    *consumed = used;
    return n;
}

void browser_draw(int x, int y, int w, int h)
{
    int bar_y = y + GLASS_TITLE_H + 8;
    int bar_h = 28;
    int left = x + 14;
    int go_w = 54;
    int field_w = w - 14 * 2 - go_w - 8;
    int body_y = bar_y + bar_h + 10;
    int body_h = h - (body_y - y) - 30;
    int max_text_w = w - 44;
    int row_h = 19;
    int row = 0;
    const char *p = page_text;
    char line[BROWSER_LINE_CAP];

    if (field_w < 80) field_w = 80;
    gfx_blend_rect(left, bar_y, field_w, bar_h, 0xFFFFFF, 245);
    gfx_frame(left, bar_y, field_w, bar_h,
              address_focus ? 0x2878C8 : 0x829BB5);
    gfx_text(left + 8, bar_y + 7, address, 0x14283E);
    if (address_focus) {
        int cx = left + 8 + gfx_text_width(address);
        gfx_rect(cx, bar_y + 5, 1, 17, 0x1B5FA5);
    }

    gfx_vgradient(left + field_w + 8, bar_y, go_w, bar_h,
                  0xF8FCFF, 0xC8D9EA);
    gfx_frame(left + field_w + 8, bar_y, go_w, bar_h, 0x829BB5);
    gfx_text(left + field_w + 8 + 14, bar_y + 7, "go", 0x14283E);

    gfx_rect(x + 1, body_y, w - 2, body_h, 0xFFFFFF);
    gfx_frame(x + 1, body_y, w - 2, body_h, 0xB0C4D8);

    if (page_error) {
        gfx_text(left + 12, body_y + 18, status_text, 0xA02020);
    } else if (!page_loaded) {
        gfx_text(left + 12, body_y + 18, "enter a web address and press go", 0x526B83);
    } else {
        gfx_text(left + 12, body_y + 8,
                 page_title[0] ? page_title : address, 0x183D60);
        gfx_blend_rect(left + 12, body_y + 29, w - 52, 1, 0x8AAAC8, 150);

        p = page_text;
        while (*p && row < page_scroll + (body_h - 44) / row_h) {
            int used = 0;
            make_line(p, line, BROWSER_LINE_CAP, max_text_w, &used);
            if (!used) break;
            if (row >= page_scroll)
                gfx_text(left + 12, body_y + 38 + (row - page_scroll) * row_h,
                         line, 0x172B3E);
            p += used;
            row++;
        }
    }

    gfx_blend_rect(x + 12, y + h - 24, w - 24, 1, 0x8AAAC8, 120);
    gfx_text(x + 16, y + h - 18, status_text, 0x526B83);
}

int browser_click(int mx, int my, int x, int y, int w, int h)
{
    int bar_y = y + GLASS_TITLE_H + 8;
    int left = x + 14;
    int field_w = w - 14 * 2 - 54 - 8;

    if (my >= bar_y && my < bar_y + 28) {
        if (mx >= left && mx < left + field_w) {
            address_focus = 1;
            return 1;
        }
        if (mx >= left + field_w + 8 && mx < left + field_w + 62) {
            address_focus = 0;
            browser_load();
            return 1;
        }
    }

    if (mx >= x + 1 && mx < x + w - 1 &&
        my >= y + h - 30 && my < y + h - 2)
        return 1;

    return 0;
}

int browser_key(int k)
{
    unsigned n;

    if (address_focus) {
        if (k == '\n' || k == '\r') {
            address_focus = 0;
            browser_load();
            return 1;
        }
        if (k == 27) {
            address_focus = 0;
            return 1;
        }
        n = b_len(address);
        if (k == 8 || k == 127) {
            if (n) address[n - 1] = 0;
            return 1;
        }
        if (k >= 32 && k <= 126 && n + 1 < sizeof(address)) {
            address[n] = (char)k;
            address[n + 1] = 0;
            return 1;
        }
        return 1;
    }

    if (k == 0x80) {
        if (page_scroll > 0) page_scroll--;
        return 1;
    }
    if (k == 0x81) {
        if (page_scroll < 10000) page_scroll++;
        return 1;
    }
    if (k == '/') {
        address_focus = 1;
        return 1;
    }
    return 0;
}
