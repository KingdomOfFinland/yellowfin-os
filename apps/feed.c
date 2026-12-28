/* apps/feed.c - RSS 2.0 / Atom feed fetch + parse. No libc, no malloc. */
#include "feed.h"
#include "cp437.h"

/* ---------------------------------------------------------------------
 * tiny helpers (no libc)
 * --------------------------------------------------------------------- */

static int str_len(const char *s) { int n = 0; while (s[n]) n++; return n; }

static int lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static int mem_eq(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static int mem_eq_ci(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (lc((unsigned char)a[i]) != lc((unsigned char)b[i])) return 0;
    return 1;
}

/* first occurrence of needle in [h, end), or 0 */
static const char *mem_find(const char *h, const char *end, const char *needle)
{
    int n = str_len(needle);
    if (n == 0) return h;
    for (; h + n <= end; h++)
        if (*h == needle[0] && mem_eq(h, needle, n)) return h;
    return 0;
}

static void str_copy(char *d, const char *s, int max)
{
    int i = 0;
    while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

/* ---------------------------------------------------------------------
 * text cleanup: CDATA, entities, UTF-8 -> Latin-1, tag stripping, spaces
 * --------------------------------------------------------------------- */

typedef struct {
    char *out;
    int max, n;
    int pending_space, in_tag, strip;
} sink_t;

static void sink_put(sink_t *k, char c)
{
    if (k->n < k->max - 1) k->out[k->n++] = c;
}

static void sink_cp(sink_t *k, unsigned cp)
{
    char tmp[4];
    int tn = 0, i;

    if (k->strip) {
        if (k->in_tag) { if (cp == '>') k->in_tag = 0; return; }
        if (cp == '<') { k->in_tag = 1; k->pending_space = 1; return; }
    }
    if (cp == 9 || cp == 10 || cp == 13 || cp == 32 || cp == 0xA0) {
        k->pending_space = 1;
        return;
    }
    if (cp < 32 || cp == 0x7F || cp == 0xAD || cp == 0x200B || cp == 0xFEFF) return;

#ifndef FEED_KEEP_LATIN1
    /* The desktop font has no accented glyphs yet (they draw as '?'), so fall back to the
     * base letter: ä -> a, ö -> o, å -> a. Define FEED_KEEP_LATIN1 once the font has them. */
    if (cp >= 0xC0 && cp <= 0xFF) {
        static const char base[] =
            "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"      /* 0xC0 - 0xDF */
            "aaaaaaaceeeeiiiidnooooo/ouuuuyty";     /* 0xE0 - 0xFF */
        tmp[tn++] = base[cp - 0xC0];
    } else
#endif

	if (cp == 0xA9) { tmp[tn++] = '('; tmp[tn++] = 'C'; tmp[tn++] = ')'; }
		else
    if (cp < 0x7F || (cp >= 0xA1 && cp <= 0xFF)) {
        tmp[tn++] = yf_cp437(cp);
    } else {
        switch (cp) {
        case 0x2018: case 0x2019: case 0x201A: tmp[tn++] = '\''; break;
        case 0x201C: case 0x201D: case 0x201E: tmp[tn++] = '"';  break;
        case 0x2010: case 0x2011: case 0x2012:
        case 0x2013: case 0x2014: case 0x2212: tmp[tn++] = '-';  break;
        case 0x2022: tmp[tn++] = '*'; break;
        case 0x2026: tmp[tn++] = '.'; tmp[tn++] = '.'; tmp[tn++] = '.'; break;
        case 0x20AC: tmp[tn++] = 'E'; tmp[tn++] = 'U'; tmp[tn++] = 'R'; break;
        default:     tmp[tn++] = '?'; break;
        }
    }

    if (k->n > 0 && k->pending_space) sink_put(k, ' ');
    k->pending_space = 0;
    for (i = 0; i < tn; i++) sink_put(k, tmp[i]);
}

/* decode one UTF-8 sequence at s; returns the pointer after it */
static const char *utf8_next(const char *s, const char *e, unsigned *cp)
{
    unsigned char c = (unsigned char)*s;
    int need, i;
    unsigned v;

    if (c < 0x80) { *cp = c; return s + 1; }
    if (c >= 0xC2 && c <= 0xDF)      need = 1;
    else if (c >= 0xE0 && c <= 0xEF) need = 2;
    else if (c >= 0xF0 && c <= 0xF4) need = 3;
    else                             need = -1;
    if (need < 0 || s + need >= e) { *cp = '?'; return s + 1; }
    v = c & (0x1Fu >> (need - 1));
    for (i = 1; i <= need; i++) {
        unsigned char d = (unsigned char)s[i];
        if ((d & 0xC0) != 0x80) { *cp = '?'; return s + 1; }
        v = (v << 6) | (d & 0x3F);
    }
    *cp = v;
    return s + need + 1;
}

static const struct { const char *name; unsigned cp; } entities[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' },
    { "nbsp", 0xA0 },
    { "auml", 0xE4 }, { "ouml", 0xF6 }, { "aring", 0xE5 },
    { "Auml", 0xC4 }, { "Ouml", 0xD6 }, { "Aring", 0xC5 },
    { "eacute", 0xE9 }, { "uuml", 0xFC }, { "Uuml", 0xDC },
    { "hellip", 0x2026 }, { "ndash", 0x2013 }, { "mdash", 0x2014 },
    { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
    { "euro", 0x20AC }, { "copy", 0xA9 },
    { 0, 0 }
};

/* s points at '&'. On success sets *cp and *adv (bytes used) and returns 1. */
static int parse_entity(const char *s, const char *e, unsigned *cp, int *adv)
{
    int len = 0, i;
    const char *name = s + 1;

    while (s + 1 + len < e && len < 12 && name[len] != ';') len++;
    if (s + 1 + len >= e || name[len] != ';' || len == 0) return 0;

    if (name[0] == '#') {
        unsigned v = 0;
        if (len >= 2 && (name[1] == 'x' || name[1] == 'X')) {
            if (len < 3) return 0;
            for (i = 2; i < len; i++) {
                int c = lc((unsigned char)name[i]);
                if (is_digit(c))               v = v * 16 + (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') v = v * 16 + (unsigned)(c - 'a' + 10);
                else return 0;
            }
        } else {
            for (i = 1; i < len; i++) {
                if (!is_digit(name[i])) return 0;
                v = v * 10 + (unsigned)(name[i] - '0');
            }
        }
        *cp = v; *adv = len + 2;
        return 1;
    }
    for (i = 0; entities[i].name; i++) {
        int nl = str_len(entities[i].name);
        if (nl == len && mem_eq(name, entities[i].name, len)) {
            *cp = entities[i].cp; *adv = len + 2;
            return 1;
        }
    }
    return 0;
}

void feed_clean(const char *s, int n, char *out, int max, int strip_html)
{
    sink_t k;
    const char *e = s + n;

    k.out = out; k.max = max; k.n = 0;
    k.pending_space = 0; k.in_tag = 0; k.strip = strip_html;

    while (s < e) {
        unsigned cp;

        if (e - s >= 9 && mem_eq(s, "<![CDATA[", 9)) {       /* raw text, no entities */
            const char *c, *ce;
            s += 9;
            c = mem_find(s, e, "]]>");
            ce = c ? c : e;
            while (s < ce) { s = utf8_next(s, ce, &cp); sink_cp(&k, cp); }
            s = c ? c + 3 : e;
            continue;
        }
        if (*s == '&') {
            int adv;
            if (parse_entity(s, e, &cp, &adv)) { sink_cp(&k, cp); s += adv; continue; }
        }
        s = utf8_next(s, e, &cp);
        sink_cp(&k, cp);
    }
    if (max > 0) out[k.n] = 0;
}

/* ---------------------------------------------------------------------
 * dates
 * --------------------------------------------------------------------- */

static const char *const month_names[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

/* copy "hh:mm[:ss]" starting at p into d (max 8 chars); returns chars copied */
static int copy_time(const char *p, char *d)
{
    int n = 0;
    while ((is_digit(*p) || *p == ':') && n < 8) d[n++] = *p++;
    d[n] = 0;
    return n;
}

void feed_date_short(const char *in, char *out, int max)
{
    char buf[40], time[10], wd[4];
    const char *p = in;
    int n = 0, day = 0, mo = -1, i;

    wd[0] = 0;
    while (*p == ' ') p++;

    if (is_digit(p[0]) && is_digit(p[1]) && is_digit(p[2]) && is_digit(p[3]) && p[4] == '-') {
        /* ISO 8601: 2026-12-05T08:30:05Z */
        if (!is_digit(p[5]) || !is_digit(p[6]) || !is_digit(p[8]) || !is_digit(p[9])) goto raw;
        mo  = (p[5] - '0') * 10 + (p[6] - '0') - 1;
        day = (p[8] - '0') * 10 + (p[9] - '0');
        if (p[10] != 'T' && p[10] != 't' && p[10] != ' ') goto raw;
        if (copy_time(p + 11, time) < 5) goto raw;
    } else {
        /* RFC 822: Sat, 05 Dec 2026 08:30:05 +0200 */
        if (is_alpha(p[0]) && is_alpha(p[1]) && is_alpha(p[2]) && p[3] == ',') {
            wd[0] = p[0]; wd[1] = p[1]; wd[2] = p[2]; wd[3] = 0;
            p += 4;
            while (*p == ' ') p++;
        }
        while (is_digit(*p)) { day = day * 10 + (*p - '0'); p++; }
        while (*p == ' ') p++;
        for (i = 0; i < 12; i++) if (mem_eq_ci(p, month_names[i], 3)) mo = i;
        if (mo < 0) goto raw;
        while (is_alpha(*p)) p++;
        while (*p == ' ') p++;
        while (is_digit(*p)) p++;                 /* year */
        while (*p == ' ') p++;
        if (copy_time(p, time) < 5) goto raw;
    }
    if (day < 1 || day > 31 || mo < 0 || mo > 11) goto raw;

    if (wd[0]) { for (i = 0; wd[i]; i++) buf[n++] = wd[i]; buf[n++] = ' '; }
    for (i = 0; i < 3; i++) buf[n++] = month_names[mo][i];
    buf[n++] = ' ';
    if (day >= 10) buf[n++] = (char)('0' + day / 10);
    buf[n++] = (char)('0' + day % 10);
    buf[n++] = ' ';
    for (i = 0; time[i]; i++) buf[n++] = time[i];
    buf[n] = 0;
    str_copy(out, buf, max);
    return;

raw:
    str_copy(out, in, max);
}

/* ---------------------------------------------------------------------
 * XML scanning (just enough for feeds)
 * --------------------------------------------------------------------- */

typedef struct {
    const char *attr; int attr_len;     /* text between the name and '>' */
    const char *cont; int cont_len;     /* text between <name ...> and </name> */
    const char *next;                   /* first byte after the whole element */
} tag_t;

static int is_delim(char c)
{
    return c == '>' || c == ' ' || c == '/' || c == '\t' || c == '\r' || c == '\n';
}

/* find "<name" followed by a delimiter; returns the position of '<' */
static const char *find_open(const char *p, const char *end, const char *name)
{
    int n = str_len(name);
    while (p < end) {
        p = mem_find(p, end, "<");
        if (!p) return 0;
        if (p + 1 + n < end && mem_eq(p + 1, name, n) && is_delim(p[1 + n])) return p;
        p++;
    }
    return 0;
}

static int get_tag(const char *p, const char *end, const char *name, tag_t *t)
{
    const char *o = find_open(p, end, name);
    const char *q, *gt, *c;
    char close[40];
    int n = str_len(name), i, k;

    if (!o || n > 30) return 0;
    q = o + 1 + n;
    gt = q;
    while (gt < end && *gt != '>') gt++;
    if (gt >= end) return 0;

    t->attr = q;
    t->attr_len = (int)(gt - q);

    if (gt > q && gt[-1] == '/') {                    /* <name ... /> */
        t->attr_len--;
        t->cont = gt + 1;
        t->cont_len = 0;
        t->next = gt + 1;
        return 1;
    }

    i = 0;
    close[i++] = '<'; close[i++] = '/';
    for (k = 0; k < n; k++) close[i++] = name[k];
    close[i++] = '>'; close[i] = 0;
    c = mem_find(gt + 1, end, close);
    if (!c) return 0;
    t->cont = gt + 1;
    t->cont_len = (int)(c - (gt + 1));
    t->next = c + i;
    return 1;
}

/* value of name="..." (or '...') inside an attribute string; returns 1 if found */
static int get_attr(const char *a, int alen, const char *name, char *out, int max)
{
    int n = str_len(name), i;

    for (i = 0; i + n + 1 < alen; i++) {
        if ((i == 0 || a[i - 1] == ' ' || a[i - 1] == '\t' || a[i - 1] == '\n' || a[i - 1] == '\r') &&
            mem_eq(a + i, name, n) && a[i + n] == '=') {
            char q = a[i + n + 1];
            int s = i + n + 2, e = s;
            if (q != '"' && q != '\'') return 0;
            while (e < alen && a[e] != q) e++;
            if (e >= alen) return 0;
            feed_clean(a + s, e - s, out, max, 0);
            return 1;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------
 * feed parsing
 * --------------------------------------------------------------------- */

static void parse_item(const char *b, const char *e, feed_item_t *it)
{
    tag_t t;
    char tmp[64];
    const char *q;
    static const char *const date_tags[] = { "pubDate", "updated", "published", "dc:date", 0 };
    static const char *const desc_tags[] = { "description", "summary", 0 };
    int i;

    it->title[0] = it->link[0] = it->date[0] = it->desc[0] = 0;

    if (get_tag(b, e, "title", &t))
        feed_clean(t.cont, t.cont_len, it->title, FEED_TITLE_LEN, 1);

    /* RSS: <link>url</link>; Atom: <link href="url" rel="alternate"/> (skip rel=self etc.) */
    q = b;
    while (get_tag(q, e, "link", &t)) {
        char rel[24];
        q = t.next;
        if (t.cont_len > 0) {
            feed_clean(t.cont, t.cont_len, it->link, FEED_LINK_LEN, 0);
            break;
        }
        rel[0] = 0;
        get_attr(t.attr, t.attr_len, "rel", rel, sizeof rel);
        if (rel[0] && !(rel[0] == 'a' && rel[1] == 'l')) continue;     /* not "alternate" */
        if (get_attr(t.attr, t.attr_len, "href", it->link, FEED_LINK_LEN)) break;
    }

    for (i = 0; date_tags[i]; i++) {
        if (get_tag(b, e, date_tags[i], &t)) {
            feed_clean(t.cont, t.cont_len, tmp, sizeof tmp, 0);
            feed_date_short(tmp, it->date, FEED_DATE_LEN);
            break;
        }
    }

    for (i = 0; desc_tags[i]; i++) {
        if (get_tag(b, e, desc_tags[i], &t)) {
            feed_clean(t.cont, t.cont_len, it->desc, FEED_DESC_LEN, 1);
            break;
        }
    }
}

int feed_parse(const char *buf, int len, feed_t *f)
{
    const char *p = buf, *end = buf + len, *first, *c;
    const char *tag = "item";
    char close[16];
    tag_t t;

    f->count = 0;
    f->title[0] = 0;
    if (len < 8) return FEED_ERR_PARSE;

    if (len >= 5 && mem_eq(buf, "HTTP/", 5)) {            /* skip the response headers */
        const char *hdr = mem_find(buf, end, "\r\n\r\n");
        if (!hdr) return FEED_ERR_PARSE;
        p = hdr + 4;
    }

    first = find_open(p, end, "item");
    if (!first) { tag = "entry"; first = find_open(p, end, "entry"); }
    if (!first) return FEED_ERR_PARSE;

    if (get_tag(p, first, "title", &t))                    /* channel / feed title */
        feed_clean(t.cont, t.cont_len, f->title, sizeof f->title, 1);

    close[0] = '<'; close[1] = '/';
    {
        int n = str_len(tag), i;
        for (i = 0; i < n; i++) close[2 + i] = tag[i];
        close[2 + n] = '>'; close[3 + n] = 0;
    }

    p = first;
    while (f->count < FEED_MAX_ITEMS) {
        const char *o = find_open(p, end, tag);
        if (!o) break;
        c = mem_find(o, end, close);
        if (!c) break;                                     /* cut-off feed: keep what we have */
        parse_item(o, c, &f->items[f->count]);
        if (f->items[f->count].title[0]) f->count++;
        p = c + str_len(close);
    }

    return f->count > 0 ? f->count : FEED_ERR_PARSE;
}

const char *feed_error_str(int err)
{
    switch (err) {
    case FEED_ERR_NET:      return "No connection";
    case FEED_ERR_HTTP:     return "Server error";
    case FEED_ERR_PARSE:    return "Not a feed";
    case FEED_ERR_REDIRECT: return "Too many redirects";
    default:                return "Unknown error";
    }
}

/* ---------------------------------------------------------------------
 * fetch: redirects, chunked bodies
 * --------------------------------------------------------------------- */

static int response_status(const char *r, int len)
{
    int i = 0, code = 0;
    if (len < 12 || !mem_eq(r, "HTTP/", 5)) return 0;
    while (i < len && r[i] != ' ') i++;
    i++;
    while (i < len && is_digit(r[i])) { code = code * 10 + (r[i] - '0'); i++; }
    return code;
}

/* value of a header like "location:" (name includes the colon, any case) */
static int header_value(const char *h, const char *hend, const char *name, char *out, int max)
{
    int n = str_len(name);
    const char *p = h;

    while (p < hend) {
        if (hend - p > n && mem_eq_ci(p, name, n)) {
            const char *v = p + n, *e;
            while (v < hend && (*v == ' ' || *v == '\t')) v++;
            e = v;
            while (e < hend && *e != '\r' && *e != '\n') e++;
            if ((int)(e - v) >= max) return 0;
            { int i; for (i = 0; i < (int)(e - v); i++) out[i] = v[i]; out[e - v] = 0; }
            return 1;
        }
        while (p < hend && *p != '\n') p++;
        p++;
    }
    return 0;
}

/* turn a Location value into a full URL, relative to `cur` */
static int make_absolute(const char *cur, const char *loc, char *out)
{
    int i = 0, n;

    if (mem_eq_ci(loc, "http://", 7) || mem_eq_ci(loc, "https://", 8)) {
        if (str_len(loc) >= FEED_URL_LEN) return 0;
        str_copy(out, loc, FEED_URL_LEN);
        return 1;
    }
    {                                                      /* scheme://host of the current URL */
        const char *sch = mem_find(cur, cur + str_len(cur), "://");
        const char *hostend;
        if (!sch) return 0;
        hostend = sch + 3;
        while (*hostend && *hostend != '/') hostend++;
        n = (int)(hostend - cur);
        if (n + 1 + str_len(loc) >= FEED_URL_LEN) return 0;
        for (i = 0; i < n; i++) out[i] = cur[i];
        if (loc[0] != '/') out[i++] = '/';
        str_copy(out + i, loc, FEED_URL_LEN - i);
    }
    return 1;
}

/* undo "Transfer-Encoding: chunked" in place; returns the new body length */
static int dechunk(char *body, int len)
{
    int r = 0, w = 0;

    while (r < len) {
        int size = 0, digits = 0;
        while (r < len) {
            int c = lc((unsigned char)body[r]);
            if (is_digit(c))               size = size * 16 + (c - '0');
            else if (c >= 'a' && c <= 'f') size = size * 16 + (c - 'a' + 10);
            else break;
            digits++; r++;
        }
        while (r < len && body[r] != '\n') r++;            /* skip extensions and CRLF */
        r++;
        if (digits == 0 || size == 0) break;
        if (r + size > len) size = len - r;                /* truncated last chunk */
        { int i; for (i = 0; i < size; i++) body[w++] = body[r + i]; }
        r += size;
        if (r < len && body[r] == '\r') r++;
        if (r < len && body[r] == '\n') r++;
    }
    return w;
}

int feed_http_fetch(const char *url, char **body, int *blen)
{
    char cur[FEED_URL_LEN], loc[FEED_URL_LEN], next[FEED_URL_LEN];
    int hop;

    if (str_len(url) >= FEED_URL_LEN) return FEED_ERR_REDIRECT;
    str_copy(cur, url, sizeof cur);

    for (hop = 0; hop <= FEED_MAX_REDIRECTS; hop++) {
        char *resp, *hend;
        int rlen, status;

        if (feed_http_get(cur, &resp, &rlen) != 0 || rlen < 12) return FEED_ERR_NET;
        status = response_status(resp, rlen);
        hend = (char *)mem_find(resp, resp + rlen, "\r\n\r\n");

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (!hend || !header_value(resp, hend, "location:", loc, sizeof loc)) return FEED_ERR_REDIRECT;
            if (!make_absolute(cur, loc, next)) return FEED_ERR_REDIRECT;
            str_copy(cur, next, sizeof cur);
            continue;
        }
        if (status != 200 || !hend) return FEED_ERR_HTTP;

        {
            char te[24];
            char *b = hend + 4;
            int n = rlen - (int)(b - resp);
            if (header_value(resp, hend, "transfer-encoding:", te, sizeof te) &&
                mem_find(te, te + str_len(te), "chunked"))
                n = dechunk(b, n);
            *body = b;
            *blen = n;
            return 0;
        }
    }
    return FEED_ERR_REDIRECT;
}

int feed_fetch(const char *url, feed_t *f)
{
    char *body;
    int blen, r;

    f->count = 0;
    f->title[0] = 0;
    r = feed_http_fetch(url, &body, &blen);
    if (r != 0) return r;
    return feed_parse(body, blen, f);
}

/* ---------------------------------------------------------------------
 * shell helper: print "1. title" / "   date  link"
 * --------------------------------------------------------------------- */

void feed_dump(const feed_t *f, void (*print_line)(const char *line))
{
    char line[FEED_TITLE_LEN + FEED_LINK_LEN + 16];
    int i, n, j;

    str_copy(line, f->title[0] ? f->title : "(untitled feed)", sizeof line);
    print_line(line);

    for (i = 0; i < f->count; i++) {
        const feed_item_t *it = &f->items[i];

        n = 0;
        if (i + 1 >= 10) line[n++] = (char)('0' + (i + 1) / 10);
        line[n++] = (char)('0' + (i + 1) % 10);
        line[n++] = '.'; line[n++] = ' ';
        for (j = 0; it->title[j] && n < (int)sizeof line - 1; j++) line[n++] = it->title[j];
        line[n] = 0;
        print_line(line);

        n = 0;
        line[n++] = ' '; line[n++] = ' '; line[n++] = ' ';
        for (j = 0; it->date[j] && n < (int)sizeof line - 1; j++) line[n++] = it->date[j];
        line[n++] = ' '; line[n++] = ' ';
        for (j = 0; it->link[j] && n < (int)sizeof line - 1; j++) line[n++] = it->link[j];
        line[n] = 0;
        print_line(line);
    }
}

/* ---------------------------------------------------------------------
 * HTTP adapter: collects the raw response of http_get_url() (the same call
 * the `httpget` shell command uses) into one static buffer.
 * Build with -DFEED_NO_HTTP_STUB to supply your own feed_http_get (tests).
 * --------------------------------------------------------------------- */
static int last_net_result;

int feed_net_result(void) { return last_net_result; }

#ifndef FEED_NO_HTTP_STUB
#include "http.h"

#define FEED_RX_SIZE (128 * 1024)       /* a feed is ~30 KB; the rest is headroom */

static char feed_rx[FEED_RX_SIZE];
static int  feed_rx_len;

static void feed_sink(const u8 *d, u16 n)
{
    u16 i;
    for (i = 0; i < n && feed_rx_len < FEED_RX_SIZE; i++)
        feed_rx[feed_rx_len++] = (char)d[i];
}

int feed_http_get(const char *url, char **resp, int *len)
{
    u32 total = 0;
    int r;

    feed_rx_len = 0;
    r = http_get_url((char *)url, feed_sink, &total);
    last_net_result = r;
    if (r != HTTP_OK || feed_rx_len == 0)
        return 1;
    *resp = feed_rx;
    *len = feed_rx_len;
    return 0;
}
#endif