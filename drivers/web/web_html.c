/*
 * web_html.c - HTML parser and layout engine
 * YellowfinOS
 *
 * One pass over the HTML, no DOM: tags change the current style and the
 * layout state (margins, lists, tables, centering), text is split into words
 * and placed on lines with the backend's text measuring. The result is a flat
 * display list (see web.h).
 *
 * What it understands: headings, paragraphs, lists (nested, numbered), links,
 * bold/italic/code, preformatted text, block quotes, definition lists, simple
 * tables (cells side by side), centering, horizontal rules, image alt text,
 * form controls as [text], display:none and hidden. No CSS yet, no images.
 */

#include "web.h"

#define HTML_MAX    524288
#define MAX_ITEMS   12288
#define POOL_MAX    196608
#define MAX_LINKS   1024
#define HREF_MAX    65536
#define MAX_ANCH    160
#define ANCH_MAX    4096
#define WORD_MAX    240

/* All the big arrays live in one block. In the kernel it sits at a fixed
   address (like the TLS heap) so it cannot collide with .bss users. */
struct web_mem {
    char         html[HTML_MAX];
    web_item_t   items[MAX_ITEMS];
    char         pool[POOL_MAX];
    unsigned int link_off[MAX_LINKS];
    char         hrefs[HREF_MAX];
    unsigned int anch_off[MAX_ANCH];
    int          anch_y[MAX_ANCH];
    char         anch_names[ANCH_MAX];
};

#ifdef WEB_HOST_TEST
static struct web_mem mem;
#define WM (&mem)
#else
#define WEB_REGION 0x01400000u              /* 2 MiB: 0x01400000 - 0x015FFFFF */
#define WM ((struct web_mem *)WEB_REGION)
#endif

/* ---- page data ------------------------------------------------------------ */

static unsigned html_len;
static int      plain, trunc, html_cut;
static int      item_n, link_n, anch_n;
static unsigned pool_n, href_n, anch_name_n;
static char     title[96];
static char     base_href[256];
static const web_metrics_t *M;

/* ---- layout state ---------------------------------------------------------- */

static int y, cur_x, left, right;
static int line_first, line_h_cur, line_has;
static int pend_gap, pend_space;
static int bold, ital, mono, uline, heading, cur_size;
static int cur_link, link_had_text;
static int in_pre, pre_first;
static int center, cdepth;
static unsigned char cstack[24];
static int list_depth;
static unsigned char list_ordered[12];
static int list_count[12];
static int dd_open, cell_n;
static int marker_item = -1;            /* list marker with no text after it yet */
static char skip_name[16];
static int  skip_depth;

/* ---- small helpers ----------------------------------------------------------- */

static int is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static char lc(char c)      { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int slen(const char *s)
{
    int n = 0;

    while (s[n])
        n++;
    return n;
}

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int tw(const char *s, int n, int style, int size)
{
    return M->text_w(s, n, style, size);
}

static int cur_style(void)
{
    return (bold ? WS_BOLD : 0) | (ital ? WS_ITALIC : 0) | (mono ? WS_MONO : 0) |
           ((uline || cur_link >= 0) ? WS_UNDERLINE : 0) |
           (heading ? WS_HEADING : 0);
}

/* ---- characters: entities and UTF-8 -------------------------------------------- */

static const struct { const char *name; unsigned short cp; } ents[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
    {"nbsp", 0xA0}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122},
    {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026},
    {"laquo", 0xAB}, {"raquo", 0xBB}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bull", 0x2022}, {"middot", 0xB7},
    {"times", 0xD7}, {"divide", 0xF7}, {"deg", 0xB0}, {"plusmn", 0xB1},
    {"euro", 0x20AC}, {"pound", 0xA3}, {"yen", 0xA5}, {"cent", 0xA2},
    {"sect", 0xA7}, {"para", 0xB6}, {"larr", 0x2190}, {"rarr", 0x2192},
    {"shy", 0xAD}, {"zwnj", 0x200C}, {"zwj", 0x200D},
    {"Auml", 0xC4}, {"Ouml", 0xD6}, {"Aring", 0xC5}, {"auml", 0xE4},
    {"ouml", 0xF6}, {"aring", 0xE5}, {"Uuml", 0xDC}, {"uuml", 0xFC},
    {"szlig", 0xDF}, {"eacute", 0xE9}, {"egrave", 0xE8}, {"ecirc", 0xEA},
    {"euml", 0xEB}, {"Eacute", 0xC9}, {"aacute", 0xE1}, {"agrave", 0xE0},
    {"acirc", 0xE2}, {"atilde", 0xE3}, {"iacute", 0xED}, {"igrave", 0xEC},
    {"icirc", 0xEE}, {"iuml", 0xEF}, {"oacute", 0xF3}, {"ograve", 0xF2},
    {"ocirc", 0xF4}, {"otilde", 0xF5}, {"uacute", 0xFA}, {"ugrave", 0xF9},
    {"ucirc", 0xFB}, {"ccedil", 0xE7}, {"Ccedil", 0xC7}, {"ntilde", 0xF1},
    {"Ntilde", 0xD1}, {"aelig", 0xE6}, {"AElig", 0xC6}, {"oslash", 0xF8},
    {"Oslash", 0xD8}, {"iexcl", 0xA1}, {"iquest", 0xBF},
};

/* Writes the bytes for code point cp to out (max 4). Latin-1 stays Latin-1,
   common punctuation becomes ASCII, the rest becomes '?'. Returns the count. */
