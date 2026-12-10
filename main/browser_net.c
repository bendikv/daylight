#include "browser_net.h"
#include "lang.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "mbedtls/x509.h"
#include "tls_clock.h"
#include "wifi_service.h"
#else
#include <arpa/inet.h>
#endif

typedef struct {
    size_t scheme, authority;
    const char *path_end;
} url_parts_t;

static size_t scheme_length(const char *url)
{
    if (!strncasecmp(url, "https://", 8)) return 8;
    if (!strncasecmp(url, "http://", 7)) return 7;
    return 0;
}

static bool authority_valid(const char *host, size_t length)
{
    if (!length || length > 260) return false;
    const char *stop = host + length;
    const char *port;
    if (*host == '[') {
        const char *end = memchr(host, ']', length);
        char literal[46];
        struct in6_addr address;
        if (!end || end == host + 1 || (size_t)(end - host - 1) >= sizeof(literal)) return false;
        memcpy(literal, host + 1, (size_t)(end - host - 1));
        literal[end - host - 1] = 0;
        if (inet_pton(AF_INET6, literal, &address) != 1) return false;
        port = end + 1;
        if (port != stop && *port != ':') return false;
    } else {
        port = memchr(host, ':', length);
        if (!port) port = stop;
        const char *end = port;
        if (end > host && end[-1] == '.') --end;
        if (end == host || (size_t)(end - host) > 253) return false;
        unsigned label = 0;
        for (const char *p = host; p < end; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '.') {
                if (!label || p[-1] == '-') return false;
                label = 0;
            } else {
                if (!(c < 127 && (isalnum(c) || (c == '-' && label)))) return false;
                if (++label > 63) return false;
            }
        }
        if (!label || end[-1] == '-') return false;
    }
    if (port == stop) return true;
    if (++port == stop || stop - port > 5) return false;
    unsigned number = 0;
    for (; port < stop; ++port) {
        if (*port < '0' || *port > '9') return false;
        number = number * 10 + (unsigned)(*port - '0');
    }
    return number > 0 && number <= 65535;
}

static bool split_url(const char *url, url_parts_t *parts)
{
    size_t scheme = scheme_length(url);
    if (!scheme) return false;
    size_t authority = strcspn(url + scheme, "/?#");
    if (!authority_valid(url + scheme, authority)) return false;
    parts->scheme = scheme;
    parts->authority = scheme + authority;
    parts->path_end = url + parts->authority + strcspn(url + parts->authority, "?#");
    return true;
}

static bool append_text(char *out, size_t *used, const char *first, const char *last)
{
    static const char hex[] = "0123456789ABCDEF";
    while (first < last) {
        unsigned char c = (unsigned char)*first++;
        if (c < ' ' || c == 127 || strchr("\"<>\\^`{|}", c)) return false;
        if (c == '%') {
            if (last - first < 2 || !isxdigit((unsigned char)first[0]) || !isxdigit((unsigned char)first[1]))
                return false;
            if (*used + 3 >= WEB_URL_SIZE) return false;
            out[(*used)++] = '%';
            out[(*used)++] = (char)toupper((unsigned char)*first++);
            out[(*used)++] = (char)toupper((unsigned char)*first++);
        } else if (c == ' ' || c >= 128) {
            if (*used + 3 >= WEB_URL_SIZE) return false;
            out[(*used)++] = '%';
            out[(*used)++] = hex[c >> 4];
            out[(*used)++] = hex[c & 15];
        } else {
            if (*used + 1 >= WEB_URL_SIZE) return false;
            out[(*used)++] = (char)c;
        }
    }
    return true;
}

static bool slash(char *out, size_t *used)
{
    if (*used + 1 >= WEB_URL_SIZE) return false;
    out[(*used)++] = '/';
    return true;
}

