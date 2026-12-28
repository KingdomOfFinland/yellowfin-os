#ifndef URL_H
#define URL_H

/*
 * url.h - URL parsing and resolving (http and https only)
 * YellowfinOS
 */

#include "e1000.h"                  /* u8, u16, u32 */

typedef struct {
    char scheme[8];                 /* "http" or "https" */
    char host[96];                  /* lower case */
    u16  port;                      /* explicit or the scheme's default */
    char path[384];                 /* path and query, dot segments removed */
    char frag[48];                  /* text after '#', without the '#' */
} url_t;

#define URL_MAX 512

/* Parses "http://host[:port]/path?query#frag". Returns 0, or -1 if it is not
   an absolute http(s) URL. */
int  url_parse(const char *s, url_t *u);

/* Writes scheme://host[:port]path (and #frag when with_frag) into out. */
void url_format(const url_t *u, char *out, int outsz, int with_frag);

/* Resolves ref (absolute, //host, /path, ?query, #frag or relative) against
   base. Returns 0 and an absolute URL in out, or -1 when ref is not an http(s)
   link (mailto:, javascript:, ...) or does not fit. */
int  url_resolve(const char *base, const char *ref, char *out, int outsz);

#endif
