/*
 * http.c - HTTP client, plain or over TLS
 * YellowFinOS
 *
 * http_get()      plain HTTP, same signature as before
 * http_get_ex()   same, with a use_tls flag
 * http_get_url()  takes "http://host[:port]/path" or "https://host[:port]/path"
 * http_fetch()    HTTP/1.1, redirects, chunked bodies, body-only sink
 *                 (declared in http_fetch.h)
 */

#include "http.h"
#include "http_fetch.h"
#include "tcp.h"
#include "tls/tls.h"
#include "dns.h"
#include "ipv4.h"
#include "url.h"

#define REQ_MAX 1024

static char req[REQ_MAX];
static u8   chunk[2048];

/* One set of functions per transport, so the GET code is written once. */
typedef struct {
    int  (*connect)(const char *host, const u8 *ip, u16 port);
    int  (*send)(const void *data, u32 length);
    int  (*recv)(void *buf, u16 capacity, u32 timeout_ms);
    void (*close)(void);
} io_t;

static int plain_connect(const char *host, const u8 *ip, u16 port)
{
    (void)host;
    return tcp_connect(ip, port, 1000);
}

static int tls_conn(const char *host, const u8 *ip, u16 port)
{
    return tls_connect(host, ip, port);
}

static const io_t io_plain = { plain_connect, tcp_send, tcp_recv, tcp_close };
static const io_t io_tls   = { tls_conn,      tls_send, tls_recv, tls_close };

/* Appends s to req at *n. Returns 0 if it doesn't fit. */
static int put(int *n, const char *s)
{
    while (*s) {
        if (*n >= REQ_MAX - 1)
            return 0;
        req[(*n)++] = *s++;
    }
    return 1;
}

int http_get_ex(const char *host, u16 port, const char *path, int use_tls,
                http_sink_t sink, u32 *total)
{
    const io_t *io = use_tls ? &io_tls : &io_plain;
    u8  ip[4];
    int n = 0;
    int r;
    u32 got = 0;

    if (total)
        *total = 0;

    if (!ipv4_parse(host, ip)) {
        if (dns_resolve(host, ip, 2000) != DNS_OK)
            return HTTP_ERR_DNS;
    }

    if (!put(&n, "GET ") || !put(&n, path) ||
        !put(&n, " HTTP/1.0\r\nHost: ") || !put(&n, host) ||
        !put(&n, "\r\nUser-Agent: YellowFinOS/0.4\r\n"
                 "Connection: close\r\n\r\n"))
        return HTTP_ERR_REQUEST;

    r = io->connect(host, ip, port);
    if (r != TCP_OK) {
        if (r == TLS_ERR_HANDSHAKE || r == TLS_ERR_CERT || r == TLS_ERR_INIT)
            return HTTP_ERR_TLS;
        return r == TCP_ERR_RESET ? HTTP_ERR_REFUSED : HTTP_ERR_CONNECT;
    }

    if (io->send(req, (u32)n) != TCP_OK) {
        io->close();
        return HTTP_ERR_SEND;
    }

    for (;;) {
        r = io->recv(chunk, sizeof(chunk), 5000);

        if (r > 0) {
            got += (u32)r;
            if (sink)
                sink(chunk, (u16)r);
        } else if (r == 0) {
            break;                          /* the server closed: done */
        } else {
            io->close();
            if (total)
                *total = got;
            return r == TCP_ERR_RESET ? HTTP_ERR_RESET : HTTP_ERR_TIMEOUT;
        }
    }

    io->close();
    if (total)
        *total = got;
    return HTTP_OK;
}

int http_get(const char *host, u16 port, const char *path,
             http_sink_t sink, u32 *total)
{
    return http_get_ex(host, port, path, 0, sink, total);
}


/* ---- http_fetch: HTTP/1.1, redirects, chunked, headers ------------------- */

#define HDR_MAX 8192

static char hdr[HDR_MAX];

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Case-insensitive compare of the header name at line (up to ':'). */
static int name_is(const char *line, const char *name)
{
    while (*name) {
        if (lower(*line) != *name)
            return 0;
        line++;
        name++;
    }
    return *line == ':';
}

static const char *value_of(const char *line)
{
    while (*line && *line != ':')
        line++;
    if (*line == ':')
        line++;
    while (*line == ' ' || *line == '\t')
        line++;
    return line;
}

