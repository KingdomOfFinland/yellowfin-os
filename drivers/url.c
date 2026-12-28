/*
 * url.c - URL parsing and resolving
 * YellowfinOS
 */

#include "url.h"

static int is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static char lc(char c)      { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* Appends s to dst (capacity cap). Returns 0 when it did not fit. */
static int cat(char *dst, int cap, const char *s)
{
    int n = 0;

    while (dst[n])
        n++;
    while (*s) {
        if (n >= cap - 1) {
            dst[n] = 0;
            return 0;
        }
        dst[n++] = *s++;
    }
    dst[n] = 0;
    return 1;
}

/* Removes "." and ".." segments from the path part (before any '?'). */
static void normalize_path(char *p)
{
    char out[384];
    int  o = 0, i = 0;
    int  qpos = -1;
    int  trail = 0;                     /* last segment was "." or ".." */

    for (i = 0; p[i]; i++)
        if (p[i] == '?') {
            qpos = i;
            break;
        }

    i = 0;
    while (p[i] && i != qpos) {
        /* p[i] == '/' here */
        int j = i + 1;

        while (p[j] && p[j] != '/' && j != qpos)
            j++;

        if (j - i == 2 && p[i + 1] == '.') {
            /* "/." : skip */
            trail = (!p[j] || j == qpos);
        } else if (j - i == 3 && p[i + 1] == '.' && p[i + 2] == '.') {
            while (o > 0 && out[o - 1] != '/')
                o--;
            if (o > 0)
                o--;                    /* drop the parent's slash too */
            trail = (!p[j] || j == qpos);
        } else {
            int k;

            for (k = i; k < j && o < (int)sizeof(out) - 2; k++)
                out[o++] = p[k];
        }
        i = j;
        if (i == qpos)
            break;
    }

    if (o == 0 || (trail && out[o - 1] != '/'))
        out[o++] = '/';
    if (qpos >= 0) {
        int k = qpos;

        while (p[k] && o < (int)sizeof(out) - 1)
            out[o++] = p[k++];
    }
    out[o] = 0;

    for (i = 0; out[i]; i++)
        p[i] = out[i];
    p[i] = 0;
}

int url_parse(const char *s, url_t *u)
{
    int i = 0, k = 0, h = 0, a, aend, p = 0;
    u32 port = 0;

    while (s[i] == ' ')
        i++;

    for (k = 0; is_alpha(s[i + k]) && k < 7; k++)
        u->scheme[k] = lc(s[i + k]);
    u->scheme[k] = 0;

    if (!(s[i + k] == ':' && s[i + k + 1] == '/' && s[i + k + 2] == '/'))
        return -1;
    if (!streq(u->scheme, "http") && !streq(u->scheme, "https"))
        return -1;
    i += k + 3;

    a = i;
    while (s[i] && s[i] != '/' && s[i] != '?' && s[i] != '#')
        i++;
    aend = i;

    /* drop "user:pass@" */
    {
        int j;

        for (j = a; j < aend; j++)
            if (s[j] == '@')
                a = j + 1;
    }

    while (a < aend && s[a] != ':' && h < (int)sizeof(u->host) - 1)
        u->host[h++] = lc(s[a++]);
    u->host[h] = 0;
    if (h == 0)
        return -1;

    if (a < aend && s[a] == ':') {
        a++;
        while (a < aend && is_digit(s[a]) && port < 65535)
            port = port * 10 + (u32)(s[a++] - '0');
    }
    u->port = port ? (u16)port : (u->scheme[4] == 's' ? 443 : 80);

    if (s[i] != '/')
        u->path[p++] = '/';
    while (s[i] && s[i] != '#' && p < (int)sizeof(u->path) - 1)
        u->path[p++] = s[i++];
    u->path[p] = 0;
    normalize_path(u->path);

    u->frag[0] = 0;
    if (s[i] == '#') {
        int f = 0;

        i++;
        while (s[i] && f < (int)sizeof(u->frag) - 1)
            u->frag[f++] = s[i++];
        u->frag[f] = 0;
    }
    return 0;
}

static void put_u32(char *dst, int cap, u32 v)
{
    char t[12];
    int n = 0;

    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n) {
        char one[2];

        one[0] = t[--n];
        one[1] = 0;
        cat(dst, cap, one);
    }
}

