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

/* IE11-inspired browser chrome. Coordinates are shared with browser_click(). */
static int ui_nav_y, ui_tabs_y, ui_addr_y, ui_book_y;
static int ui_addr_x, ui_addr_w, ui_go_x;
static int ui_back_x, ui_forward_x, ui_reload_x, ui_home_x;
static int ui_bookmark_x, ui_bookmark_w;

static void browser_button(int x, int y, int w, const char *label, int enabled)
{
    uint32_t fg = enabled ? 0x26394B : 0xA0AAB4;
    gfx_vgradient(x, y, w, 26, 0xFFFFFF, 0xE7EDF3);
    gfx_frame(x, y, w, 26, 0xB8C5D1);
    gfx_text(x + (w - gfx_text_width(label)) / 2, y + 6, label, fg);
}

void browser_draw(int x, int y, int w, int h)
{
    int left = x + 10;
    int right = x + w - 10;
    int body_y, body_h, max_text_w;
    int row_h = 19, row = 0;
    const char *p;
    char line[BROWSER_LINE_CAP];

    /* navigation toolbar */
    ui_nav_y = y + GLASS_TITLE_H + 5;
    ui_back_x = left;
    ui_forward_x = left + 31;
    ui_reload_x = left + 62;
    ui_home_x = left + 93;
    browser_button(ui_back_x, ui_nav_y, 28, "<", 0);
    browser_button(ui_forward_x, ui_nav_y, 28, ">", 0);
    browser_button(ui_reload_x, ui_nav_y, 28, "R", page_loaded);
    browser_button(ui_home_x, ui_nav_y, 28, "H", 1);

    /* tab strip */
    ui_tabs_y = ui_nav_y + 31;
    gfx_rect(x + 1, ui_tabs_y, w - 2, 29, 0xE7ECF1);
    gfx_vgradient(left, ui_tabs_y + 2, 190, 25, 0xFFFFFF, 0xF7F9FB);
    gfx_frame(left, ui_tabs_y + 2, 190, 25, 0xB8C5D1);
    gfx_text(left + 10, ui_tabs_y + 8,
             page_title[0] ? page_title : "New tab", 0x26394B);
    gfx_text(left + 171, ui_tabs_y + 8, "x", 0x647789);
    gfx_text(left + 201, ui_tabs_y + 8, "+", 0x426B91);

    /* address / search field */
    ui_addr_y = ui_tabs_y + 31;
    ui_addr_x = left;
    ui_go_x = right - 42;
    ui_addr_w = ui_go_x - ui_addr_x - 5;
    gfx_rect(x + 1, ui_addr_y - 2, w - 2, 34, 0xF4F6F8);
    gfx_blend_rect(ui_addr_x, ui_addr_y, ui_addr_w, 26, 0xFFFFFF, 255);
    gfx_frame(ui_addr_x, ui_addr_y, ui_addr_w, 26,
              address_focus ? 0x2B83C6 : 0xAAB8C5);
    gfx_text(ui_addr_x + 8, ui_addr_y + 6,
             address[0] ? address : "Search or enter address", 0x26394B);
    if (address_focus) {
        int cx = ui_addr_x + 8 + gfx_text_width(address);
        gfx_rect(cx, ui_addr_y + 5, 1, 16, 0x1769AA);
    }
    browser_button(ui_go_x, ui_addr_y, 42, "Go", 1);

    /* favorites bar */
    ui_book_y = ui_addr_y + 31;
    gfx_rect(x + 1, ui_book_y, w - 2, 25, 0xF8FAFC);
    gfx_blend_rect(x + 1, ui_book_y + 24, w - 2, 1, 0xAAB8C5, 150);
    gfx_text(left + 5, ui_book_y + 6, "Favorites", 0x426B91);
    ui_bookmark_x = left + 75;
    ui_bookmark_w = 110;
    gfx_text(ui_bookmark_x, ui_book_y + 6, "Example website", 0x26394B);

    body_y = ui_book_y + 29;
    body_h = y + h - 29 - body_y;
    if (body_h < 40) body_h = 40;
    max_text_w = w - 44;

    gfx_rect(x + 1, body_y, w - 2, body_h, 0xFFFFFF);
    gfx_frame(x + 1, body_y, w - 2, body_h, 0xB8C5D1);

    if (page_error) {
        gfx_text(left + 12, body_y + 18, status_text, 0xA02020);
    } else if (!page_loaded) {
        gfx_text(left + 12, body_y + 18,
                 "enter a web address and press go", 0x526B83);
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

    gfx_blend_rect(x + 1, y + h - 27, w - 2, 1, 0xAAB8C5, 150);
    gfx_text(left + 3, y + h - 19, status_text, 0x526B83);
}

int browser_click(int mx, int my, int x, int y, int w, int h)
{
    int left = x + 10;
    int right = x + w - 10;

    (void)right;
    if (my >= ui_nav_y && my < ui_nav_y + 26) {
        if (mx >= ui_reload_x && mx < ui_reload_x + 28) {
            if (address[0]) browser_load();
            return 1;
        }
        if (mx >= ui_home_x && mx < ui_home_x + 28) {
            b_copy(address, sizeof(address), "https://example.com/");
            address_focus = 0;
            browser_load();
            return 1;
        }
        if ((mx >= ui_back_x && mx < ui_back_x + 28) ||
            (mx >= ui_forward_x && mx < ui_forward_x + 28))
            return 1;
    }

    if (my >= ui_addr_y && my < ui_addr_y + 26) {
        if (mx >= ui_addr_x && mx < ui_addr_x + ui_addr_w) {
            address_focus = 1;
            return 1;
        }
        if (mx >= ui_go_x && mx < ui_go_x + 42) {
            address_focus = 0;
            browser_load();
            return 1;
        }
    }

    if (my >= ui_book_y && my < ui_book_y + 25 &&
        mx >= ui_bookmark_x && mx < ui_bookmark_x + ui_bookmark_w) {
        b_copy(address, sizeof(address), "https://example.com/");
        address_focus = 0;
        browser_load();
        return 1;
    }

    if (my >= ui_tabs_y && my < ui_tabs_y + 29)
        return 1;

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