static int cp_out(unsigned cp, char *out)
{
    switch (cp) {
    case 0xA0:   out[0] = ' ';  return 1;       /* no-break space */
    case 0xAD: case 0x200B: case 0x200C: case 0x200D: case 0xFEFF:
        return 0;                               /* invisible */
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014:
    case 0x2212: out[0] = '-';  return 1;
    case 0x2018: case 0x2019: case 0x201A: out[0] = '\''; return 1;
    case 0x201C: case 0x201D: case 0x201E: out[0] = '"';  return 1;
    case 0x2022: case 0x25CF: case 0x25AA: out[0] = '*'; return 1;
    case 0x2026: out[0] = out[1] = out[2] = '.'; return 3;
    case 0x2122: out[0] = '('; out[1] = 't'; out[2] = 'm'; out[3] = ')'; return 4;
    case 0x20AC: out[0] = 'E'; out[1] = 'U'; out[2] = 'R'; return 3;
    case 0x2190: out[0] = '<'; out[1] = '-'; return 2;
    case 0x2192: out[0] = '-'; out[1] = '>'; return 2;
    }
    if (cp < 0x20) {
        out[0] = ' ';
        return 1;
    }
    if (cp < 0x7F || (cp >= 0xA1 && cp <= 0xFF)) {
        out[0] = (char)cp;
        return 1;
    }
    out[0] = '?';
    return 1;
}

/* s[*i] == '&'. On a valid entity: writes its bytes to out, advances *i past
   the ';' and returns the byte count. Otherwise returns -1 and leaves *i. */