static int starts_ci(const char *s, const char *prefix)
{
    while (*prefix) {
        if (lower(*s) != *prefix)
            return 0;
        s++;
        prefix++;
    }
    return 1;
}

typedef struct {
    int  mode;                      /* B_* */
    u32  left;                      /* bytes left in the length or chunk */
    u32  size;                      /* chunk size being parsed */
    int  state;                     /* CS_* */
    int  done;
} body_t;

enum { B_CLOSE, B_LENGTH, B_CHUNKED };
enum { CS_SIZE, CS_EXT, CS_SIZE_LF, CS_DATA, CS_DATA_CR, CS_DATA_LF };

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Feeds received bytes through the body decoder. Returns 0, or
   HTTP_ERR_PROTO when the chunk framing is broken. */
static int body_feed(body_t *b, const u8 *d, int n, http_sink_t sink,
                     http_info_t *info)
{
    while (n > 0 && !b->done) {
        if (b->mode == B_CLOSE || b->mode == B_LENGTH) {
            int take = n;

            if (b->mode == B_LENGTH && (u32)take > b->left)
                take = (int)b->left;
            if (take > 0) {
                if (sink)
                    sink(d, (u16)take);
                info->body_bytes += (u32)take;
            }
            if (b->mode == B_LENGTH) {
                b->left -= (u32)take;
                if (b->left == 0)
                    b->done = 1;
            }
            return 0;
        }

        /* chunked */
        switch (b->state) {
        case CS_SIZE: {
            int v = hexval((char)*d);

            if (v >= 0) {
                if (b->size > 0x0FFFFFFFu)
                    return HTTP_ERR_PROTO;
                b->size = b->size * 16 + (u32)v;
            } else if (*d == ';') {
                b->state = CS_EXT;
            } else if (*d == '\r') {
                b->state = CS_SIZE_LF;
            } else if (*d != ' ' && *d != '\t') {
                return HTTP_ERR_PROTO;
            }
            d++;
            n--;
            break;
        }
        case CS_EXT:
            if (*d == '\r')
                b->state = CS_SIZE_LF;
            d++;
            n--;
            break;
        case CS_SIZE_LF:
            if (*d != '\n')
                return HTTP_ERR_PROTO;
            d++;
            n--;
            if (b->size == 0) {
                b->done = 1;            /* last chunk; ignore the trailers */
            } else {
                b->left = b->size;
                b->state = CS_DATA;
            }
            break;
        case CS_DATA: {
            int take = n;

            if ((u32)take > b->left)
                take = (int)b->left;
            if (sink)
                sink(d, (u16)take);
            info->body_bytes += (u32)take;
            b->left -= (u32)take;
            d += take;
            n -= take;
            if (b->left == 0)
                b->state = CS_DATA_CR;
            break;
        }
        case CS_DATA_CR:
            if (*d != '\r')
                return HTTP_ERR_PROTO;
            d++;
            n--;
            b->state = CS_DATA_LF;
            break;
        case CS_DATA_LF:
            if (*d != '\n')
                return HTTP_ERR_PROTO;
            d++;
            n--;
            b->size = 0;
            b->state = CS_SIZE;
            break;
        }
    }
    return 0;
}

/* One request. Returns HTTP_OK, an HTTP_ERR_* code, or 1 when the answer is a
   redirect (its target is in loc). */
