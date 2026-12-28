#ifndef HTTP_FETCH_H
#define HTTP_FETCH_H

/*
 * http_fetch.h - HTTP/1.1 GET with redirects, chunked bodies and headers
 * YellowfinOS
 */

#include "http.h"                   /* http_sink_t, HTTP_* codes */
#include "url.h"

/* Not in http.h: add them there (with unused numbers) if you like. */
#ifndef HTTP_ERR_TLS
#define HTTP_ERR_TLS     -20        /* TLS handshake or certificate failure   */
#endif
#ifndef HTTP_ERR_REDIR
#define HTTP_ERR_REDIR   -21        /* too many redirects, or a bad Location  */
#endif
#ifndef HTTP_ERR_PROTO
#define HTTP_ERR_PROTO   -22        /* malformed or unsupported response      */
#endif

#define HTTP_MAX_REDIRECTS  5
#define HTTP_LENGTH_UNKNOWN 0xFFFFFFFFu

typedef struct {
    int  status;                    /* 200, 404, ... of the final response    */
    int  redirects;                 /* how many were followed                 */
    int  chunked;                   /* body came chunked (already decoded)    */
    u32  content_length;            /* HTTP_LENGTH_UNKNOWN if not given       */
    u32  body_bytes;                /* bytes handed to the sink               */
    char content_type[64];          /* lower case, without parameters         */
    char final_url[URL_MAX];        /* the URL that produced this response    */
} http_info_t;

/* Fetches url (http:// or https://), follows up to HTTP_MAX_REDIRECTS
   redirects and hands only the decoded BODY to sink, in pieces of at most 2 KB.
   info may be NULL. info->content_type is filled before the first sink call.
   Returns HTTP_OK (whatever the status code is) or an HTTP_ERR_* code. */
int http_fetch(const char *url, http_sink_t sink, http_info_t *info);

#endif
