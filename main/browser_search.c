#include "browser_search.h"
#include "files_store.h"

#include <string.h>
#include <strings.h>

static const char search_page[] = "https://lite.duckduckgo.com/lite/?";

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool looks_like_address(const char *text)
{
    static const char *const schemes[] = {
        "http:", "https:", "file:", "ftp:", "javascript:", "data:", "mailto:", "about:", "tel:",
    };
    for (size_t i = 0; i < sizeof(schemes) / sizeof(*schemes); ++i)
        if (!strncasecmp(text, schemes[i], strlen(schemes[i]))) return true;

    if (!*text) return false;
    if (text[0] == '/' || text[0] == '[') return true;
    size_t authority = strcspn(text, "/?# \t\r\n");
    const char *end = text + authority;
    const char *colon = memchr(text, ':', authority);
    const char *host_end = colon ? colon : end;
    if (space(*end)) return false;
    if (memchr(text, '@', authority)) return true; /* Never send pasted URL credentials as search terms. */
    if (memchr(text, '.', (size_t)(host_end - text))) return true;
    if (!colon && authority == sizeof("localhost") - 1 && !strncasecmp(text, "localhost", authority))
        return true;
    if (!colon) return authority && *end;
    if (end[0] == '/' && end[1] == '/') return true; /* Explicit scheme, validated by web_url_enter. */
    /* Keep existing local addresses with a port while allowing operators
       such as 'site:example.org' to remain search terms. */
    if (colon + 1 == end) return false;
    for (const char *at = colon + 1; at < end; ++at)
        if (*at < '0' || *at > '9') return false;
    return true;
}

static bool unreserved(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
}

browser_address_t browser_search_address(const char *input, char out[WEB_URL_SIZE])
{
    if (!input) return BROWSER_ADDRESS_BAD;
    while (space(*input)) ++input;
    bool force_query = *input == '?';
    if (force_query) {
        ++input;
        while (space(*input)) ++input;
    }
    size_t length = strlen(input);
    while (length && space(input[length - 1])) --length;
    if (!length) return BROWSER_ADDRESS_BAD;
    if (length >= WEB_URL_SIZE) return BROWSER_ADDRESS_TOO_LONG;

    char text[WEB_URL_SIZE];
    memcpy(text, input, length);
    text[length] = 0;
    if (!force_query && looks_like_address(text))
        return web_url_enter(text, out) ? BROWSER_ADDRESS_URL : BROWSER_ADDRESS_BAD;

    if (!files_utf8(text, length, true)) return BROWSER_ADDRESS_BAD;
    static const char hex[] = "0123456789ABCDEF";
    char url[WEB_URL_SIZE];
    memcpy(url, search_page, sizeof(search_page) - 1);
    size_t used = sizeof(search_page) - 1;
    memcpy(url + used, "q=", 2);
    used += 2;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c < 32 || c == 127) return BROWSER_ADDRESS_BAD;
        if (unreserved(c) || c == ' ') {
            if (used + 1 >= sizeof(url)) return BROWSER_ADDRESS_TOO_LONG;
            url[used++] = c == ' ' ? '+' : (char)c;
        } else {
            if (used + 3 >= sizeof(url)) return BROWSER_ADDRESS_TOO_LONG;
            url[used++] = '%';
            url[used++] = hex[c >> 4];
            url[used++] = hex[c & 15];
        }
    }
    url[used] = 0;
    memcpy(out, url, used + 1);
    return BROWSER_ADDRESS_SEARCH;
}

static const char *wrapper_query(const char *link)
{
    static const char *const prefixes[] = {
        "https://duckduckgo.com/l/?", "//duckduckgo.com/l/?",
        "https://lite.duckduckgo.com/l/?", "//lite.duckduckgo.com/l/?", "/l/?",
    };
    while (space(*link)) ++link;
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(*prefixes); ++i) {
        size_t n = strlen(prefixes[i]);
        if (!strncasecmp(link, prefixes[i], n)) return link + n;
    }
    return NULL;
}

static int hex_value(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool decode_destination(const char *query, char out[WEB_URL_SIZE])
{
    size_t length = 0;
    const char *value = NULL;
    while (*query && *query != '#') {
        size_t n = strcspn(query, "&#");
        if (n >= 5 && !strncmp(query, "uddg=", 5)) {
            if (value) return false;
            value = query + 5;
            length = n - 5;
        }
        query += n;
        if (*query == '&') ++query;
    }
    if (!length) return false;

    char url[WEB_URL_SIZE];
    size_t used = 0;
    for (size_t i = 0; i < length;) {
        unsigned char c = (unsigned char)value[i++];
        if (c == '%') {
            if (length - i < 2) return false;
            int hi = hex_value((unsigned char)value[i++]);
            int lo = hex_value((unsigned char)value[i++]);
            if (hi < 0 || lo < 0) return false;
            c = (unsigned char)((hi << 4) | lo);
        } else if (c == '+') c = ' ';
        if (c < 32 || c == 127 || used + 1 == sizeof(url)) return false;
        url[used++] = (char)c;
    }
    url[used] = 0;
    /* Preserve the transport's HTTPS-to-HTTP redirect refusal. */
    return !strncasecmp(url, "https://", 8) && web_url_enter(url, out);
}

bool browser_search_link(const char *base, const char *link, char out[WEB_URL_SIZE])
{
    if (base && link && !strncasecmp(base, search_page, sizeof(search_page) - 1)) {
        const char *query = wrapper_query(link);
        if (query) return decode_destination(query, out);
    }
    return web_url_resolve(base, link, out);
}