static bool normalize_url(const char *url, char out[WEB_URL_SIZE])
{
    url_parts_t parts;
    if (!split_url(url, &parts)) return false;
    size_t used = parts.authority;
    for (size_t i = 0; i < used; ++i) out[i] = (char)tolower((unsigned char)url[i]);

    const char *at = url + parts.authority;
    while (at < parts.path_end) {
        const char *first = at + 1;
        const char *end = memchr(first, '/', (size_t)(parts.path_end - first));
        if (!end) end = parts.path_end;
        size_t n = (size_t)(end - first);
        bool parent = n == 2 && first[0] == '.' && first[1] == '.';
        bool current = n == 1 && first[0] == '.';
        if (parent) {
            while (used > parts.authority && out[used - 1] != '/') --used;
            if (used > parts.authority) --used;
        }
        if (parent || current) {
            if (end == parts.path_end && !slash(out, &used)) return false;
        } else if (!slash(out, &used) || !append_text(out, &used, first, end)) {
            return false;
        }
        at = end;
    }
    if (used == parts.authority && !slash(out, &used)) return false;
    if (!append_text(out, &used, parts.path_end, url + strlen(url))) return false;
    out[used] = 0;
    return true;
}

static bool trim(const char **text, size_t *length)
{
    if (!*text) return false;
    while (**text && strchr(" \t\r\n", **text)) ++*text;
    *length = strlen(*text);
    while (*length && strchr(" \t\r\n", (*text)[*length - 1])) --*length;
    return *length < WEB_URL_SIZE;
}

static bool join_url(const char *prefix, size_t lead, const char *text, size_t length, char out[WEB_URL_SIZE])
{
    if (lead + length >= WEB_URL_SIZE) return false;
    char url[WEB_URL_SIZE];
    memcpy(url, prefix, lead);
    memcpy(url + lead, text, length);
    url[lead + length] = 0;
    return normalize_url(url, out);
}

bool web_url_enter(const char *text, char out[WEB_URL_SIZE])
{
    size_t length;
    if (!trim(&text, &length) || !length) return false;
    if (scheme_length(text)) return join_url("", 0, text, length, out);
    if (text[0] == '/' && text[1] == '/') return join_url("https:", 6, text, length, out);
    return join_url("https://", 8, text, length, out);
}

bool web_url_valid(const char *url)
{
    char out[WEB_URL_SIZE];
    return url && strlen(url) < WEB_URL_SIZE && normalize_url(url, out);
}

bool web_url_resolve(const char *base, const char *link, char out[WEB_URL_SIZE])
{
    size_t length;
    if (!trim(&link, &length)) return false;
    if (scheme_length(link)) return join_url("", 0, link, length, out);
    url_parts_t parts;
    if (!base || !split_url(base, &parts)) return false;
    if (length >= 2 && link[0] == '/' && link[1] == '/')
        return join_url(base, parts.scheme - 2, link, length, out);
    size_t prefix;
    if (!length || link[0] == '#') {
        prefix = strcspn(base, "#");
    } else if (*link == '?') {
        prefix = (size_t)(parts.path_end - base);
    } else if (*link == '/') {
        prefix = parts.authority;
    } else {
        if (memchr(link, ':', strcspn(link, "/?#"))) return false; /* unsupported scheme */
        const char *dir = parts.path_end;
        while (dir > base + parts.authority && dir[-1] != '/') --dir;
        prefix = (size_t)(dir - base);
        if (prefix == parts.authority) {
            char root[WEB_URL_SIZE];
            if (prefix + 1 >= sizeof(root)) return false;
            memcpy(root, base, prefix);
            root[prefix++] = '/';
            return join_url(root, prefix, link, length, out);
        }
    }
    return join_url(base, prefix, link, length, out);
}

static bool stopped(const web_sink_t *sink)
{
    return sink->cancelled && sink->cancelled(sink->ctx);
}

static bool problem(char *error, size_t capacity, const char *message)
{
    if (capacity) snprintf(error, capacity, "%s", tr(message));
    return false;
}

const char *web_tls_result_name(web_tls_result_t result)
{
    static const char *const names[] = {
        "none", "verified", "clock", "expired", "future", "invalid", "unavailable",
    };
    return (unsigned)result < sizeof(names)/sizeof(*names) ? names[result] : "none";
}

