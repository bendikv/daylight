#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { WEB_URL_SIZE = 384, WEB_MAX_BODY = 512 * 1024 };

/* User entry uses HTTPS by default. The resolver accepts HTTP(S) references
   against an absolute page URL. Both return a bounded absolute URL. */
bool web_url_enter(const char *text, char out[WEB_URL_SIZE]);
bool web_url_resolve(const char *base, const char *link, char out[WEB_URL_SIZE]);
bool web_url_valid(const char *url);

typedef enum {
    WEB_TLS_NONE, WEB_TLS_VERIFIED, WEB_TLS_CLOCK, WEB_TLS_EXPIRED,
    WEB_TLS_FUTURE, WEB_TLS_INVALID, WEB_TLS_UNAVAILABLE
} web_tls_result_t;
const char *web_tls_result_name(web_tls_result_t result);

typedef struct {
    void *ctx;
    /* The effective URL includes a fragment if the link specified one. */
    bool (*begin)(void *ctx, const char *url, bool html);
    bool (*chunk)(void *ctx, const char *bytes, size_t size);
    bool (*cancelled)(void *ctx);
    web_tls_result_t *tls_result; /* Optional diagnostic output. */
} web_sink_t;

/* Fetch one document on a worker. A refused chunk stops the response. */
bool web_fetch(const char *url, const web_sink_t *sink, char *error, size_t error_size);

typedef struct {
    void *ctx;
    bool (*begin)(void *ctx, size_t expected_bytes);
    bool (*chunk)(void *ctx, const char *bytes, size_t size);
    bool (*cancelled)(void *ctx);
} web_image_sink_t;

/* Fetch image bodies with the same TLS and redirect rules as pages.
   expected_bytes is zero when the server streams a body of unknown length. */
bool web_fetch_image(const char *url, const web_image_sink_t *sink, size_t max_bytes);

#ifdef __cplusplus
}
#endif