static int fetch_once(const url_t *u, http_sink_t sink, http_info_t *info,
                      char *loc, int locsz)
{
    const io_t *io = (u->scheme[4] == 's') ? &io_tls : &io_plain;
    u8   ip[4];
    int  n = 0, r, hl = 0, body_off = -1, i;
    body_t body;
    char *line;
    int  has_cl = 0, gzip = 0;
    u32  clen = 0;

    info->status = 0;
    info->chunked = 0;
    info->content_length = HTTP_LENGTH_UNKNOWN;
    info->body_bytes = 0;
    info->content_type[0] = 0;
    loc[0] = 0;

    if (!ipv4_parse(u->host, ip)) {
        if (dns_resolve(u->host, ip, 2000) != DNS_OK)
            return HTTP_ERR_DNS;
    }

    {
        char port[8];
        int  dflt = (u->scheme[4] == 's') ? 443 : 80;
        u32  p = u->port;
        int  pn = 0;
        char tmp[8];

        port[0] = 0;
        if (u->port != dflt) {
            do {
                tmp[pn++] = (char)('0' + p % 10);
                p /= 10;
            } while (p);
            port[0] = ':';
            for (i = 0; i < pn; i++)
                port[1 + i] = tmp[pn - 1 - i];
            port[1 + pn] = 0;
        }

        if (!put(&n, "GET ") || !put(&n, u->path) ||
            !put(&n, " HTTP/1.1\r\nHost: ") || !put(&n, u->host) ||
            !put(&n, port) ||
            !put(&n, "\r\nUser-Agent: YellowfinOS/0.4\r\n"
                     "Accept: text/html,text/plain;q=0.9,*/*;q=0.5\r\n"
                     "Accept-Encoding: identity\r\n"
                     "Connection: close\r\n\r\n"))
            return HTTP_ERR_REQUEST;
    }

    r = io->connect(u->host, ip, u->port);
    if (r != TCP_OK) {
        if (r == TLS_ERR_HANDSHAKE || r == TLS_ERR_CERT || r == TLS_ERR_INIT)
            return HTTP_ERR_TLS;
        return r == TCP_ERR_RESET ? HTTP_ERR_REFUSED : HTTP_ERR_CONNECT;
    }

    if (io->send(req, (u32)n) != TCP_OK) {
        io->close();
        return HTTP_ERR_SEND;
    }

    /* ---- read until the blank line that ends the headers ---- */
    while (body_off < 0) {
        r = io->recv(chunk, sizeof(chunk), 8000);
        if (r <= 0) {
            io->close();
            if (r == 0)
                return HTTP_ERR_PROTO;
            return r == TCP_ERR_RESET ? HTTP_ERR_RESET : HTTP_ERR_TIMEOUT;
        }
        if (hl + r > HDR_MAX - 1) {
            io->close();
            return HTTP_ERR_PROTO;      /* headers too large */
        }
        for (i = 0; i < r; i++)
            hdr[hl + i] = (char)chunk[i];
        hl += r;
        hdr[hl] = 0;
        for (i = (hl - r > 3 ? hl - r - 3 : 0); i + 3 < hl; i++) {
            if (hdr[i] == '\r' && hdr[i + 1] == '\n' &&
                hdr[i + 2] == '\r' && hdr[i + 3] == '\n') {
                body_off = i + 4;
                hdr[i + 2] = 0;         /* end of the header text */
                break;
            }
        }
    }

    /* ---- status line ---- */
    if (!(hdr[0] == 'H' && hdr[1] == 'T' && hdr[2] == 'T' && hdr[3] == 'P' &&
          hdr[4] == '/' && hdr[8] == ' ' && hdr[9] >= '0' && hdr[9] <= '9')) {
        io->close();
        return HTTP_ERR_PROTO;
    }
    info->status = (hdr[9] - '0') * 100 + (hdr[10] - '0') * 10 + (hdr[11] - '0');

    /* ---- header lines ---- */
    body.mode = B_CLOSE;
    body.left = 0;
    body.size = 0;
    body.state = CS_SIZE;
    body.done = 0;

    line = hdr;
    while (*line && *line != '\r')
        line++;                         /* skip the status line */
    while (*line == '\r' || *line == '\n')
        line++;

    while (*line) {
        char *eol = line;
        const char *v;

        while (*eol && *eol != '\r')
            eol++;
        {
            char save = *eol;

            *eol = 0;
            v = value_of(line);

            if (name_is(line, "content-length")) {
                u32 x = 0;

                for (i = 0; v[i] >= '0' && v[i] <= '9'; i++)
                    x = x * 10 + (u32)(v[i] - '0');
                clen = x;
                has_cl = 1;
            } else if (name_is(line, "transfer-encoding")) {
                if (starts_ci(v, "chunked"))
                    info->chunked = 1;
            } else if (name_is(line, "content-type")) {
                for (i = 0; v[i] && v[i] != ';' && v[i] != ' ' &&
                            i < (int)sizeof(info->content_type) - 1; i++)
                    info->content_type[i] = lower(v[i]);
                info->content_type[i] = 0;
            } else if (name_is(line, "content-encoding")) {
                if (!starts_ci(v, "identity"))
                    gzip = 1;
            } else if (name_is(line, "location")) {
                for (i = 0; v[i] && i < locsz - 1; i++)
                    loc[i] = v[i];
                loc[i] = 0;
            }
            *eol = save;
        }
        line = eol;
        while (*line == '\r' || *line == '\n')
            line++;
    }

    if (info->status >= 300 && info->status <= 308 && info->status != 304 &&
        info->status != 300 && info->status != 306 && loc[0]) {
        io->close();
        return 1;                       /* redirect: nothing to read */
    }

    if (gzip) {
        io->close();
        return HTTP_ERR_PROTO;          /* we asked for identity */
    }

    if (info->chunked) {
        body.mode = B_CHUNKED;
    } else if (has_cl) {
        body.mode = B_LENGTH;
        body.left = clen;
        info->content_length = clen;
        if (clen == 0)
            body.done = 1;
    }
    if (info->status == 204 || info->status == 304 ||
        (info->status >= 100 && info->status < 200))
        body.done = 1;

    r = body_feed(&body, (const u8 *)hdr + body_off, hl - body_off, sink, info);
    while (r == 0 && !body.done) {
        int got = io->recv(chunk, sizeof(chunk), 8000);

        if (got == 0)
            break;                      /* the server closed: done */
        if (got < 0) {
            io->close();
            return got == TCP_ERR_RESET ? HTTP_ERR_RESET : HTTP_ERR_TIMEOUT;
        }
        r = body_feed(&body, chunk, got, sink, info);
    }

    io->close();
    if (r != 0)
        return r;
    if ((body.mode == B_CHUNKED || body.mode == B_LENGTH) && !body.done)
        return HTTP_ERR_PROTO;          /* closed before the body was complete */
    return HTTP_OK;
}