static void report_tls(const web_sink_t *sink, web_tls_result_t result)
{
    if (sink && sink->tls_result) *sink->tls_result = result;
}

#ifdef ESP_PLATFORM
enum {
    BLOCK = 2048, REDIRECTS = 5, TIMEOUT_MS = 4500, DEADLINE_MS = 28000,
    IMAGE_TIMEOUT_MS = 4500, IMAGE_DEADLINE_MS = 16000
};

typedef enum { CONTENT_OTHER, CONTENT_HTML, CONTENT_TEXT, CONTENT_IMAGE, CONTENT_BINARY } content_t;

typedef struct {
    char location[WEB_URL_SIZE];
    content_t type;
    bool location_set, location_invalid, type_set, encoded;
} headers_t;

typedef struct {
    const web_sink_t *page;
    const web_image_sink_t *image;
    size_t limit;
} transfer_t;

static bool header_value(const char *text, const char *want, bool parameters)
{
    while (*text == ' ' || *text == '\t') ++text;
    size_t n = strlen(want);
    if (strncasecmp(text, want, n)) return false;
    text += n;
    while (*text == ' ' || *text == '\t') ++text;
    return !*text || (parameters && *text == ';');
}

static esp_err_t browser_header(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_HEADER || !event->header_key || !event->header_value) return ESP_OK;
    headers_t *headers = event->user_data;
    const char *value = event->header_value;
    if (!strcasecmp(event->header_key, "Location")) {
        size_t length = strlen(value);
        if (headers->location_set || length >= sizeof(headers->location)) headers->location_invalid = true;
        else memcpy(headers->location, value, length + 1);
        headers->location_set = true;
    } else if (!strcasecmp(event->header_key, "Content-Type")) {
        content_t type = CONTENT_OTHER;
        if (header_value(value, "text/html", true) || header_value(value, "application/xhtml+xml", true))
            type = CONTENT_HTML;
        else if (header_value(value, "text/plain", true) || header_value(value, "text/markdown", true))
            type = CONTENT_TEXT;
        else if (header_value(value, "image/jpeg", true) || header_value(value, "image/png", true) ||
                 header_value(value, "image/webp", true))
            type = CONTENT_IMAGE;
        else if (header_value(value, "application/octet-stream", true))
            type = CONTENT_BINARY;
        if (headers->type_set && headers->type != type) type = CONTENT_OTHER;
        headers->type_set = true;
        headers->type = type;
    } else if (!strcasecmp(event->header_key, "Content-Encoding")) {
        if (!header_value(value, "identity", false)) headers->encoded = true;
    }
    return ESP_OK;
}

