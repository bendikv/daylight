#pragma once

#include "browser_net.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BROWSER_ADDRESS_BAD,
    BROWSER_ADDRESS_URL,
    BROWSER_ADDRESS_SEARCH,
    BROWSER_ADDRESS_TOO_LONG
} browser_address_t;

/* Distinguish an address from search terms. Prefix with '?' to search forced
   terms such as dotted names that would otherwise be treated as addresses. */
browser_address_t browser_search_address(const char *input, char out[WEB_URL_SIZE]);

/* Resolve Lite search results to their HTTPS destinations.
   Resolve ordinary links against the page address. */
bool browser_search_link(const char *base, const char *link, char out[WEB_URL_SIZE]);

#ifdef __cplusplus
}
#endif
