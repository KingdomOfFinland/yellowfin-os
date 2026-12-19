/* apps/feed.h - RSS 2.0 / Atom feed API for Yellowfin
 *
 *   feed_t f;
 *   int n = feed_fetch("https://www.iltalehti.fi/rss.xml", &f);
 *   if (n < 0) show(feed_error_str(n));
 *   else for (i = 0; i < f.count; i++) use(f.items[i].title, ...);
 *
 * All text comes out as plain single-byte text, HTML tags stripped, whitespace
 * collapsed, curly quotes and dashes turned into ' " -. Accented letters become
 * their base letter (ä -> a) because the desktop font has no accented glyphs yet;
 * compile feed.c with -DFEED_KEEP_LATIN1 to keep them as Latin-1 bytes instead.
 * No libc and no malloc: fixed sizes, everything lives in the feed_t.
 */
#ifndef FEED_H
#define FEED_H

#define FEED_MAX_ITEMS      24
#define FEED_TITLE_LEN      120    /* widget_text_ellipsis copies at most 120 chars */
#define FEED_LINK_LEN       192
#define FEED_DATE_LEN       32
#define FEED_DESC_LEN       160
#define FEED_URL_LEN        256
#define FEED_MAX_REDIRECTS  3

typedef struct feed_item {
    char title[FEED_TITLE_LEN];
    char link[FEED_LINK_LEN];
    char date[FEED_DATE_LEN];      /* short form: "Sat Dec 5 08:30:05" */
    char desc[FEED_DESC_LEN];      /* plain text, may be empty */
} feed_item_t;

typedef struct feed {
    char title[64];                /* feed title, e.g. "Iltalehti.fi tuoreimmat uutiset" */
    int  count;
    feed_item_t items[FEED_MAX_ITEMS];   /* ~12 KB: keep one static feed_t per widget */
} feed_t;

enum {
    FEED_ERR_NET      = -1,        /* no connection / request failed */
    FEED_ERR_HTTP     = -2,        /* server answered something other than 200 */
    FEED_ERR_PARSE    = -3,        /* no <item>/<entry> found */
    FEED_ERR_REDIRECT = -4         /* too many redirects or bad Location */
};

/* Download + parse (follows redirects). Returns item count (>= 0) or FEED_ERR_*. */
int  feed_fetch(const char *url, feed_t *f);

/* GET a URL (follows redirects, checks for 200, undoes chunked encoding) and hand back the
 * body inside the shared receive buffer. Returns 0 or FEED_ERR_NET/HTTP/REDIRECT.
 * The body is only valid until the next fetch. Used by feed_fetch and by weather.c. */
int  feed_http_fetch(const char *url, char **body, int *blen);

/* Parse a buffer: either a full HTTP response (headers are skipped) or bare XML.
 * Returns item count or FEED_ERR_PARSE. Does not need a trailing NUL. */
int  feed_parse(const char *buf, int len, feed_t *f);

const char *feed_error_str(int err);

/* "Sat, 05 Dec 2026 08:30:05 +0200" -> "Sat Dec 5 08:30:05"
 * "2026-12-05T08:30:05Z"            -> "Dec 5 08:30:05"
 * Anything else is copied as-is (truncated). */
void feed_date_short(const char *in, char *out, int max);

/* Text cleanup used by the parser (CDATA, entities, UTF-8 -> Latin-1, tags, spaces). */
void feed_clean(const char *s, int n, char *out, int max, int strip_html);

/* Debug helper for the shell: prints the feed through any "print a line" function. */
void feed_dump(const feed_t *f, void (*print_line)(const char *line));

/* HTTP layer (implemented at the bottom of feed.c on top of http_get_url).
 * Returns the RAW response (status line + headers + body) in a writable
 * buffer: 0 on success, nonzero on failure. feed_fetch handles redirects,
 * chunked bodies and the 200 check. */
int  feed_http_get(const char *url, char **resp, int *len);

/* The HTTP_* result of the last request (HTTP_OK, HTTP_ERR_DNS, HTTP_ERR_TLS, ...),
 * so the shell can explain a FEED_ERR_NET. */
int  feed_net_result(void);

#endif