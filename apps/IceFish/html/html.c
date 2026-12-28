/*
 * html.c - Basic HTML parser and text renderer
 * YellowfinOS
 *
 * Stage 1: HTML parsing
 */

#include "html.h"
#include "cp437.h"

#define HTML_TITLE_MAX 128

static int html_is_space(char c)
{
    return c == ' ' || c == '\t' ||
           c == '\n' || c == '\r';
}

static char html_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c + ('a' - 'A');

    return c;
}

static int html_name_is(
    const char *start,
    const char *end,
    const char *name
)
{
    while (start < end && *name) {
        if (html_lower(*start) != *name)
            return 0;

        start++;
        name++;
    }

    return start == end && *name == 0;
}

static void html_puts(
    html_write_fn write,
    const char *s
)
{
    while (*s)
        write(*s++);
}

static void html_char(html_write_fn write, char c)
{
    if ((unsigned char)c == 0xB8)
        html_puts(write, "(C)");
    else
        write(c);
}

/*
 * Rewrite a page in place into Yellowfin's encoding. Accepts UTF-8, and
 * treats any byte that isn't valid UTF-8 as Latin-1 (Google sends that).
 */
void html_to_cp437(char *s)
{
    const unsigned char *r = (const unsigned char *)s;
    char *w = s;

    while (*r) {
        unsigned cp = *r;
        int need = 0, i;

        if (cp >= 0xC2 && cp <= 0xDF)      need = 1;
        else if (cp >= 0xE0 && cp <= 0xEF) need = 2;
        else if (cp >= 0xF0 && cp <= 0xF4) need = 3;

        for (i = 1; i <= need; i++)
            if ((r[i] & 0xC0) != 0x80)
                break;

        if (need && i > need) {
            cp &= 0x3F >> need;
            for (i = 1; i <= need; i++)
                cp = (cp << 6) | (r[i] & 0x3F);
            r += need + 1;
        } else {
            r++;
        }
        *w++ = yf_cp437(cp);
    }
    *w = 0;
}

static html_link_fn link_fn;
static int trailing_nl;

void html_set_link_handler(html_link_fn fn)
{
    link_fn = fn;
}

/* Make sure the output ends with at least n newlines. */
static void html_break(html_write_fn write, int n)
{
    while (trailing_nl < n) {
        write('\n');
        trailing_nl++;
    }
}

static void html_mark(html_write_fn write, int mark)
{
    if (link_fn)
        write((char)mark);
}

/* Copy the href="..." value out of a tag's attributes. */
static int html_href(const char *a, const char *end, char *out, int cap)
{
    for (; a + 5 < end; a++) {
        char q = 0;
        int n = 0;

        if (!html_is_space(a[-1]) || html_lower(a[0]) != 'h' ||
            html_lower(a[1]) != 'r' || html_lower(a[2]) != 'e' ||
            html_lower(a[3]) != 'f' || a[4] != '=')
            continue;

        a += 5;
        if (*a == '"' || *a == '\'')
            q = *a++;

        while (a < end && n + 1 < cap &&
               (q ? *a != q : !html_is_space(*a))) {
            if (a + 4 < end && a[0] == '&' && a[1] == 'a' &&
                a[2] == 'm' && a[3] == 'p' && a[4] == ';') {
                out[n++] = '&';
                a += 5;
                continue;
            }
            out[n++] = *a++;
        }
        out[n] = 0;
        return n > 0;
    }
    return 0;
}