int http_fetch(const char *url, http_sink_t sink, http_info_t *info)
{
    http_info_t local;
    char cur[URL_MAX];
    char loc[URL_MAX];
    url_t u;
    int  hop, i, r;

    if (!info)
        info = &local;
    info->redirects = 0;
    info->final_url[0] = 0;

    for (i = 0; url[i] && i < URL_MAX - 1; i++)
        cur[i] = url[i];
    cur[i] = 0;

    for (hop = 0; hop <= HTTP_MAX_REDIRECTS; hop++) {
        if (url_parse(cur, &u))
            return HTTP_ERR_REQUEST;
        url_format(&u, info->final_url, URL_MAX, 0);
        info->redirects = hop;

        r = fetch_once(&u, sink, info, loc, sizeof(loc));
        if (r != 1)
            return r;

        if (url_resolve(info->final_url, loc, cur, sizeof(cur)))
            return HTTP_ERR_REDIR;
    }
    return HTTP_ERR_REDIR;
}

/* "http://host[:port]/path", "https://host[:port]/path", or just "host[/path]"
   (plain HTTP). The path defaults to "/". */
int http_get_url(const char *url, http_sink_t sink, u32 *total)
{
    char host[128];
    char path[REQ_MAX - 128];
    int  use_tls = 0;
    u32  port = 80;
    int  i = 0, h = 0, p = 0;

    if (url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p') {
        if (url[4] == 's' && url[5] == ':' && url[6] == '/' && url[7] == '/') {
            use_tls = 1;
            port = 443;
            i = 8;
        } else if (url[4] == ':' && url[5] == '/' && url[6] == '/') {
            i = 7;
        }
    }

    while (url[i] && url[i] != ':' && url[i] != '/' && h < (int)sizeof(host) - 1)
        host[h++] = url[i++];
    host[h] = 0;
    if (!h)
        return HTTP_ERR_REQUEST;

    if (url[i] == ':') {
        port = 0;
        i++;
        while (url[i] >= '0' && url[i] <= '9' && port < 65535)
            port = port * 10 + (u32)(url[i++] - '0');
        if (!port || port > 65535)
            return HTTP_ERR_REQUEST;
    }

    if (url[i] == '/') {
        while (url[i] && p < (int)sizeof(path) - 1)
            path[p++] = url[i++];
    } else {
        path[p++] = '/';
    }
    path[p] = 0;

    return http_get_ex(host, (u16)port, path, use_tls, sink, total);
}