void url_format(const url_t *u, char *out, int outsz, int with_frag)
{
    int dflt = (u->scheme[4] == 's') ? 443 : 80;

    out[0] = 0;
    cat(out, outsz, u->scheme);
    cat(out, outsz, "://");
    cat(out, outsz, u->host);
    if (u->port != dflt) {
        cat(out, outsz, ":");
        put_u32(out, outsz, u->port);
    }
    cat(out, outsz, u->path);
    if (with_frag && u->frag[0]) {
        cat(out, outsz, "#");
        cat(out, outsz, u->frag);
    }
}

int url_resolve(const char *base, const char *ref, char *out, int outsz)
{
    url_t b, r;
    char  raw[URL_MAX + 64];
    char  auth[128];
    char  tmp[URL_MAX];
    int   j, dflt;

    if (url_parse(base, &b))
        return -1;

    while (*ref == ' ')
        ref++;
    if (!*ref)
        return -1;

    /* Has a scheme? (letters, digits, + - . then ':') */
    for (j = 0; is_alpha(ref[j]) || is_digit(ref[j]) || ref[j] == '+' ||
                ref[j] == '-' || ref[j] == '.'; j++)
        ;
    if (j > 0 && ref[j] == ':' && is_alpha(ref[0])) {
        if (url_parse(ref, &r))
            return -1;                  /* mailto:, javascript:, ftp:, ... */
        url_format(&r, out, outsz, 1);
        return 0;
    }

    dflt = (b.scheme[4] == 's') ? 443 : 80;
    auth[0] = 0;
    cat(auth, sizeof(auth), b.scheme);
    cat(auth, sizeof(auth), "://");
    cat(auth, sizeof(auth), b.host);
    if (b.port != dflt) {
        cat(auth, sizeof(auth), ":");
        put_u32(auth, sizeof(auth), b.port);
    }

    raw[0] = 0;
    if (ref[0] == '/' && ref[1] == '/') {
        cat(raw, sizeof(raw), b.scheme);
        cat(raw, sizeof(raw), ":");
        cat(raw, sizeof(raw), ref);
    } else if (ref[0] == '#') {
        url_format(&b, tmp, sizeof(tmp), 0);
        cat(raw, sizeof(raw), tmp);
        cat(raw, sizeof(raw), ref);
    } else if (ref[0] == '/') {
        cat(raw, sizeof(raw), auth);
        cat(raw, sizeof(raw), ref);
    } else if (ref[0] == '?') {
        char path[sizeof(b.path)];
        int  n = 0;

        while (b.path[n] && b.path[n] != '?') {
            path[n] = b.path[n];
            n++;
        }
        path[n] = 0;
        cat(raw, sizeof(raw), auth);
        cat(raw, sizeof(raw), path);
        cat(raw, sizeof(raw), ref);
    } else {
        char dir[sizeof(b.path)];
        int  n = 0, last = 0;

        while (b.path[n] && b.path[n] != '?') {
            if (b.path[n] == '/')
                last = n;
            n++;
        }
        for (n = 0; n <= last; n++)
            dir[n] = b.path[n];
        dir[n] = 0;
        cat(raw, sizeof(raw), auth);
        cat(raw, sizeof(raw), dir);
        cat(raw, sizeof(raw), ref);
    }

    if (url_parse(raw, &r))
        return -1;
    url_format(&r, tmp, sizeof(tmp), 1);

    for (j = 0; tmp[j]; j++) {
        if (j >= outsz - 1)
            return -1;
        out[j] = tmp[j];
    }
    out[j] = 0;
    return 0;
}
