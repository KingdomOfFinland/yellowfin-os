#include "browser.h"
#include "graphics.h"
#include "glass.h"
#include "../../drivers/web/web.h"
#include "http_fetch.h"
#include "url.h"

#define BROWSER_URL_CAP   URL_MAX

static char address[BROWSER_URL_CAP];
static char page_title[96];
static char status_text[96];

static int page_height;
static int layout_width;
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
    web_feed(data, length);
}


static int browser_text_width(const char *s, int len, int style, int size)
{
    char tmp[256];
    int i;
    (void)style;
    (void)size;
    if (len > 255) len = 255;
    for (i = 0; i < len; i++) tmp[i] = s[i];
    tmp[len] = 0;
    return gfx_text_width(tmp);
}

static int browser_line_height(int style, int size)
{
    (void)style;
    return size >= 3 ? 26 : (size == 2 ? 22 : 19);
}

static const web_metrics_t browser_metrics = {
    browser_text_width, browser_line_height, 16, 16, 0, 3
};

static void browser_load(void)
{
    http_info_t info;
    int r;

    web_begin();
    page_height = 0;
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

    web_set_plain(0);
    page_height = web_layout(760, &browser_metrics);
    layout_width = 760;
    b_copy(page_title, sizeof(page_title), web_title());

    if (web_truncated())
        b_copy(status_text, sizeof(status_text), "page loaded; content limit reached");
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
    address[0] = 0;
    page_title[0] = 0;
    b_copy(status_text, sizeof(status_text), "enter a URL above");
    page_height = 0;
    layout_width = 0;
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

/* IE11-inspired browser chrome. Coordinates are shared with browser_click(). */
static int ui_nav_y, ui_tabs_y, ui_addr_y, ui_book_y;
static int ui_addr_x, ui_addr_w, ui_go_x;
static int ui_back_x, ui_forward_x, ui_reload_x, ui_home_x;
static int ui_bookmark_x, ui_bookmark_w;
static int ui_body_y, ui_body_h;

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
    int body_y, body_h, content_x, content_y, visible_h;
    int i;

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
    ui_body_y = body_y;
    ui_body_h = body_h;
    if (body_h < 40) body_h = 40;

    gfx_rect(x + 1, body_y, w - 2, body_h, 0xFFFFFF);
    gfx_frame(x + 1, body_y, w - 2, body_h, 0xB8C5D1);

    if (page_error) {
        gfx_text(left + 12, body_y + 18, status_text, 0xA02020);
    } else if (!page_loaded) {
        gfx_text(left + 12, body_y + 18,
                 "enter a web address and press go", 0x526B83);
    } else {
        content_x = left + 12;
        content_y = body_y + 38;
        visible_h = body_h - 44;
        if (layout_width != w - 44) {
            layout_width = w - 44;
            page_height = web_layout(layout_width, &browser_metrics);
            if (page_scroll > page_height) page_scroll = page_height;
            b_copy(page_title, sizeof(page_title), web_title());
        }
        gfx_text(content_x, body_y + 8,
                 page_title[0] ? page_title : address, 0x183D60);
        gfx_blend_rect(content_x, body_y + 29, w - 52, 1, 0x8AAAC8, 150);

        for (i = 0; i < web_item_count(); i++) {
            const web_item_t *it = web_item(i);
            int iy = content_y + it->y - page_scroll;
            int ix = content_x + it->x;
            const char *txt = web_item_text(it);
            uint32_t color = it->color == WC_LINK ? 0x1769AA :
                             it->color == WC_DIM ? 0x788896 : 0x172B3E;
            char run[256];
            int n = it->len, k;

            if (iy + it->h < content_y || iy >= content_y + visible_h)
                continue;
            if (it->kind == WI_RULE) {
                gfx_blend_rect(content_x, iy + 8, w - 52, 1, 0x9AAEBF, 180);
                continue;
            }
            if (n > 255) n = 255;
            for (k = 0; k < n; k++) run[k] = txt[k];
            run[n] = 0;
            if (it->style & WS_HEADING) color = 0x183D60;
            if (it->style & WS_MONO) gfx_text_mono(ix, iy, run, color);
            else {
                gfx_text(ix, iy, run, color);
                if (it->style & WS_BOLD) gfx_text(ix + 1, iy, run, color);
            }
            if (it->style & WS_UNDERLINE)
                gfx_rect(ix, iy + it->h - 2, it->w, 1, color);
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

    if (my >= ui_body_y + 30 && my < ui_body_y + ui_body_h - 2 &&
        mx >= x + 1 && mx < x + w - 1 && page_loaded) {
        int link = web_hit_link(mx - (left + 12),
                                my - (ui_body_y + 38) + page_scroll);
        if (link >= 0) {
            const char *href = web_link_href(link);
            char base[URL_MAX], target[URL_MAX];
            b_copy(base, sizeof(base), address);
            if (web_base()[0] &&
                url_resolve(address, web_base(), target, sizeof(target)) == 0)
                b_copy(base, sizeof(base), target);
            if (href[0] == '#') {
                int ay = web_anchor_y(href + 1);
                if (ay >= 0) page_scroll = ay;
            } else if (url_resolve(base, href, target, sizeof(target)) == 0) {
                b_copy(address, sizeof(address), target);
                browser_load();
            }
            return 1;
        }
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
        if (page_scroll > 0) page_scroll -= 19;
        if (page_scroll < 0) page_scroll = 0;
        return 1;
    }
    if (k == 0x81) {
        if (page_scroll < page_height) page_scroll += 19;
        return 1;
    }
    if (k == '/') {
        address_focus = 1;
        return 1;
    }
    return 0;
}