static bool redirect_status(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static bool cancelled(const transfer_t *transfer)
{
    if (transfer->page) return stopped(transfer->page);
    const web_image_sink_t *sink = transfer->image;
    return sink->cancelled && sink->cancelled(sink->ctx);
}

static bool within_time(int64_t deadline, const transfer_t *transfer, char *error, size_t capacity)
{
    if (cancelled(transfer)) return problem(error, capacity, N_("Page loading stopped"));
    if (esp_timer_get_time() >= deadline) return problem(error, capacity, N_("The page timed out"));
    return true;
}

static bool open_page(esp_http_client_handle_t http, const web_sink_t *sink,
                      bool secure, char *error, size_t capacity)
{
    if (esp_http_client_open(http, 0) == ESP_OK) {
        if (secure) report_tls(sink, WEB_TLS_VERIFIED);
        return true;
    }
    if (!secure) return problem(error, capacity, N_("Could not connect to the page"));
    int code = 0, flags = 0;
    esp_http_client_get_and_clear_last_tls_error(http, &code, &flags);
    /* A fatal verifier error can return all bits set. Only report dates for
       a definite certificate verification failure with specific flags. */
    if (code == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && flags != -1) {
        if (flags & MBEDTLS_X509_BADCERT_EXPIRED) {
            report_tls(sink, WEB_TLS_EXPIRED);
            return problem(error, capacity, N_("The HTTPS certificate has expired"));
        }
        if (flags & MBEDTLS_X509_BADCERT_FUTURE) {
            report_tls(sink, WEB_TLS_FUTURE);
            return problem(error, capacity, N_("The HTTPS certificate is not valid yet"));
        }
        report_tls(sink, WEB_TLS_INVALID);
        return problem(error, capacity, N_("The HTTPS certificate could not be verified"));
    }
    report_tls(sink, WEB_TLS_UNAVAILABLE);
    return problem(error, capacity, N_("Could not connect to the page"));
}

static bool read_page(esp_http_client_handle_t http, char *block, const char *url, const headers_t *headers,
                      int64_t length, int64_t deadline, const transfer_t *transfer, char *error, size_t capacity)
{
    if (headers->encoded) return problem(error, capacity, N_("Unsupported page compression"));
    if (length > (int64_t)transfer->limit) return problem(error, capacity, N_("Page is too large"));
    void *ctx;
    bool (*chunk)(void *, const char *, size_t);
    if (transfer->image) {
        const web_image_sink_t *sink = transfer->image;
        /* Some CDNs omit Content-Type or report generic binary data. The
           image decoder still verifies every file signature itself. */
        if (headers->type_set && headers->type != CONTENT_IMAGE && headers->type != CONTENT_BINARY)
            return problem(error, capacity, "Unsupported image media type");
        if (!sink->begin(sink->ctx, (size_t)length)) return problem(error, capacity, "Image buffer unavailable");
        ctx = sink->ctx;
        chunk = sink->chunk;
    } else {
        const web_sink_t *sink = transfer->page;
        if (headers->type != CONTENT_HTML && headers->type != CONTENT_TEXT)
            return problem(error, capacity, N_("This page is not HTML or plain text"));
        if (!sink->begin(sink->ctx, url, headers->type == CONTENT_HTML))
            return problem(error, capacity, N_("Page loading stopped"));
        ctx = sink->ctx;
        chunk = sink->chunk;
    }
    size_t received = 0;
    while (within_time(deadline, transfer, error, capacity)) {
        int size = esp_http_client_read(http, block, BLOCK);
        if (size == -ESP_ERR_HTTP_EAGAIN) {
            if (!transfer->image) return problem(error, capacity, N_("The page timed out"));
            /* A short pause from the image host does not end the body. The
               same deadline and cancellation still bound stalled transfers. */
            vTaskDelay(1);
            continue;
        }
        if (size < 0 || (!size && !esp_http_client_is_complete_data_received(http)))
            return problem(error, capacity, N_("The page download was interrupted"));
        if (!size) return true;
        if ((size_t)size > transfer->limit - received)
            return problem(error, capacity, N_("Page is too large"));
        received += (size_t)size;
        if (!chunk(ctx, block, (size_t)size))
            return problem(error, capacity, N_("Page loading stopped"));
    }
    return false;
}

static bool transfer_url(const char *url, const transfer_t *transfer, char *error, size_t capacity)
{
    report_tls(transfer->page, WEB_TLS_NONE);
    char next[WEB_URL_SIZE];
    if (!url || strlen(url) >= WEB_URL_SIZE || !normalize_url(url, next))
        return problem(error, capacity, N_("Enter an HTTP or HTTPS address"));
    wf_state_t wifi;
    int8_t rssi;
    wf_glance(&wifi, &rssi);
    if (wifi != WF_READY) return problem(error, capacity, N_("Wi-Fi is not connected"));
    char *block = heap_caps_malloc(BLOCK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!block) block = malloc(BLOCK);
    if (!block) return problem(error, capacity, N_("No memory for the request"));
    bool done = false;
    int64_t deadline = esp_timer_get_time() + (transfer->image ? IMAGE_DEADLINE_MS : DEADLINE_MS) * INT64_C(1000);
    for (unsigned hop = 0; within_time(deadline, transfer, error, capacity); ++hop) {
        bool secure = scheme_length(next) == 8;
        if (secure && !(transfer->image ? tls_clock_ready() : tls_clock_wait())) {
            if (!cancelled(transfer)) {
                report_tls(transfer->page, WEB_TLS_CLOCK);
                problem(error, capacity, N_("Clock sync required for HTTPS"));
            }
            break;
        }
        if (!within_time(deadline, transfer, error, capacity)) break;
        char request[WEB_URL_SIZE];
        size_t length = strcspn(next, "#");
        memcpy(request, next, length);
        request[length] = 0;
        headers_t headers = {0};
        esp_http_client_config_t config = {
            .url = request,
            .method = HTTP_METHOD_GET,
            .timeout_ms = transfer->image ? IMAGE_TIMEOUT_MS : TIMEOUT_MS,
            .buffer_size = BLOCK,
            .buffer_size_tx = 1024,
            .disable_auto_redirect = true,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .event_handler = browser_header,
            .user_data = &headers,
            .user_agent = "Daylight/0.9",
        };
        esp_http_client_handle_t http = esp_http_client_init(&config);
        if (!http) {
            problem(error, capacity, N_("No memory for the request"));
            break;
        }
        bool redirect = false;
        const char *accept = transfer->image ? "image/webp,image/png,image/jpeg" :
                                              "text/html,application/xhtml+xml,text/plain,text/markdown";
        if (esp_http_client_set_header(http, "Accept", accept) != ESP_OK ||
            esp_http_client_set_header(http, "Accept-Encoding", "identity") != ESP_OK ||
            esp_http_client_set_header(http, "Connection", "close") != ESP_OK) {
            problem(error, capacity, N_("Could not connect to the page"));
        } else if (open_page(http, transfer->page, secure, error, capacity)) {
            int64_t length = esp_http_client_fetch_headers(http);
            int status = esp_http_client_get_status_code(http);
            if (!within_time(deadline, transfer, error, capacity)) {
                /* The job was cancelled while waiting for the server. */
            } else if (length == -ESP_ERR_HTTP_EAGAIN) {
                problem(error, capacity, N_("The page timed out"));
            } else if (length < 0) {
                problem(error, capacity, N_("Invalid HTTP response"));
            } else if (redirect_status(status)) {
                if (hop >= REDIRECTS) {
                    problem(error, capacity, N_("Too many page redirects"));
                } else if (!headers.location_set || headers.location_invalid ||
                           !web_url_resolve(next, headers.location, request) ||
                           (scheme_length(next) == 8 && scheme_length(request) != 8)) {
                    problem(error, capacity, N_("Page redirect refused"));
                } else {
                    strcpy(next, request);
                    redirect = true;
                }
            } else if (status == 200) {
                done = read_page(http, block, next, &headers, length, deadline, transfer, error, capacity);
            } else if (capacity) {
                snprintf(error, capacity, tr("Page returned HTTP %d"), status);
            }
        }
        esp_http_client_cleanup(http);
        if (!redirect) break;
    }
    free(block);
    return done;
}

bool web_fetch(const char *url, const web_sink_t *sink, char *error, size_t capacity)
{
    transfer_t transfer = {.page = sink, .limit = WEB_MAX_BODY};
    return transfer_url(url, &transfer, error, capacity);
}

bool web_fetch_image(const char *url, const web_image_sink_t *sink, size_t max_bytes)
{
    if (!max_bytes || max_bytes > WEB_MAX_BODY) return false;
    transfer_t transfer = {.image = sink, .limit = max_bytes};
    char error[128] = "No image response";
    bool ok = transfer_url(url, &transfer, error, sizeof(error));
    if (!ok && !cancelled(&transfer)) ESP_LOGW("daylight_image", "%s", error);
    return ok;
}
#else
#include "browser_image_fixture.inc"

static bool is_page(const char *url, const char *expected)
{
    size_t length = strcspn(url, "#");
    return length == strlen(expected) && !strncmp(url, expected, length);
}

bool web_fetch_image(const char *url, const web_image_sink_t *sink, size_t max_bytes)
{
    const unsigned char *bytes;
    size_t size;
    if (is_page(url, "https://daylight.test/browser-picture.png")) {
        bytes = fixture_png;
        size = sizeof(fixture_png);
    } else if (is_page(url, "https://daylight.test/browser-picture.jpg")) {
        bytes = fixture_jpeg;
        size = sizeof(fixture_jpeg);
    } else if (is_page(url, "https://daylight.test/browser-picture.webp")) {
        bytes = fixture_webp;
        size = sizeof(fixture_webp);
    } else {
        return false;
    }
    if (size > max_bytes || (sink->cancelled && sink->cancelled(sink->ctx)) || !sink->begin(sink->ctx, size))
        return false;
    for (size_t offset = 0; offset < size;) {
        size_t chunk = size - offset;
        if (chunk > 51) chunk = 51;
        if ((sink->cancelled && sink->cancelled(sink->ctx)) ||
            !sink->chunk(sink->ctx, (const char *)bytes + offset, chunk))
            return false;
        offset += chunk;
    }
    return true;
}

bool web_fetch(const char *url, const web_sink_t *sink, char *error, size_t capacity)
{
    report_tls(sink, WEB_TLS_NONE);
    static const char front[] =
        "<html><head><title>Daylight browser test</title></head><body>"
        "<h1>Daylight browser test</h1><p>Read and follow links using Daylight.</p>"
        "<p><a href=\"next\">Open a second page</a></p>"
        "<p><a href=\"#end\">Jump to the end</a></p>";
    static const char words[] =
        "<p>Daylight keeps the next lines ready as you scroll. "
        "This paragraph is part of an offline browser test.</p>";
    static const char next_page[] =
        "<html><head><title>Second browser page</title></head><body>"
        "<h1>Second browser page</h1><p>This link was opened.</p>"
        "<p><a href=\"/\">Back to the first page</a></p></body></html>";
    static const char images[] =
        "<html><head><title>Images browser test</title></head><body>"
        "<h1>Images browser test</h1>"
        "<img src=\"/browser-picture.png\" alt=\"PNG pattern\">"
        "<p>Text between the pictures.</p>"
        "<a href=\"next\"><img src=\"/browser-picture.jpg\" alt=\"JPEG pattern\"></a>"
        "<p>Text after the pictures.</p></body></html>";
    static const char webp[] =
        "<html><head><title>WebP browser test</title></head><body>"
        "<h1>WebP browser test</h1><img src=\"/browser-picture.webp\" alt=\"WebP pattern\">"
        "</body></html>";
    const char *data = NULL, *effective = url;
    bool html = true, scroll = false;
    if (is_page(url, "https://daylight.test/")) {
        data = front;
        scroll = true;
    } else if (is_page(url, "https://daylight.test/next")) {
        data = next_page;
    } else if (is_page(url, "https://daylight.test/redirect")) {
        data = next_page;
        effective = "https://daylight.test/next";
    } else if (is_page(url, "https://daylight.test/images")) {
        data = images;
    } else if (is_page(url, "https://daylight.test/webp")) {
        data = webp;
    } else if (is_page(url, "https://daylight.test/plain")) {
        data = "Plain text page\n\nThis is plain text.";
        html = false;
    }
    if (!data && !strncmp(url, "https://lite.duckduckgo.com/lite/?q=", sizeof("https://lite.duckduckgo.com/lite/?q=") - 1))
        data = "<html><head><title>Search results</title></head><body>"
               "<a href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fdaylight.test%2Fnext&amp;rut=demo\">"
               "Browser search result</a></body></html>";
    if (!data) return problem(error, capacity, N_("Use the CoreS3 to browse live sites"));
    if (stopped(sink) || !sink->begin(sink->ctx, effective, html) ||
        !sink->chunk(sink->ctx, data, strlen(data)))
        return problem(error, capacity, N_("Page loading stopped"));
    if (scroll) {
        for (unsigned i = 0; i < 15; ++i)
            if (stopped(sink) || !sink->chunk(sink->ctx, words, sizeof(words) - 1))
                return problem(error, capacity, N_("Page loading stopped"));
        static const char last[] = "<p id=\"end\">End of the browser test page.</p></body></html>";
        if (!sink->chunk(sink->ctx, last, sizeof(last) - 1))
            return problem(error, capacity, N_("Page loading stopped"));
    }
    return true;
}
#endif