static int html_entity(
    const char *s,
    int len,
    char *out
)
{
    static const struct { const char *name; unsigned cp; } list[] = {
        { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' },
        { "apos", '\'' }, { "nbsp", ' ' }, { "copy", 0xA9 },
        { "auml", 0xE4 }, { "ouml", 0xF6 }, { "aring", 0xE5 },
        { "Auml", 0xC4 }, { "Ouml", 0xD6 }, { "Aring", 0xC5 },
        { "raquo", 0xBB }, { "laquo", 0xAB }, { "middot", 0xB7 },
        { "ndash", 0x2013 }, { "mdash", 0x2014 }
    };
    unsigned i, cp = 0;
    int k;

    /* &#228; and &#xE4; */
    if (len > 1 && s[0] == '#') {
        int hex = s[1] == 'x' || s[1] == 'X';

        for (k = hex ? 2 : 1; k < len; k++) {
            char d = html_lower(s[k]);

            if (d >= '0' && d <= '9')
                cp = cp * (hex ? 16 : 10) + (unsigned)(d - '0');
            else if (hex && d >= 'a' && d <= 'f')
                cp = cp * 16 + (unsigned)(d - 'a' + 10);
            else
                return 0;
        }
        if (cp < 32)
            return 0;
        *out = yf_cp437(cp);
        return 1;
    }

    /* names are case sensitive: auml and Auml differ */
    for (i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        const char *n = list[i].name;

        for (k = 0; k < len && n[k] == s[k]; k++) { }
        if (k == len && !n[k]) {
            *out = yf_cp437(list[i].cp);
            return 1;
        }
    }
    return 0;
}

int html_render(
    const char *html,
    html_write_fn write,
    html_title_fn title_out
)
{
    const char *p;
    const char *tag_start;
    const char *tag_end;

    char title[HTML_TITLE_MAX];
    int title_len = 0;

    int in_title = 0;
    int in_head = 0;
    int in_script = 0;
    int in_style = 0;
    int closing;
    int self_closing;

    int pending_space = 0;
    int line_has_text = 0;
    int in_link = 0;
    int in_pre = 0;

    if (!html || !write)
        return 0;

    p = html;

    title[0] = 0;
    trailing_nl = 2;

    while (*p) {

        /* HTML tag */
        if (*p == '<') {

            tag_start = ++p;

            /* HTML comment */
            if (*p == '!' &&
                p[1] == '-' && p[2] == '-') {

                p += 3;

                while (*p) {
                    if (p[0] == '-' &&
                        p[1] == '-' &&
                        p[2] == '>') {
                        p += 3;
                        break;
                    }

                    p++;
                }

                continue;
            }

            closing = 0;

            if (*p == '/') {
                closing = 1;
                p++;
            }

            while (*p &&
                   html_is_space(*p))
                p++;

            tag_start = p;

            while (*p &&
                   *p != '>' &&
                   !html_is_space(*p) &&
                   *p != '/') {
                p++;
            }

            tag_end = p;

            {
                const char *attr = p;
                char quote = 0;

                while (*p && (quote || *p != '>')) {
                    if (quote) {
                        if (*p == quote)
                            quote = 0;
                    } else if ((*p == '"' || *p == '\'') && p[-1] == '=') {
                        quote = *p;
                    }
                    p++;
                }

                /* only "<x />" counts, not a slash inside a URL */
                self_closing = p > attr && p[-1] == '/';
            }

            if (*p == '>')
                p++;

            /* Head */
            if (html_name_is(tag_start, tag_end, "head")) {
                in_head = !closing;
                continue;
            }

            /* Page title */
            if (html_name_is(tag_start, tag_end, "title")) {

                if (closing) {
                    in_title = 0;
                } else {
                    in_title = 1;
                }

                continue;
            }

            /* Ignore scripts */
            if (html_name_is(tag_start, tag_end, "script")) {
                in_script = !closing && !self_closing;
                continue;
            }

            /* Ignore stylesheets */
            if (html_name_is(tag_start, tag_end, "style")) {
                in_style = !closing && !self_closing;
                continue;
            }

            if (in_script || in_style || in_head)
                continue;

            /* Links */
            if (html_name_is(tag_start, tag_end, "a")) {
                char href[256];

                if (in_link) {
                    html_mark(write, HTML_A_OFF);
                    in_link = 0;
                }

                if (!closing && link_fn &&
                    html_href(tag_end + 1, p - 1, href, sizeof(href))) {
                    int id = link_fn(href);

                    if (id >= 0 && id < 200) {
                        if (pending_space && line_has_text)
                            write(' ');
                        pending_space = 0;
                        write(HTML_A_ON);
                        write((char)(id + 32));
                        in_link = 1;
                    }
                }
                continue;
            }

            if (html_name_is(tag_start, tag_end, "b") ||
                html_name_is(tag_start, tag_end, "strong")) {
                if (!closing && pending_space && line_has_text) {
                    write(' ');
                    pending_space = 0;
                }
                html_mark(write, closing ? HTML_B_OFF : HTML_B_ON);
                continue;
            }

            /* Headings h1..h6 */
            if (tag_end - tag_start == 2 && html_lower(tag_start[0]) == 'h' &&
                tag_start[1] >= '1' && tag_start[1] <= '6') {
                html_break(write, 2);
                html_mark(write, closing ? HTML_H_OFF : HTML_H_ON);
                line_has_text = 0;
                pending_space = 0;
                continue;
            }

            if (html_name_is(tag_start, tag_end, "p") ||
                html_name_is(tag_start, tag_end, "ul") ||
                html_name_is(tag_start, tag_end, "ol") ||
                html_name_is(tag_start, tag_end, "table")) {
                html_break(write, 2);
                line_has_text = 0;
                pending_space = 0;
                continue;
            }

            if (html_name_is(tag_start, tag_end, "pre")) {
                in_pre = !closing;
                html_break(write, 2);
                line_has_text = 0;
                pending_space = 0;
                continue;
            }

            if (html_name_is(tag_start, tag_end, "div") ||
                html_name_is(tag_start, tag_end, "tr")) {
                html_break(write, 1);
                line_has_text = 0;
                pending_space = 0;
                continue;
            }

            if (html_name_is(tag_start, tag_end, "br")) {
                write('\n');
                trailing_nl++;
                line_has_text = 0;
                pending_space = 0;
                continue;
            }

            if (html_name_is(tag_start, tag_end, "li")) {
                if (!closing) {
                    html_break(write, 1);
                    html_puts(write, "  * ");
                    trailing_nl = 0;
                    line_has_text = 0;
                    pending_space = 0;
                }
                continue;
            }

            if (html_name_is(tag_start, tag_end, "hr")) {
                html_break(write, 1);
                html_puts(write, "--------------------------------");
                trailing_nl = 0;
                html_break(write, 1);
                line_has_text = 0;
                continue;
            }

            /* Ignore other tags */
            continue;
        }

        /* Ignore script/style content */
        if (in_script || in_style) {
            p++;
            continue;
        }

        /* Extract page title */
        if (in_title) {

            if (title_len < HTML_TITLE_MAX - 1) {
                title[title_len++] = *p;
                title[title_len] = 0;
            }

            p++;
            continue;
        }

        /* Ignore head content */
        if (in_head) {
            p++;
            continue;
        }

        /* HTML entities */
        if (*p == '&') {
            const char *entity = ++p;
            char decoded;
            int len = 0;

            while (*p && *p != ';' &&
                   len < 8) {
                p++;
                len++;
            }

            if (*p == ';') {
                p++;

                if (html_entity(entity, len, &decoded)) {
                    if (pending_space && line_has_text)
                        write(' ');
                    pending_space = 0;
                    html_char(write, decoded);
                    trailing_nl = 0;
                    line_has_text = 1;
                    continue;
                }
            }

            write('&');
            trailing_nl = 0;
            line_has_text = 1;
            continue;
        }

        if (in_pre && *p != '\r') {
            char ch = *p++;
            if (ch == '\n') {
                write('\n');
                trailing_nl++;
            } else if ((unsigned char)ch >= 32 || ch == '\t') {
                write(ch == '\t' ? ' ' : ch);
                trailing_nl = 0;
            }
            line_has_text = ch != '\n';
            continue;
        }

        /* drop stray control bytes so pages can't fake style marks */
        if ((unsigned char)*p < 32 && !html_is_space(*p)) {
            p++;
            continue;
        }

        /* Whitespace collapsing */
        if (html_is_space(*p)) {
            pending_space = 1;
            p++;
            continue;
        }

        if (pending_space && line_has_text)
            write(' ');

        pending_space = 0;

        html_char(write, *p++);
        trailing_nl = 0;
        line_has_text = 1;
    }

    /* Report page title */
    if (title_out && title_len > 0)
        title_out(title);

    html_break(write, 1);

    return 1;
}