static int entity(const char *s, unsigned n, unsigned *i, char *out)
{
    unsigned p = *i + 1, cp = 0, k;
    int digits = 0;

    if (p < n && s[p] == '#') {
        p++;
        if (p < n && (s[p] == 'x' || s[p] == 'X')) {
            p++;
            while (p < n && digits < 7) {
                char c = lc(s[p]);

                if (is_digit(c))
                    cp = cp * 16 + (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f')
                    cp = cp * 16 + (unsigned)(c - 'a' + 10);
                else
                    break;
                p++;
                digits++;
            }
        } else {
            while (p < n && is_digit(s[p]) && digits < 8) {
                cp = cp * 10 + (unsigned)(s[p] - '0');
                p++;
                digits++;
            }
        }
        if (!digits)
            return -1;
        if (p < n && s[p] == ';')
            p++;
        *i = p;
        return cp_out(cp, out);
    }

    {
        char name[12];
        unsigned nl = 0;

        while (p < n && is_alpha(s[p]) && nl < sizeof(name) - 1)
            name[nl++] = s[p++];
        name[nl] = 0;
        if (!nl || p >= n || s[p] != ';')
            return -1;
        for (k = 0; k < sizeof(ents) / sizeof(ents[0]); k++) {
            if (streq(name, ents[k].name)) {
                *i = p + 1;
                return cp_out(ents[k].cp, out);
            }
        }
    }
    return -1;
}

/* Decodes the UTF-8 sequence at s[*i] and advances *i. Bad bytes pass through. */
static unsigned next_cp(const char *s, unsigned n, unsigned *i)
{
    unsigned char c = (unsigned char)s[*i];
    unsigned cp;
    int extra, k;

    if (c < 0x80) {
        (*i)++;
        return c;
    }
    if (c >= 0xF0 && c < 0xF8) { cp = c & 0x07; extra = 3; }
    else if (c >= 0xE0)        { cp = c & 0x0F; extra = 2; }
    else if (c >= 0xC0)        { cp = c & 0x1F; extra = 1; }
    else {
        (*i)++;
        return c;
    }
    if (*i + (unsigned)extra >= n) {
        (*i)++;
        return '?';
    }
    for (k = 1; k <= extra; k++) {
        unsigned char d = (unsigned char)s[*i + (unsigned)k];

        if ((d & 0xC0) != 0x80) {
            (*i)++;
            return '?';
        }
        cp = (cp << 6) | (d & 0x3F);
    }
    *i += (unsigned)extra + 1;
    return cp;
}

/* Copies attribute/title text with entities and UTF-8 resolved. */
static void decode_to(char *dst, int cap, const char *s, unsigned n, int collapse)
{
    unsigned i = 0;
    int o = 0, sp = 0;
    char tmp[8];

    while (i < n && o < cap - 1) {
        int k, m;

        if (s[i] == '&' && (k = entity(s, n, &i, tmp)) >= 0) {
            m = k;
        } else {
            unsigned cp = next_cp(s, n, &i);

            m = cp_out(cp, tmp);
        }
        for (k = 0; k < m; k++) {
            char c = tmp[k];

            if (collapse && is_space(c)) {
                sp = 1;
                continue;
            }
            if (sp && o > 0 && o < cap - 1)
                dst[o++] = ' ';
            sp = 0;
            if (o < cap - 1)
                dst[o++] = c;
        }
    }
    dst[o] = 0;
}

/* ---- display list ---------------------------------------------------------------- */

static int pool_put(const char *s, int n, unsigned *off)
{
    int k;

    if (pool_n + (unsigned)n + 1 > POOL_MAX)
        return 0;
    *off = pool_n;
    for (k = 0; k < n; k++)
        WM->pool[pool_n + (unsigned)k] = s[k];
    WM->pool[pool_n + (unsigned)n] = 0;
    pool_n += (unsigned)n + 1;
    return 1;
}

static web_item_t *add_item(int kind, int style, int size, int color, int x,
                            int w, int h, const char *text, int len, int link)
{
    web_item_t *it;
    unsigned off = 0;

    if (item_n >= MAX_ITEMS || (len > 0 && !pool_put(text, len, &off))) {
        trunc = 1;
        return 0;
    }
    if (len <= 0 && !pool_put("", 0, &off)) {
        trunc = 1;
        return 0;
    }
    if (!line_has) {
        if (item_n)                             /* no gap above the first item */
            y += pend_gap;
        pend_gap = 0;
    }
    it = &WM->items[item_n++];
    it->kind = (u8)kind;
    it->style = (u8)style;
    it->size = (u8)size;
    it->color = (u8)color;
    it->x = (short)x;
    it->w = (unsigned short)(w < 0 ? 0 : w);
    it->h = (unsigned short)h;
    it->y = 0;                                  /* set when the line is flushed */
    it->text = off;
    it->len = (unsigned short)len;
    it->link = (short)link;
    if (h > line_h_cur)
        line_h_cur = h;
    line_has = 1;
    return it;
}

static void line_flush(void)
{
    int i, shift = 0;

    if (!line_has)
        return;
    if (center) {
        int used = cur_x - left;

        shift = (right - left - used) / 2;
        if (shift < 0)
            shift = 0;
    }
    for (i = line_first; i < item_n; i++) {
        web_item_t *it = &WM->items[i];

        it->y = y + (line_h_cur - it->h);
        if (shift && it->kind != WI_BULLET)
            it->x = (short)(it->x + shift);
    }
    y += line_h_cur;
    line_first = item_n;
    line_has = 0;
    line_h_cur = 0;
    cur_x = left;
}

static void new_block(int gap)
{
    /* A list marker alone on its line stays there: the block that follows
       (<li><div>text</div>) puts its text beside the marker. */
    if (line_has && marker_item >= 0 && marker_item == item_n - 1) {
        if (gap > pend_gap)
            pend_gap = gap;
        pend_space = 0;
        return;
    }
    line_flush();
    if (gap > pend_gap)
        pend_gap = gap;
    cur_x = left;
    pend_space = 0;
}

static void set_left(int v)
{
    line_flush();
    left = v;
    cur_x = left;
}

static void line_break(void)
{
    if (line_has)
        line_flush();
    else
        y += M->line_h(cur_style(), cur_size);
    pend_space = 0;
}

/* Places s[0..n) at the end of the current line (it fits, or the line is
   empty). Joins the previous run when the style matches. */
static void place(const char *s, int n, int style, int size, int color)
{
    int sp = 0, w = tw(s, n, style, size);
    web_item_t *last = item_n ? &WM->items[item_n - 1] : 0;

    if (pend_space && line_has)
        sp = pend_space * tw(" ", 1, style, size);

    if (line_has && last && last->kind == WI_TEXT && last->style == style &&
        last->size == size && last->color == color && last->link == cur_link &&
        last->x + (int)last->w == cur_x &&
        last->text + last->len + 1 == pool_n &&
        pool_n + (unsigned)n + (unsigned)pend_space + 1 <= POOL_MAX) {
        char *p = WM->pool + pool_n - 1;
        int k;

        for (k = 0; k < pend_space; k++)
            *p++ = ' ';
        for (k = 0; k < n; k++)
            *p++ = s[k];
        *p = 0;
        pool_n = (unsigned)(p - WM->pool) + 1;
        last->len = (unsigned short)(last->len + (pend_space ? pend_space : 0) + n);
        last->w = (unsigned short)(last->w + sp + w);
        cur_x += sp + w;
    } else {
        if (!add_item(WI_TEXT, style, size, color, cur_x + sp, w,
                      M->line_h(style, size), s, n, cur_link))
            return;
        cur_x += sp + w;
    }
    pend_space = 0;
    if (cur_link >= 0)
        link_had_text = 1;
}

static void emit_word(const char *s, int n, int color)
{
    int style = cur_style(), size = cur_size;

    if (n <= 0 || trunc)
        return;

    for (;;) {
        int w = tw(s, n, style, size);
        int sp = (pend_space && line_has) ? pend_space * tw(" ", 1, style, size) : 0;
        int k;

        if (cur_x + sp + w <= right)
            break;
        if (line_has) {                         /* wrap */
            line_flush();
            pend_space = 0;
            continue;
        }
        /* empty line and still too wide: cut it where it fits */
        k = n;
        while (k > 1 && tw(s, k, style, size) > right - cur_x)
            k--;
        place(s, k, style, size, color);
        s += k;
        n -= k;
        line_flush();
        if (n <= 0)
            return;
    }
    place(s, n, style, size, color);
}

static void emit_text(const char *s, int n, int color)
{
    emit_word(s, n, color);
}

/* ---- text ---------------------------------------------------------------------------- */

static void words(const char *s, unsigned n)
{
    char buf[WORD_MAX];
    int bl = 0;
    unsigned i = 0;

    while (i < n && !trunc) {
        char tmp[8];
        int k, m;

        if (is_space(s[i])) {
            if (bl) {
                emit_word(buf, bl, cur_link >= 0 ? WC_LINK : WC_TEXT);
                bl = 0;
            }
            pend_space = pend_space ? pend_space : 1;
            i++;
            continue;
        }
        if (s[i] == '&' && (k = entity(s, n, &i, tmp)) >= 0) {
            m = k;
        } else {
            unsigned cp = next_cp(s, n, &i);

            m = cp_out(cp, tmp);
        }
        for (k = 0; k < m; k++) {
            if (is_space(tmp[k])) {             /* &nbsp; stays inside the word */
                tmp[k] = ' ';
            }
            if (bl < WORD_MAX - 1)
                buf[bl++] = tmp[k];
        }
        if (bl >= WORD_MAX - 8) {
            emit_word(buf, bl, cur_link >= 0 ? WC_LINK : WC_TEXT);
            bl = 0;
        }
    }
    if (bl)
        emit_word(buf, bl, cur_link >= 0 ? WC_LINK : WC_TEXT);
}

static char pre_buf[512];
static int  pre_len;

static void pre_emit(const char *s, int n)
{
    int style = cur_style() | WS_MONO;

    line_flush();
    if (n <= 0) {
        y += M->line_h(style, cur_size);
        return;
    }
    add_item(WI_TEXT, style, cur_size, cur_link >= 0 ? WC_LINK : WC_TEXT, left,
             tw(s, n, style, cur_size), M->line_h(style, cur_size), s, n, cur_link);
    cur_x = left + tw(s, n, style, cur_size);
    line_flush();
}

static void pre_text(const char *s, unsigned n, int decode)
{
    char *buf = pre_buf;
    int bl = pre_len;
    unsigned i = 0;

    /* the half-written line persists across calls: a tag can split it */
    while (i < n && !trunc) {
        char tmp[8];
        int k, m;

        if (s[i] == '\n' || s[i] == '\r') {
            if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n')
                i++;
            i++;
            if (pre_first) {                    /* newline right after <pre> */
                pre_first = 0;
                continue;
            }
            pre_emit(buf, bl);
            bl = 0;
            continue;
        }
        pre_first = 0;
        if (s[i] == '\t') {
            int pad = 4 - (bl % 4);

            while (pad-- && bl < (int)sizeof(pre_buf) - 1)
                buf[bl++] = ' ';
            i++;
            continue;
        }
        if (decode && s[i] == '&' && (k = entity(s, n, &i, tmp)) >= 0) {
            m = k;
        } else {
            unsigned cp = next_cp(s, n, &i);

            m = cp_out(cp, tmp);
        }
        for (k = 0; k < m; k++)
            if (bl < (int)sizeof(pre_buf) - 1)
                buf[bl++] = tmp[k];
        if (bl >= (int)sizeof(pre_buf) - 8) {
            pre_emit(buf, bl);
            bl = 0;
        }
    }
    if (!in_pre && bl) {                        /* pre ended: write what is left */
        pre_emit(buf, bl);
        bl = 0;
    }
    pre_len = bl;
}

static void text(const char *s, unsigned n)
{
    if (in_pre)
        pre_text(s, n, 1);
    else
        words(s, n);
}

/* ---- links, anchors ---------------------------------------------------------------- */

static int add_link(const char *href)
{
    int n = slen(href);

    if (link_n >= MAX_LINKS || href_n + (unsigned)n + 1 > HREF_MAX)
        return -1;
    WM->link_off[link_n] = href_n;
    {
        int k;

        for (k = 0; k <= n; k++)
            WM->hrefs[href_n + (unsigned)k] = href[k];
    }
    href_n += (unsigned)n + 1;
    return link_n++;
}

static void close_link(void)
{
    if (cur_link >= 0) {
        int idx = cur_link;

        cur_link = -1;
        if (M->link_numbers && link_had_text) {
            char b[12];
            int n = 0, k, sp = pend_space;
            int v = idx + 1;
            char t[8];
            int tn = 0;

            b[n++] = '[';
            do {
                t[tn++] = (char)('0' + v % 10);
                v /= 10;
            } while (v);
            for (k = tn - 1; k >= 0; k--)
                b[n++] = t[k];
            b[n++] = ']';
            pend_space = 0;
            emit_word(b, n, WC_DIM);
            pend_space = sp;
        }
    }
}

static void add_anchor(const char *id)
{
    int n = slen(id), k;

    if (anch_n >= MAX_ANCH || anch_name_n + (unsigned)n + 1 > ANCH_MAX)
        return;
    WM->anch_off[anch_n] = anch_name_n;
    for (k = 0; k <= n; k++)
        WM->anch_names[anch_name_n + (unsigned)k] = id[k];
    anch_name_n += (unsigned)n + 1;
    WM->anch_y[anch_n++] = y + (line_has ? 0 : pend_gap);
}

/* ---- tags ---------------------------------------------------------------------------- */

enum {
    T_UNK, T_A, T_B, T_I, T_U, T_CODE, T_PRE, T_P, T_BLOCK, T_BR, T_HR,
    T_H1, T_H2, T_H3, T_H4, T_H5, T_H6, T_UL, T_OL, T_LI, T_DL, T_DT, T_DD,
    T_BQ, T_TABLE, T_TR, T_TD, T_TH, T_CAPTION, T_IMG, T_INPUT, T_BUTTON,
    T_CENTER, T_TITLE, T_BASE, T_RAW, T_SKIP, T_VOID
};

static const struct { const char *name; unsigned char id; } tags[] = {
    {"a", T_A}, {"b", T_B}, {"strong", T_B}, {"i", T_I}, {"em", T_I},
    {"cite", T_I}, {"var", T_I}, {"dfn", T_I}, {"u", T_U}, {"ins", T_U},
    {"code", T_CODE}, {"tt", T_CODE}, {"kbd", T_CODE}, {"samp", T_CODE},
    {"pre", T_PRE}, {"p", T_P}, {"div", T_BLOCK}, {"br", T_BR}, {"hr", T_HR},
    {"h1", T_H1}, {"h2", T_H2}, {"h3", T_H3}, {"h4", T_H4}, {"h5", T_H5},
    {"h6", T_H6}, {"ul", T_UL}, {"menu", T_UL}, {"dir", T_UL}, {"ol", T_OL},
    {"li", T_LI}, {"dl", T_DL}, {"dt", T_DT}, {"dd", T_DD},
    {"blockquote", T_BQ}, {"table", T_TABLE}, {"tr", T_TR}, {"td", T_TD},
    {"th", T_TH}, {"caption", T_CAPTION}, {"img", T_IMG}, {"input", T_INPUT},
    {"button", T_BUTTON}, {"center", T_CENTER}, {"title", T_TITLE},
    {"base", T_BASE}, {"script", T_RAW}, {"style", T_RAW},
    {"svg", T_SKIP}, {"select", T_SKIP}, {"textarea", T_SKIP},
    {"iframe", T_SKIP}, {"object", T_SKIP}, {"embed", T_SKIP},
    {"video", T_SKIP}, {"audio", T_SKIP}, {"canvas", T_SKIP},
    {"template", T_SKIP}, {"map", T_SKIP}, {"datalist", T_SKIP},
    {"math", T_SKIP}, {"dialog", T_SKIP}, {"noembed", T_SKIP},
    {"address", T_BLOCK}, {"article", T_BLOCK}, {"aside", T_BLOCK},
    {"details", T_BLOCK}, {"fieldset", T_BLOCK}, {"figcaption", T_BLOCK},
    {"figure", T_BLOCK}, {"footer", T_BLOCK}, {"form", T_BLOCK},
    {"header", T_BLOCK}, {"hgroup", T_BLOCK}, {"main", T_BLOCK},
    {"nav", T_BLOCK}, {"section", T_BLOCK}, {"summary", T_BLOCK},
    {"legend", T_BLOCK}, {"body", T_BLOCK},
    {"meta", T_VOID}, {"link", T_VOID}, {"wbr", T_VOID}, {"col", T_VOID},
    {"area", T_VOID}, {"param", T_VOID}, {"source", T_VOID}, {"track", T_VOID},
};

/* ---- first-pass CSS stylesheet support ------------------------------------ */
#define CSS_MAX_RULES 96
struct css_rule { char selector[16]; unsigned char display_none, center, bold, italic, underline; };
static struct css_rule css_rules[CSS_MAX_RULES];
static int css_rule_n;
static int css_ident(char c) { return is_alpha(c) || is_digit(c) || c == '-' || c == '_'; }

/* Parse simple type-selector rules. Unsupported selectors/declarations are
   ignored safely; collection happens before layout, regardless of rule order. */
static void css_parse(const char *s, unsigned n)
{
    unsigned p = 0;
    while (p < n && css_rule_n < CSS_MAX_RULES) {
        char sel[16]; unsigned sl = 0; int hide = 0, cent = 0, bld = 0, ital_css = 0, under = 0;
        while (p < n && (is_space(s[p]) || s[p] == ',')) p++;
        if (p + 1 < n && s[p] == '/' && s[p+1] == '*') {
            p += 2; while (p + 1 < n && !(s[p] == '*' && s[p+1] == '/')) p++;
            if (p + 1 < n) p += 2; continue;
        }
        while (p < n && css_ident(s[p])) { if (sl + 1 < sizeof(sel)) sel[sl++] = lc(s[p]); p++; }
        sel[sl] = 0;
        while (p < n && is_space(s[p])) p++;
        if (!sl || p >= n || s[p] != '{') {
            while (p < n && s[p] != '}' && s[p] != ';') p++;
            if (p < n) p++; continue;
        }
        p++;
        while (p < n && s[p] != '}') {
            char prop[24], val[32]; unsigned pl = 0, vl = 0;
            while (p < n && (is_space(s[p]) || s[p] == ';')) p++;
            while (p < n && css_ident(s[p])) { if (pl + 1 < sizeof(prop)) prop[pl++] = lc(s[p]); p++; }
            prop[pl] = 0;
            while (p < n && is_space(s[p])) p++;
            if (p >= n || s[p] != ':') { while (p < n && s[p] != ';' && s[p] != '}') p++; continue; }
            p++;
            while (p < n && is_space(s[p])) p++;
            while (p < n && s[p] != ';' && s[p] != '}') { if (vl + 1 < sizeof(val)) val[vl++] = lc(s[p]); p++; }
            while (vl && is_space(val[vl-1])) vl--;
            val[vl] = 0;
            if (streq(prop, "display") && streq(val, "none")) hide = 1;
            if (streq(prop, "text-align") && streq(val, "center")) cent = 1;
            if (streq(prop, "font-weight") && (streq(val, "bold") || streq(val, "bolder") ||
                (val[0] >= '6' && val[0] <= '9'))) bld = 1;
            if (streq(prop, "font-style") && (streq(val, "italic") || streq(val, "oblique"))) ital_css = 1;
            if (streq(prop, "text-decoration") && streq(val, "underline")) under = 1;
            if (p < n && s[p] == ';') p++;
        }
        if (p < n && s[p] == '}') p++;
        if (hide || cent || bld || ital_css || under) {
            unsigned k; for (k = 0; k < sl; k++) css_rules[css_rule_n].selector[k] = sel[k];
            css_rules[css_rule_n].selector[sl] = 0;
            css_rules[css_rule_n].display_none = (unsigned char)hide;
            css_rules[css_rule_n].center = (unsigned char)cent;
            css_rules[css_rule_n].bold = (unsigned char)bld;
            css_rules[css_rule_n].italic = (unsigned char)ital_css;
            css_rules[css_rule_n].underline = (unsigned char)under;
            css_rule_n++;
        }
    }
}
static void css_collect(const char *s, unsigned n)
{
    unsigned p = 0; css_rule_n = 0;
    while (p + 6 < n) {
        if (s[p] == '<' && lc(s[p+1]) == 's' && lc(s[p+2]) == 't' &&
            lc(s[p+3]) == 'y' && lc(s[p+4]) == 'l' && lc(s[p+5]) == 'e' &&
            (is_space(s[p+6]) || s[p+6] == '>')) {
            unsigned st, en;
            while (p < n && s[p] != '>') p++;
            if (p >= n) break;
            st = ++p; en = st;
            while (en + 7 < n) {
                if (s[en] == '<' && s[en+1] == '/' && lc(s[en+2]) == 's' &&
                    lc(s[en+3]) == 't' && lc(s[en+4]) == 'y' &&
                    lc(s[en+5]) == 'l' && lc(s[en+6]) == 'e') break;
                en++;
            }
            css_parse(s + st, en - st); p = en;
        } else p++;
    }
}
static void css_for_tag(const char *name, int *hide, int *cent, int *bld, int *it, int *under)
{
    int k; *hide = *cent = *bld = *it = *under = 0;
    for (k = 0; k < css_rule_n; k++) if (streq(css_rules[k].selector, name)) {
        if (css_rules[k].display_none) *hide = 1;
        if (css_rules[k].center) *cent = 1;
        if (css_rules[k].bold) *bld = 1;
        if (css_rules[k].italic) *it = 1;
        if (css_rules[k].underline) *under = 1;
    }
}

static int tag_id(const char *name)
{
    unsigned k;

    for (k = 0; k < sizeof(tags) / sizeof(tags[0]); k++)
        if (streq(name, tags[k].name))
            return tags[k].id;
    return T_UNK;
}

static int is_void(int id)
{
    return id == T_BR || id == T_HR || id == T_IMG || id == T_INPUT ||
           id == T_BASE || id == T_VOID;
}

struct tag {
    char name[16];
    int  closing, selfclose, hidden, center;
    char href[300], alt[64], id[48], type[16], value[64];
};

/* True if the style text contains key (e.g. "display:none"), ignoring case and
   spaces. */
static int style_has(const char *style, const char *key)
{
    char norm[160];
    int o = 0, i, j;

    for (i = 0; style[i] && o < (int)sizeof(norm) - 1; i++)
        if (!is_space(style[i]))
            norm[o++] = lc(style[i]);
    norm[o] = 0;

    for (i = 0; norm[i]; i++) {
        for (j = 0; key[j] && norm[i + j] == key[j]; j++)
            ;
        if (!key[j])
            return 1;
    }
    return 0;
}

/* s[*i] == '<'. Parses a tag. Returns 0 when this '<' is not a tag. */
static int parse_tag(const char *s, unsigned n, unsigned *i, struct tag *t)
{
    unsigned p = *i + 1;
    int nl = 0;
    char style[160];

    t->closing = t->selfclose = t->hidden = t->center = 0;
    t->href[0] = t->alt[0] = t->id[0] = t->type[0] = t->value[0] = 0;
    style[0] = 0;

    if (p < n && s[p] == '/') {
        t->closing = 1;
        p++;
    }
    if (p >= n || !is_alpha(s[p]))
        return 0;
    while (p < n && (is_alpha(s[p]) || is_digit(s[p]) || s[p] == '-' || s[p] == ':')) {
        if (nl < (int)sizeof(t->name) - 1)
            t->name[nl++] = lc(s[p]);
        p++;
    }
    t->name[nl] = 0;

    for (;;) {
        char an[24];
        int al = 0;
        unsigned vs = 0, ve = 0;
        int has_value = 0;

        while (p < n && (is_space(s[p]) || s[p] == '/')) {
            if (s[p] == '/' && p + 1 < n && s[p + 1] == '>')
                t->selfclose = 1;
            p++;
        }
        if (p >= n) {
            *i = n;
            return 1;
        }
        if (s[p] == '>') {
            p++;
            break;
        }
        while (p < n && !is_space(s[p]) && s[p] != '=' && s[p] != '>' && s[p] != '/') {
            if (al < (int)sizeof(an) - 1)
                an[al++] = lc(s[p]);
            p++;
        }
        an[al] = 0;
        while (p < n && is_space(s[p]))
            p++;
        if (p < n && s[p] == '=') {
            p++;
            while (p < n && is_space(s[p]))
                p++;
            has_value = 1;
            if (p < n && (s[p] == '"' || s[p] == '\'')) {
                char q = s[p++];

                vs = p;
                while (p < n && s[p] != q)
                    p++;
                ve = p;
                if (p < n)
                    p++;
            } else {
                vs = p;
                while (p < n && !is_space(s[p]) && s[p] != '>')
                    p++;
                ve = p;
            }
        }
        if (!al)
            continue;
        if (streq(an, "hidden")) {
            t->hidden = 1;
        } else if (!has_value) {
            continue;
        } else if (streq(an, "href")) {
            decode_to(t->href, sizeof(t->href), s + vs, ve - vs, 0);
        } else if (streq(an, "alt")) {
            decode_to(t->alt, sizeof(t->alt), s + vs, ve - vs, 1);
        } else if (streq(an, "id") || (streq(an, "name") && !t->id[0])) {
            decode_to(t->id, sizeof(t->id), s + vs, ve - vs, 0);
        } else if (streq(an, "type")) {
            decode_to(t->type, sizeof(t->type), s + vs, ve - vs, 0);
        } else if (streq(an, "value")) {
            decode_to(t->value, sizeof(t->value), s + vs, ve - vs, 1);
        } else if (streq(an, "align")) {
            char v[12];

            decode_to(v, sizeof(v), s + vs, ve - vs, 0);
            if (lc(v[0]) == 'c' && lc(v[1]) == 'e')
                t->center = 1;
        } else if (streq(an, "style")) {
            decode_to(style, sizeof(style), s + vs, ve - vs, 0);
        }
    }

    if (style[0]) {
        if (style_has(style, "display:none"))
            t->hidden = 1;
        if (style_has(style, "text-align:center"))
            t->center = 1;
    }
    *i = p;
    return 1;
}

static void push_center(int id)
{
    if (cdepth < (int)sizeof(cstack)) {
        cstack[cdepth++] = (unsigned char)id;
        center++;
    }
}

static void pop_center(int id)
{
    if (cdepth > 0 && cstack[cdepth - 1] == id) {
        cdepth--;
        center--;
    }
}

static void add_marker(const char *txt, int bullet)
{
    int style = cur_style(), w = tw(txt, slen(txt), style, 1);
    int x;

    if (bullet) {
        x = left - M->unit;
        w = M->unit;
    } else {
        x = left - w - tw(" ", 1, style, 1);
    }
    if (x < 0)
        x = 0;
    add_item(bullet ? WI_BULLET : WI_TEXT, style, 1, WC_TEXT, x, w,
             M->line_h(style, 1), txt, slen(txt), -1);
}

static void skip_raw(const char *s, unsigned n, unsigned *i, const char *name)
{
    unsigned p = *i;
    int nl = slen(name);

    while (p + 2 + (unsigned)nl < n) {
        if (s[p] == '<' && s[p + 1] == '/') {
            int k;

            for (k = 0; k < nl; k++)
                if (lc(s[p + 2 + (unsigned)k]) != name[k])
                    break;
            if (k == nl) {
                while (p < n && s[p] != '>')
                    p++;
                *i = p < n ? p + 1 : n;
                return;
            }
        }
        p++;
    }
    *i = n;
}

static void read_title(const char *s, unsigned n, unsigned *i)
{
    unsigned p = *i;
    unsigned st = p;

    while (p + 7 < n) {
        if (s[p] == '<' && s[p + 1] == '/' && lc(s[p + 2]) == 't' &&
            lc(s[p + 3]) == 'i' && lc(s[p + 4]) == 't' && lc(s[p + 5]) == 'l' &&
            lc(s[p + 6]) == 'e')
            break;
        p++;
    }
    if (p + 7 >= n)
        p = n;
    if (!title[0])
        decode_to(title, sizeof(title), s + st, p - st, 1);
    while (p < n && s[p] != '>')
        p++;
    *i = p < n ? p + 1 : n;
}

static int heading_size(int id)
{
    int sz = (id == T_H1) ? 3 : (id == T_H2 || id == T_H3) ? 2 : 1;

    return sz > M->max_size ? M->max_size : sz;
}

static void tag_event(struct tag *t, const char *s, unsigned n, unsigned *i)
{
    int css_hide = 0, css_center = 0, css_bold = 0, css_italic = 0, css_under = 0;
    css_for_tag(t->name, &css_hide, &css_center, &css_bold, &css_italic, &css_under);
    int id = tag_id(t->name);
    int gap = M->gap_block;

    if (skip_depth) {
        if (streq(t->name, skip_name) && !is_void(id)) {
            if (t->closing)
                skip_depth--;
            else if (!t->selfclose)
                skip_depth++;
        }
        return;
    }

    if (!t->closing && t->id[0])
        add_anchor(t->id);
    if (t->closing) {
        if (css_center) pop_center(id);
        if (css_bold && bold > 0) bold--;
        if (css_italic && ital > 0) ital--;
        if (css_under && uline > 0) uline--;
    } else {
        if (css_hide) {
            if (!t->selfclose && !is_void(id)) {
                int k = 0;
                while (t->name[k] && k < (int)sizeof(skip_name) - 1) { skip_name[k] = t->name[k]; k++; }
                skip_name[k] = 0; skip_depth = 1;
            }
            return;
        }
        if (css_center) push_center(id);
        if (css_bold) bold++;
        if (css_italic) ital++;
        if (css_under) uline++;
    }

    if (id == T_RAW) {
        if (!t->closing)
            skip_raw(s, n, i, t->name);
        return;
    }
    if (id == T_TITLE) {
        if (!t->closing)
            read_title(s, n, i);
        return;
    }
    if (id == T_SKIP || (t->hidden && !t->closing && !is_void(id))) {
        if (!t->closing && !t->selfclose) {
            int k = 0;

            while (t->name[k] && k < (int)sizeof(skip_name) - 1) {
                skip_name[k] = t->name[k];
                k++;
            }
            skip_name[k] = 0;
            skip_depth = 1;
        }
        return;
    }

    switch (id) {
    case T_A:
        if (t->closing) {
            close_link();
        } else if (t->href[0]) {
            close_link();
            cur_link = add_link(t->href);
            link_had_text = 0;
        }
        break;
    case T_B:    if (t->closing) { if (bold > 0) bold--; } else bold++; break;
    case T_I:    if (t->closing) { if (ital > 0) ital--; } else ital++; break;
    case T_U:    if (t->closing) { if (uline > 0) uline--; } else uline++; break;
    case T_CODE: if (t->closing) { if (mono > 0) mono--; } else mono++; break;

    case T_PRE:
        if (t->closing) {
            if (in_pre) {
                in_pre = 0;
                pre_text("", 0, 0);             /* write the last line */
                if (mono > 0)
                    mono--;
                new_block(gap);
            }
        } else {
            new_block(gap);
            in_pre = 1;
            mono++;
            pre_first = 1;
        }
        break;

    case T_P:
    case T_BLOCK:
    case T_CENTER: {
        int g = (id == T_P) ? gap : 0;

        if (t->closing) {
            new_block(g);
            pop_center(id);
            new_block(g);
        } else {
            new_block(g);
            if (id == T_CENTER || t->center)
                push_center(id);
        }
        break;
    }

    case T_BR:
        if (!t->closing)
            line_break();
        break;

    case T_HR:
        new_block(0);
        add_item(WI_RULE, 0, 1, WC_DIM, left, right - left, M->line_h(0, 1),
                 "", 0, -1);
        line_flush();
        new_block(0);
        break;

    case T_H1: case T_H2: case T_H3: case T_H4: case T_H5: case T_H6:
        if (t->closing) {
            new_block(gap);
            pop_center(id);
            if (bold > 0) bold--;
            if (heading > 0) heading--;
            cur_size = 1;
            new_block(gap);
        } else {
            new_block(gap);
            if (t->center)
                push_center(id);
            bold++;
            heading++;
            cur_size = heading_size(id);
        }
        break;

    case T_UL:
    case T_OL:
        if (t->closing) {
            if (list_depth > 0) {
                list_depth--;
                new_block(list_depth ? 0 : gap);
                set_left(left - 2 * M->unit);
            }
        } else {
            new_block(list_depth ? 0 : gap);
            if (list_depth < 12) {
                list_ordered[list_depth] = (id == T_OL);
                list_count[list_depth] = 0;
            }
            list_depth++;
            set_left(left + 2 * M->unit);
        }
        break;

    case T_LI:
        if (!t->closing) {
            marker_item = -1;
            new_block(0);
            if (list_depth > 0 && list_depth <= 12 && list_ordered[list_depth - 1]) {
                char b[16];
                int v = ++list_count[list_depth - 1], k = 0, tn = 0;
                char tmp[8];

                do {
                    tmp[tn++] = (char)('0' + v % 10);
                    v /= 10;
                } while (v);
                while (tn)
                    b[k++] = tmp[--tn];
                b[k++] = '.';
                b[k] = 0;
                add_marker(b, 0);
            } else {
                add_marker("*", 1);
            }
            marker_item = item_n - 1;
        } else {
            marker_item = -1;
            new_block(0);
        }
        break;

    case T_DL:
        new_block(gap);
        break;
    case T_DT:
        new_block(0);
        if (t->closing) { if (bold > 0) bold--; } else bold++;
        break;
    case T_DD:
        if (t->closing) {
            if (dd_open) {
                dd_open = 0;
                new_block(0);
                set_left(left - 2 * M->unit);
            }
        } else {
            if (dd_open) {
                dd_open = 0;
                set_left(left - 2 * M->unit);
            }
            new_block(0);
            dd_open = 1;
            set_left(left + 2 * M->unit);
        }
        break;

    case T_BQ:
        if (t->closing) {
            new_block(gap);
            set_left(left - 2 * M->unit);
        } else {
            new_block(gap);
            set_left(left + 2 * M->unit);
        }
        break;

    case T_TABLE:
    case T_CAPTION:
        new_block(0);
        break;
    case T_TR:
        new_block(0);
        cell_n = 0;
        break;
    case T_TD:
    case T_TH:
        if (t->closing) {
            pop_center(id);
            if (id == T_TH && bold > 0)
                bold--;
        } else {
            if (cell_n++ > 0) {
                pend_space = 3;
                if (!line_has)
                    pend_space = 0;
            }
            if (id == T_TH)
                bold++;
            if (t->center)
                push_center(id);
        }
        break;

    case T_IMG:
        if (!t->closing) {
            char b[56];
            int bl = 0, k;

            if (t->alt[0]) {
                b[bl++] = '[';
                for (k = 0; t->alt[k] && bl < 44; k++)
                    b[bl++] = t->alt[k];
                if (t->alt[k]) {
                    b[bl++] = '.';
                    b[bl++] = '.';
                }
                b[bl++] = ']';
                emit_text(b, bl, WC_DIM);
            } else if (cur_link >= 0) {
                emit_text("[img]", 5, WC_DIM);
            }
        }
        break;

    case T_INPUT:
        if (!t->closing) {
            char b[72];
            int bl = 0, k;
            const char *label = 0;
            int ty = lc(t->type[0]);

            if (streq(t->type, "hidden"))
                break;
            if (streq(t->type, "checkbox")) {
                emit_text("[ ]", 3, WC_DIM);
                break;
            }
            if (streq(t->type, "radio")) {
                emit_text("( )", 3, WC_DIM);
                break;
            }
            if (streq(t->type, "submit") || streq(t->type, "button") ||
                streq(t->type, "reset") || streq(t->type, "image"))
                label = t->value[0] ? t->value : (streq(t->type, "reset") ? "Reset" : "Submit");
            else if (t->value[0] && ty != 'p')
                label = t->value;
            b[bl++] = '[';
            if (label) {
                for (k = 0; label[k] && bl < 60; k++)
                    b[bl++] = label[k];
            } else {
                for (k = 0; k < 8; k++)
                    b[bl++] = '_';
            }
            b[bl++] = ']';
            emit_text(b, bl, WC_DIM);
        }
        break;

    case T_BUTTON:
        emit_text(t->closing ? "]" : "[", 1, WC_DIM);
        break;

    case T_BASE:
        if (t->href[0] && !base_href[0]) {
            int k;

            for (k = 0; t->href[k] && k < (int)sizeof(base_href) - 1; k++)
                base_href[k] = t->href[k];
            base_href[k] = 0;
        }
        break;

    default:
        break;
    }
}

/* ---- the parse loop ---------------------------------------------------------------- */

static void run(void)
{
    const char *s = WM->html;
    unsigned n = html_len, i = 0, ts;
    struct tag t;

    css_collect(s, n);
    if (n >= 3 && (u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF)
        i = 3;                                  /* UTF-8 byte order mark */

    while (i < n && !trunc) {
        if (s[i] != '<') {
            ts = i;
            while (i < n && s[i] != '<')
                i++;
            if (!skip_depth)
                text(s + ts, i - ts);
            continue;
        }
        if (i + 3 < n && s[i + 1] == '!' && s[i + 2] == '-' && s[i + 3] == '-') {
            i += 4;
            while (i + 2 < n && !(s[i] == '-' && s[i + 1] == '-' && s[i + 2] == '>'))
                i++;
            i = (i + 2 < n) ? i + 3 : n;
            continue;
        }
        if (i + 1 < n && (s[i + 1] == '!' || s[i + 1] == '?')) {
            while (i < n && s[i] != '>')
                i++;
            i = i < n ? i + 1 : n;
            continue;
        }
        if (!parse_tag(s, n, &i, &t)) {
            if (!skip_depth)
                text("<", 1);
            i++;
            continue;
        }
        tag_event(&t, s, n, &i);
    }
}

/* ---- public API ------------------------------------------------------------------- */

void web_begin(void)
{
    html_len = 0;
    plain = 0;
    trunc = 0;
    html_cut = 0;
    item_n = link_n = anch_n = 0;
    pool_n = href_n = anch_name_n = 0;
    title[0] = 0;
    base_href[0] = 0;
}

void web_set_plain(int p)
{
    plain = p;
}

void web_feed(const u8 *data, u16 len)
{
    u16 k;

    for (k = 0; k < len; k++) {
        if (html_len >= HTML_MAX) {
            html_cut = 1;                       /* input did not fit */
            return;
        }
        WM->html[html_len++] = (char)data[k];
    }
}

int web_truncated(void)
{
    return trunc || html_cut;
}

int web_layout(int width, const web_metrics_t *m)
{
    M = m;
    item_n = link_n = anch_n = 0;
    pool_n = href_n = anch_name_n = 0;
    title[0] = 0;
    base_href[0] = 0;
    trunc = 0;

    y = 0;
    left = 0;
    right = width;
    cur_x = 0;
    line_first = 0;
    line_h_cur = 0;
    line_has = 0;
    pend_gap = 0;
    pend_space = 0;
    bold = ital = mono = uline = heading = 0;
    cur_size = 1;
    cur_link = -1;
    link_had_text = 0;
    in_pre = pre_first = 0;
    pre_len = 0;
    center = cdepth = 0;
    list_depth = 0;
    dd_open = 0;
    cell_n = 0;
    marker_item = -1;
    skip_depth = 0;

    if (plain) {
        in_pre = 1;
        mono = 1;
        pre_first = 0;
        pre_text(WM->html, html_len, 0);
        in_pre = 0;
        pre_text("", 0, 0);
    } else {
        run();
        if (in_pre) {
            in_pre = 0;
            pre_text("", 0, 0);
        }
    }
    close_link();
    line_flush();
    return y + m->gap_block;
}

const char *web_title(void)  { return title; }
const char *web_base(void)   { return base_href; }
int  web_item_count(void)    { return item_n; }
const web_item_t *web_item(int i) { return &WM->items[i]; }
const char *web_item_text(const web_item_t *it) { return WM->pool + it->text; }
int  web_link_count(void)    { return link_n; }

const char *web_link_href(int link)
{
    if (link < 0 || link >= link_n)
        return "";
    return WM->hrefs + WM->link_off[link];
}

int web_anchor_y(const char *id)
{
    int k;

    for (k = 0; k < anch_n; k++)
        if (streq(WM->anch_names + WM->anch_off[k], id))
            return WM->anch_y[k];
    return -1;
}

int web_hit_link(int x, int yy)
{
    int k;

    for (k = item_n - 1; k >= 0; k--) {
        const web_item_t *it = &WM->items[k];

        if (it->link >= 0 && it->kind == WI_TEXT && x >= it->x &&
            x < it->x + (int)it->w && yy >= it->y && yy < it->y + (int)it->h)
            return it->link;
    }
    return -1;
}
