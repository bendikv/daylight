#include "browser_page.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum { ARENA_LIMIT = 96 * 1024, ARENA_START = 2048, TAG_MAX = 2048, ENTITY_MAX = 24,
       VIEWPORT_WIDTH = 320, IMAGE_WIDTH = 288 };
typedef struct { uint32_t text, href, src, fallback; browser_page_role_t role; } entry_t;
typedef struct { uint32_t name; uint16_t block; } anchor_t;
typedef struct { uint32_t code, minimum; unsigned left; } utf8_t;

struct browser_page {
    entry_t entries[BROWSER_PAGE_BLOCK_MAX];
    anchor_t anchors[BROWSER_PAGE_ANCHOR_MAX];
    char *arena, title[BROWSER_PAGE_TITLE_MAX + 1];
    size_t count, image_count, anchor_count, used, capacity, title_used;
    bool truncated, finished;

    char run[BROWSER_PAGE_TEXT_MAX + 1], link[BROWSER_PAGE_HREF_MAX + 1];
    char picture_src[BROWSER_PAGE_HREF_MAX + 1];
    char tag[TAG_MAX + 1], entity[ENTITY_MAX + 1];
    size_t run_used, last_space, tag_used, entity_used;
    browser_page_role_t role;
    utf8_t utf8;
    const char *raw;
    size_t raw_match;
    unsigned comment_dashes;
    unsigned char quote;
    bool raw_end, in_head, in_title, seen_title, pre, comment, comment_bang;
    bool in_tag, tag_long, after_equal, in_entity, in_picture, space, cr;
};

browser_page_t *browser_page_create(void)
{
#ifdef ESP_PLATFORM
    browser_page_t *page = heap_caps_calloc(1, sizeof(*page), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    browser_page_t *page = calloc(1, sizeof(*page));
#endif
    if (page) page->used = 1;
    return page;
}

void browser_page_free(browser_page_t *page)
{
    if (!page) return;
    free(page->arena);
    free(page);
}

size_t browser_page_allocated_bytes(const browser_page_t *page)
{
    return page ? sizeof(*page) + page->capacity : 0;
}

static bool reserve_arena(browser_page_t *page, size_t extra)
{
    if (extra > ARENA_LIMIT - page->used) return false;
    size_t needed = page->used + extra;
    if (needed <= page->capacity) return true;
    size_t capacity = page->capacity ? page->capacity : ARENA_START;
    while (capacity < needed)
        capacity = capacity <= ARENA_LIMIT / 2 ? capacity * 2 : ARENA_LIMIT;
#ifdef ESP_PLATFORM
    char *area = heap_caps_realloc(page->arena, capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    char *area = realloc(page->arena, capacity);
#endif
    if (!area) return false;
    area[0] = 0; /* Offset zero marks an absent string. */
    page->arena = area;
    page->capacity = capacity;
    return true;
}

/* Appends may copy text already in this document. Preserve that source by
   offset in case reserving more room moves the arena. */
static size_t arena_offset(const browser_page_t *page, const char *text)
{
    if (!text || !page->arena) return 0;
    uintptr_t address = (uintptr_t)text, base = (uintptr_t)page->arena;
    return address >= base && address - base < page->used ? address - base : 0;
}

const char *browser_page_title(const browser_page_t *page) { return page->title; }
size_t browser_page_count(const browser_page_t *page) { return page->count; }
size_t browser_page_image_count(const browser_page_t *page) { return page->image_count; }
bool browser_page_truncated(const browser_page_t *page) { return page->truncated; }
void browser_page_mark_truncated(browser_page_t *page) { page->truncated = true; }

bool browser_page_block(const browser_page_t *page, size_t index, browser_page_block_t *out)
{
    if (!out || index >= page->count) return false;
    const entry_t *entry = &page->entries[index];
    *out = (browser_page_block_t){
        .text = page->arena + entry->text,
        .href = entry->href ? page->arena + entry->href : NULL,
        .role = entry->role,
        .src = entry->src ? page->arena + entry->src : NULL,
        .src_fallback = entry->fallback ? page->arena + entry->fallback : NULL,
    };
    return true;
}

static bool white(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static bool alpha(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool digit(unsigned char c) { return c >= '0' && c <= '9'; }
static unsigned char lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

static bool same(const char *str, size_t length, const char *word)
{
    for (size_t i = 0; i < length; ++i)
        if (!word[i] || lower((unsigned char)str[i]) != (unsigned char)word[i]) return false;
    return word[length] == 0;
}

static bool any(const char *name, size_t n, const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (same(name, n, words[i])) return true;
    return false;
}

/* Replace invalid encodings and keep the offending non-continuation byte for
   the next iteration. UTF-8 runs may straddle network chunks. */
typedef enum { MORE, CODE, BAD, AGAIN } scan_t;
static scan_t utf8_byte(utf8_t *state, unsigned char c, uint32_t *out)
{
    if (state->left) {
        if ((c & 0xc0) != 0x80) {
            state->left = 0;
            *out = '?';
            return AGAIN;
        }
        state->code = (state->code << 6) | (c & 0x3f);
        if (--state->left) return MORE;
        uint32_t code = state->code;
        bool invalid = code < state->minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff);
        *out = invalid ? '?' : code;
        return invalid ? BAD : CODE;
    }
    if (c < 0x80) {
        *out = c;
        return CODE;
    }
    if (c >= 0xc2 && c <= 0xdf) {
        *state = (utf8_t){c & 0x1f, 0x80, 1};
    } else if (c >= 0xe0 && c <= 0xef) {
        *state = (utf8_t){c & 0x0f, 0x800, 2};
    } else if (c >= 0xf0 && c <= 0xf4) {
        *state = (utf8_t){c & 7, 0x10000, 3};
    } else {
        *out = '?';
        return BAD;
    }
    return MORE;
}

static size_t encode(uint32_t code, char out[4])
{
    if (code < 0x80) {
        out[0] = (char)code;
        return 1;
    }
    if (code < 0x800) {
        out[0] = (char)(0xc0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = (char)(0xe0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
        out[2] = (char)(0x80 | (code & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (code >> 18));
    out[1] = (char)(0x80 | ((code >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3f));
    out[3] = (char)(0x80 | (code & 0x3f));
    return 4;
}

static bool hidden_code(uint32_t code)
{
    return (code < 0x20 && !white((unsigned char)code)) || (code >= 0x7f && code <= 0x9f) ||
           (code >= 0x200b && code <= 0x200f) || (code >= 0x202a && code <= 0x202e) ||
           (code >= 0x2066 && code <= 0x2069) || code == 0xfeff;
}

static bool url_control(uint32_t code)
{
    return hidden_code(code) || (code < 128 && code != ' ' && white((unsigned char)code));
}

static bool valid_url_text(const char *text)
{
    utf8_t utf8 = {0};
    for (const unsigned char *s = (const unsigned char *)text; *s; ++s) {
        uint32_t code;
        scan_t scanned = utf8_byte(&utf8, *s, &code);
        if (scanned == AGAIN || scanned == BAD || (scanned == CODE && url_control(code))) return false;
    }
    return !utf8.left;
}

static const anchor_t *find_anchor(const browser_page_t *page, const char *name)
{
    for (size_t i = 0; i < page->anchor_count; ++i)
        if (!strcmp(page->arena + page->anchors[i].name, name)) return &page->anchors[i];
    return NULL;
}

static bool store_anchor(browser_page_t *page, const char *name, size_t block)
{
    size_t n = strlen(name);
    if (!n || n > BROWSER_PAGE_ANCHOR_NAME_MAX || page->anchor_count == BROWSER_PAGE_ANCHOR_MAX ||
        n + 1 > ARENA_LIMIT - page->used || !valid_url_text(name) || find_anchor(page, name)) return false;
    size_t source = arena_offset(page, name);
    if (!reserve_arena(page, n + 1)) return false;
    if (source) name = page->arena + source;
    page->anchors[page->anchor_count++] = (anchor_t){.name = page->used, .block = block};
    memcpy(page->arena + page->used, name, n + 1);
    page->used += n + 1;
    return true;
}

static int hex_digit(unsigned char c)
{
    c = lower(c);
    if (digit(c)) return c - '0';
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool browser_page_anchor(const browser_page_t *page, const char *fragment, size_t *block)
{
    if (!fragment || !block || !page->count) return false;
    if (*fragment == '#') ++fragment;
    char name[BROWSER_PAGE_ANCHOR_NAME_MAX + 1];
    size_t n = 0;
    for (const unsigned char *at = (const unsigned char *)fragment; *at; ++at) {
        unsigned char c = *at;
        if (c == '%' && at[1] && at[2]) {
            int high = hex_digit(at[1]), low = hex_digit(at[2]);
            if (high >= 0 && low >= 0) {
                c = (unsigned char)(high * 16 + low);
                at += 2;
            }
        }
        if (!c || n == BROWSER_PAGE_ANCHOR_NAME_MAX) return false;
        name[n++] = (char)c;
    }
    name[n] = 0;
    const anchor_t *anchor = find_anchor(page, name);
    if (anchor) *block = anchor->block;
    else if (!n || same(name, n, "top")) *block = 0;
    else return false;
    return true;
}

size_t browser_page_anchor_count(const browser_page_t *page) { return page->anchor_count; }

bool browser_page_anchor_at(const browser_page_t *page, size_t index, const char **name, size_t *block)
{
    if (index >= page->anchor_count || !name || !block) return false;
    *name = page->arena + page->anchors[index].name;
    *block = page->anchors[index].block;
    return *block < page->count;
}

bool browser_page_add_anchor(browser_page_t *page, const char *name, size_t block)
{
    return name && block < page->count && store_anchor(page, name, block);
}

static bool entity_code(const char *name, size_t n, uint32_t *out)
{
    if (n && name[0] == '#') {
        unsigned base = 10;
        size_t start = 1;
        if (start < n && lower((unsigned char)name[start]) == 'x') {
            base = 16;
            ++start;
        }
        uint32_t code = 0;
        if (start == n) return false;
        for (size_t i = start; i < n; ++i) {
            unsigned d = (unsigned)hex_digit((unsigned char)name[i]);
            if (d >= base) return false;
            if (code <= 0x10ffff) code = code * base + d;
        }
        *out = code && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff) ? code : '?';
        return true;
    }
    static const struct { const char *name; uint32_t code; } named[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xa0},
        {"copy", 0xa9}, {"reg", 0xae}, {"trade", 0x2122}, {"ndash", 0x2013}, {"mdash", 0x2014},
        {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201c}, {"rdquo", 0x201d},
        {"hellip", 0x2026}, {"bull", 0x2022}, {"middot", 0xb7}, {"euro", 0x20ac},
        {"pound", 0xa3}, {"cent", 0xa2}, {"yen", 0xa5}, {"laquo", 0xab}, {"raquo", 0xbb},
        {"deg", 0xb0}, {"times", 0xd7}, {"divide", 0xf7}, {"shy", 0xad}
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i) {
        if (!same(name, n, named[i].name)) continue;
        *out = named[i].code;
        return true;
    }
    return false;
}

static uint32_t stash_url(browser_page_t *page, const char *url, size_t length)
{
    if (!length) return 0;
    uint32_t at = page->used;
    memcpy(page->arena + at, url, length);
    page->used += length;
    return at;
}

static bool stash(browser_page_t *page, browser_page_role_t role, const char *text, size_t n,
                  const char *href, const char *src, const char *fallback)
{
    if (!n && !src) return true;
    size_t href_bytes = href ? strlen(href) + 1 : 0;
    size_t src_bytes = src ? strlen(src) + 1 : 0;
    size_t needed = n + 1 + href_bytes + src_bytes;
    if (page->count == BROWSER_PAGE_BLOCK_MAX || needed > ARENA_LIMIT - page->used) {
        page->truncated = true;
        return false;
    }
    /* An optional fallback should never crowd out the selected photo. */
    size_t fallback_bytes = fallback ? strlen(fallback) + 1 : 0;
    if (fallback_bytes > ARENA_LIMIT - page->used - needed) fallback_bytes = 0;
    size_t text_at = arena_offset(page, text), href_at = arena_offset(page, href);
    size_t src_at = arena_offset(page, src), fallback_at = arena_offset(page, fallback);
    if (!reserve_arena(page, needed + fallback_bytes)) {
        if (!fallback_bytes || !reserve_arena(page, needed)) {
            page->truncated = true;
            return false;
        }
        fallback_bytes = 0;
    }
    if (text_at) text = page->arena + text_at;
    if (href_at) href = page->arena + href_at;
    if (src_at) src = page->arena + src_at;
    if (fallback_at) fallback = page->arena + fallback_at;
    entry_t *entry = &page->entries[page->count++];
    *entry = (entry_t){.text = page->used, .role = role};
    memcpy(page->arena + page->used, text, n);
    page->used += n;
    page->arena[page->used++] = 0;
    entry->href = stash_url(page, href, href_bytes);
    entry->src = stash_url(page, src, src_bytes);
    entry->fallback = stash_url(page, fallback, fallback_bytes);
    if (src) ++page->image_count;
    return true;
}

/* URLs are required to be UTF-8, with no embedded control characters.
   Schemes other than HTTP(S) cannot become tappable links. */
static bool valid_href(const char *href)
{
    if (!href || !*href || strlen(href) > BROWSER_PAGE_HREF_MAX || !valid_url_text(href)) return false;
    size_t prefix = strcspn(href, ":/?#");
    return href[prefix] != ':' || same(href, prefix, "http") || same(href, prefix, "https");
}

static size_t clean(const char *from, char *out, size_t capacity, bool pre)
{
    utf8_t utf8 = {0};
    size_t used = 0;
    for (const unsigned char *at = (const unsigned char *)from; *at;) {
        uint32_t code;
        scan_t step = utf8_byte(&utf8, *at, &code);
        if (step != AGAIN) ++at;
        if (step == MORE || hidden_code(code)) continue;
        if (code < 128 && white((unsigned char)code) && (!pre || code != '\n')) code = ' ';
        char enc[4];
        size_t bytes = encode(code, enc);
        if (bytes >= capacity - used) break;
        memcpy(out + used, enc, bytes);
        used += bytes;
    }
    if (utf8.left && capacity - used > 1) out[used++] = '?';
    out[used] = 0;
    return used;
}

bool browser_page_append(browser_page_t *page, browser_page_role_t role, const char *text, const char *href)
{
    if (!text || strlen(text) > BROWSER_PAGE_TEXT_MAX || role < BROWSER_PAGE_BODY || role > BROWSER_PAGE_LINK) return false;
    if (role == BROWSER_PAGE_LINK && !valid_href(href)) return false;
    size_t n = clean(text, page->run, sizeof(page->run), role == BROWSER_PAGE_PREFORMATTED);
    return stash(page, role, page->run, n, role == BROWSER_PAGE_LINK ? href : NULL, NULL, NULL);
}

static bool append_image(browser_page_t *page, const char *alt, const char *src, const char *href,
                         const char *fallback)
{
    if (page->image_count >= BROWSER_PAGE_IMAGE_MAX || !valid_href(src) || *src == '#' ||
        (href && !valid_href(href))) return false;
    char label[BROWSER_PAGE_ALT_MAX + 1];
    size_t length = clean(alt ? alt : "", label, sizeof(label), false);
    return stash(page, BROWSER_PAGE_IMAGE, label, length, href, src, fallback);
}

bool browser_page_append_image(browser_page_t *page, const char *alt, const char *src, const char *href)
{
    return append_image(page, alt, src, href, NULL);
}

void browser_page_set_title(browser_page_t *page, const char *title)
{
    page->title_used = clean(title ? title : "", page->title, sizeof(page->title), false);
}

static void emit_run(browser_page_t *page, size_t count)
{
    while (!page->pre && count && page->run[count - 1] == ' ') --count;
    const char *href = page->link[0] ? page->link : NULL;
    stash(page, href ? BROWSER_PAGE_LINK : page->role, page->run, count, href, NULL, NULL);
}

static void line_break(browser_page_t *page)
{
    emit_run(page, page->run_used);
    page->run_used = page->last_space = 0;
    page->space = false;
}

static void append_byte_run(browser_page_t *page, const char *text, size_t n)
{
    if (n > BROWSER_PAGE_TEXT_MAX - page->run_used) {
        if (!page->pre && page->last_space > BROWSER_PAGE_TEXT_MAX / 2) {
            /* Keep the next word intact if the line can be cut near the end. */
            emit_run(page, page->last_space);
            size_t after = page->last_space + 1;
            page->run_used -= after;
            memmove(page->run, page->run + after, page->run_used);
            page->last_space = 0;
        } else {
            line_break(page);
        }
    }
    if (page->truncated || (!page->pre && !page->run_used && n == 1 && *text == ' ')) return;
    if (n == 1 && *text == ' ') page->last_space = page->run_used;
    memcpy(page->run + page->run_used, text, n);
    page->run_used += n;
}

static void add_code(browser_page_t *page, uint32_t code)
{
    if (hidden_code(code) || code == 0xad) return;
    if (page->in_head && !page->in_title) {
        if (code < 128 && white((unsigned char)code)) return;
        page->in_head = false; /* Body text can follow an omitted </head>. */
    }
    bool pre = page->pre && !page->in_title;
    if (code == '\r') {
        page->cr = true;
        code = '\n';
    } else {
        bool crlf = page->cr && code == '\n';
        page->cr = false;
        if (crlf) return;
    }

    if (!pre && ((code < 128 && white((unsigned char)code)) || code == 0xa0)) {
        page->space = true;
        return;
    }
    if (pre && code == '\f') code = ' ';
    char bytes[4];
    size_t n = encode(code, bytes);
    if (page->in_title) {
        bool have_space = page->space && page->title_used;
        if (n + have_space <= BROWSER_PAGE_TITLE_MAX - page->title_used) {
            if (have_space) page->title[page->title_used++] = ' ';
            memcpy(page->title + page->title_used, bytes, n);
            page->title_used += n;
            page->title[page->title_used] = 0;
        }
    } else if (pre && code == '\t') {
        append_byte_run(page, "    ", 4);
    } else {
        if (page->space && page->run_used) append_byte_run(page, " ", 1);
        append_byte_run(page, bytes, n);
    }
    page->space = false;
}

static void process_text_byte(browser_page_t *page, unsigned char c)
{
    uint32_t code;
    scan_t step = utf8_byte(&page->utf8, c, &code);
    if (step == MORE) return;
    add_code(page, code);
    if (step == AGAIN) process_text_byte(page, c);
}

static void literal_entity(browser_page_t *page)
{
    add_code(page, '&');
    for (size_t i = 0; i < page->entity_used; ++i) add_code(page, (unsigned char)page->entity[i]);
    page->in_entity = false;
}

/* Decode an attribute's entities outside the body tokenizer. The source span
   need not be nul-terminated and the whole decoded value must fit. */
static bool attr_decode(const char *at, size_t length, char *out, size_t capacity)
{
    size_t used = 0;
    for (size_t i = 0; i < length;) {
        char run[4] = {at[i]};
        size_t n = 1;
        if (at[i] == '&') {
            size_t end = i + 1;
            while (end < length && end - i <= ENTITY_MAX && (alpha((unsigned char)at[end]) ||
                   digit((unsigned char)at[end]) || at[end] == '#')) ++end;
            uint32_t code;
            if (end < length && at[end] == ';' && entity_code(at + i + 1, end - i - 1, &code)) {
                if (url_control(code)) return false;
                n = encode(code, run);
                i = end;
            }
        }
        if (n >= capacity - used) return false;
        memcpy(out + used, run, n);
        used += n;
        ++i;
    }
    out[used] = 0;
    return true;
}

static const char *attribute(const char *at, const char *wanted, size_t *value_size)
{
    while (*at) {
        while (white((unsigned char)*at) || *at == '/') ++at;
        const char *name = at;
        while (*at && !white((unsigned char)*at) && *at != '=' && *at != '/') ++at;
        size_t length = (size_t)(at - name);
        while (white((unsigned char)*at)) ++at;
        if (*at != '=') continue;
        ++at;
        while (white((unsigned char)*at)) ++at;
        char quote = (*at == '\'' || *at == '"') ? *at++ : 0;
        const char *value = at;
        while (*at && (quote ? *at != quote : !white((unsigned char)*at))) ++at;
        if (same(name, length, wanted)) {
            *value_size = (size_t)(at - value);
            return value;
        }
        if (*at && quote) ++at;
    }
    return NULL;
}

static bool attr_url(const char *at, const char *key, char out[BROWSER_PAGE_HREF_MAX + 1])
{
    size_t n;
    const char *value = attribute(at, key, &n);
    if (!value) return false;
    while (n && white((unsigned char)value[0])) { ++value; --n; }
    while (n && white((unsigned char)value[n - 1])) --n;
    return attr_decode(value, n, out, BROWSER_PAGE_HREF_MAX + 1) && valid_href(out);
}

static bool image_url(const char *url)
{
    if (!valid_href(url) || *url == '#') return false;
    const char *end = url + strcspn(url, "?#"), *extension = end;
    while (extension > url && extension[-1] != '/' && extension[-1] != '.') --extension;
    if (extension == url || extension[-1] != '.') return true;
    /* Leave extensionless CDN paths to HTTP content-type checking. */
    static const char *const unavailable[] = {"svg", "svgz", "avif", "gif", "bmp", "heic", "heif", "tif", "tiff"};
    return !any(extension, (size_t)(end - extension), unavailable, sizeof(unavailable) / sizeof(*unavailable));
}

static unsigned number(const char **at, const char *end)
{
    unsigned n = 0;
    while (*at < end && digit((unsigned char)**at)) {
        if (n < 10000) n = n * 10 + (unsigned)(**at - '0');
        ++*at;
    }
    return n;
}

static unsigned source_width(const char *at, const char *end)
{
    if (at == end) return IMAGE_WIDTH;
    unsigned value = number(&at, end);
    if (end - at == 1 && *at == 'w') return value;
    unsigned fraction = 0, divisor = 1;
    if (at < end && *at == '.') {
        ++at;
        while (at < end && digit((unsigned char)*at)) {
            if (divisor < 1000) {
                fraction = fraction * 10 + (unsigned)(*at - '0');
                divisor *= 10;
            }
            ++at;
        }
    }
    if (end - at != 1 || *at != 'x') return 0;
    return value * IMAGE_WIDTH + fraction * IMAGE_WIDTH / divisor;
}

/* Prefer the smallest suitable image for the display, or the largest below
   that size. Density descriptors are compared at one physical pixel per CSS pixel. */
static bool source_set(const char *attrs, const char *key, char out[BROWSER_PAGE_HREF_MAX + 1])
{
    size_t length = 0;
    const char *at = attribute(attrs, key, &length);
    if (!at || !length) return false;
    const char *end = at + length;
    unsigned best = 0;
    while (at < end) {
        while (at < end && (white((unsigned char)*at) || *at == ',')) ++at;
        const char *url = at;
        while (at < end && !white((unsigned char)*at)) ++at;
        const char *url_end = at;
        while (url_end > url && url_end[-1] == ',') --url_end;
        unsigned width = IMAGE_WIDTH;
        if (url_end == at) {
            while (at < end && white((unsigned char)*at)) ++at;
            const char *descriptor = at;
            while (at < end && *at != ',') ++at;
            const char *descriptor_end = at;
            while (descriptor_end > descriptor && white((unsigned char)descriptor_end[-1])) --descriptor_end;
            width = source_width(descriptor, descriptor_end);
        }
        if (!width || (best >= IMAGE_WIDTH ? width < IMAGE_WIDTH || width >= best : width <= best)) continue;
        char candidate[BROWSER_PAGE_HREF_MAX + 1];
        if (!attr_decode(url, (size_t)(url_end - url), candidate, sizeof(candidate)) || !image_url(candidate)) continue;
        memcpy(out, candidate, strlen(candidate) + 1);
        best = width;
    }
    return best != 0;
}

static bool matches_screen(const char *media, size_t length)
{
    if (!media || !length) return true;
    const char *end = media + length;
    while (media < end && white((unsigned char)*media)) ++media;
    while (end > media && white((unsigned char)end[-1])) --end;
    if (media == end || same(media, (size_t)(end - media), "all") || same(media, (size_t)(end - media), "screen")) return true;
    /* Recognize simple width rules. Unknown CSS queries use the img fallback. */
    const size_t prefix = sizeof("(min-width:") - 1;
    if ((size_t)(end - media) <= prefix) return false;
    bool minimum = same(media, prefix, "(min-width:");
    if (!minimum && !same(media, prefix, "(max-width:")) return false;
    const char *at = media + prefix;
    while (at < end && white((unsigned char)*at)) ++at;
    unsigned width = number(&at, end);
    return width && same(at, (size_t)(end - at), "px)") &&
           (minimum ? VIEWPORT_WIDTH >= width : VIEWPORT_WIDTH <= width);
}

static void select_picture_source(browser_page_t *page, const char *attrs)
{
    if (page->picture_src[0]) return;
    size_t n = 0;
    const char *type = attribute(attrs, "type", &n);
    static const char *const supported[] = {"image/jpeg", "image/png", "image/webp"};
    if (type && n && !any(type, n, supported, sizeof(supported) / sizeof(*supported))) return;
    const char *media = attribute(attrs, "media", &n);
    if (matches_screen(media, n)) source_set(attrs, "srcset", page->picture_src);
}

static void attr_anchor(browser_page_t *page, const char *attrs, const char *key, size_t block)
{
    size_t n;
    char name[BROWSER_PAGE_ANCHOR_NAME_MAX + 1];
    const char *value = attribute(attrs, key, &n);
    if (value && attr_decode(value, n, name, sizeof(name))) store_anchor(page, name, block);
}

static bool pixel_dimension(const char *attrs, const char *key)
{
    size_t n = 0;
    const char *value = attribute(attrs, key, &n);
    return value && n == 1 && *value == '1';
}

static void add_image(browser_page_t *page, const char *attrs)
{
    size_t n;
    char label[BROWSER_PAGE_ALT_MAX + 1], src[BROWSER_PAGE_HREF_MAX + 1], original[BROWSER_PAGE_HREF_MAX + 1];
    const char *alt = attribute(attrs, "alt", &n);
    if (!alt || !attr_decode(alt, n, label, sizeof(label))) label[0] = 0;
    const char *picture = page->in_picture && page->picture_src[0] ? page->picture_src : NULL;
    page->in_picture = false;
    if (!label[0] && !page->link[0] && pixel_dimension(attrs, "width") && pixel_dimension(attrs, "height")) return;
    bool has_url = attr_url(attrs, "src", original);
    bool have_original = has_url && image_url(original);
    bool have_source = picture || source_set(attrs, "srcset", src) || source_set(attrs, "data-srcset", src) ||
                       (attr_url(attrs, "data-src", src) && image_url(src));
    const char *selected = picture ? picture : have_source ? src : have_original ? original : NULL;
    const char *fallback = selected && have_original && strcmp(selected, original) ? original : NULL;
    if (selected && page->image_count < BROWSER_PAGE_IMAGE_MAX) {
        line_break(page);
        if (!page->truncated)
            append_image(page, label, selected, page->link[0] ? page->link : NULL, fallback);
        return;
    }
    /* Keep descriptions of unsupported images and preserve image-only links. */
    bool label_link = page->link[0] && !page->run_used;
    bool label_text = !page->link[0] && has_url && !selected;
    if (label[0] && (label_text || label_link)) {
        if (!page->link[0]) line_break(page);
        for (const unsigned char *s = (const unsigned char *)label; *s; ++s)
            process_text_byte(page, *s);
        if (page->link[0]) page->space = true;
        else line_break(page);
    }
}

static void finish_tag(browser_page_t *page)
{
    static const char *const skipped[] = {
        "script", "style", "svg", "iframe", "object", "video", "audio", "canvas",
        "template", "textarea", "select", "button", "datalist"
    };
    static const char *const sections[] = {
        "article", "aside", "blockquote", "caption", "dd", "details", "div", "dl", "dt", "figcaption",
        "figure", "footer", "header", "main", "nav", "ol", "p", "section", "summary", "table", "tr", "ul"
    };
    static const char *const head_elements[] = {"html", "head", "base", "link", "meta", "noscript"};
    page->tag[page->tag_used] = 0;
    const char *name = page->tag;
    bool closing = *name == '/';
    if (closing) ++name;
    const char *end = name;
    while (alpha((unsigned char)*end) || digit((unsigned char)*end) || *end == ':' || *end == '-') ++end;
    size_t n = (size_t)(end - name);
    if (!n) return;

    if (same(name, n, "title")) {
        if (closing) {
            page->in_title = false;
            page->space = false;
        } else if (!page->seen_title) {
            page->seen_title = page->in_title = true;
            page->space = false;
        }
        return;
    }
    if (page->in_title) return;
    if (same(name, n, "head")) page->in_head = !closing;
    if (same(name, n, "body")) page->in_head = false;
    if (!closing) {
        for (size_t i = 0; i < sizeof(skipped) / sizeof(*skipped); ++i) {
            if (!same(name, n, skipped[i])) continue;
            page->raw = skipped[i];
            page->raw_match = 0;
            return;
        }
    }
    if (page->in_head) {
        if (closing || any(name, n, head_elements, sizeof(head_elements) / sizeof(*head_elements))) return;
        page->in_head = false;
    }
    bool link = same(name, n, "a");
    if (link) {
        if (closing) {
            if (page->link[0]) line_break(page);
            page->link[0] = 0;
        } else {
            /* Leave text for unsupported link schemes in the current paragraph. */
            if (page->link[0]) line_break(page);
            if (page->tag_long || !attr_url(end, "href", page->link)) page->link[0] = 0;
            if (page->link[0]) {
                /* The part before the opening anchor belongs to the paragraph. */
                stash(page, page->role, page->run, page->run_used, NULL, NULL, NULL);
                page->run_used = page->last_space = 0;
                page->space = false;
            }
        }
    } else if (same(name, n, "picture")) {
        page->in_picture = !closing;
        page->picture_src[0] = 0;
    } else if (!closing && !page->tag_long && page->in_picture && same(name, n, "source")) {
        select_picture_source(page, end);
    } else if (!closing && !page->tag_long && same(name, n, "img")) {
        /* An image's id refers to the image, even after pending prose is emitted. */
        size_t before = page->count;
        add_image(page, end);
        if (page->count > before && page->entries[page->count - 1].role == BROWSER_PAGE_IMAGE) {
            attr_anchor(page, end, "id", page->count - 1);
            return;
        }
    } else if (same(name, n, "pre")) {
        line_break(page);
        page->pre = !closing;
        page->role = closing ? BROWSER_PAGE_BODY : BROWSER_PAGE_PREFORMATTED;
    } else if (same(name, n, "br") || same(name, n, "hr")) {
        if (page->pre && same(name, n, "br")) add_code(page, '\n');
        else line_break(page);
    } else if (same(name, n, "td") || same(name, n, "th")) {
        if (closing) add_code(page, ' ');
    } else if (!page->pre && (same(name, n, "li") || (n == 2 && lower((unsigned char)name[0]) == 'h' &&
               name[1] >= '1' && name[1] <= '6'))) {
        line_break(page);
        page->role = closing ? BROWSER_PAGE_BODY : same(name, n, "li") ? BROWSER_PAGE_LIST : BROWSER_PAGE_HEADING;
    } else if (!page->pre && any(name, n, sections, sizeof(sections) / sizeof(*sections))) {
        line_break(page);
        if (closing && (same(name, n, "ol") || same(name, n, "ul"))) page->role = BROWSER_PAGE_BODY;
    }
    if (!closing && *end && !page->tag_long) {
        attr_anchor(page, end, "id", page->count);
        if (link) attr_anchor(page, end, "name", page->count);
    }
}

static void raw_byte(browser_page_t *page, unsigned char c)
{
    if (page->raw_end) {
        if (c == '>') {
            page->raw = NULL;
            page->raw_end = false;
        }
        return;
    }
    size_t n = page->raw_match;
    if (n >= 2 && !page->raw[n - 2]) {
        if (c == '>') {
            page->raw = NULL;
            return;
        }
        if (white(c) || c == '/') {
            page->raw_end = true;
            return;
        }
        page->raw_match = c == '<' ? 1 : 0;
        return;
    }
    unsigned char wanted = n == 0 ? '<' : n == 1 ? '/' : (unsigned char)page->raw[n - 2];
    page->raw_match = lower(c) == wanted ? n + 1 : (size_t)(c == '<');
}

static void html_byte(browser_page_t *page, unsigned char c);

static void tag_byte(browser_page_t *page, unsigned char c)
{
    if (!page->tag_used && !(alpha(c) || c == '/' || c == '!' || c == '?')) {
        page->in_tag = false;
        add_code(page, '<');
        html_byte(page, c);
        return;
    }
    if (c == '>' && !page->quote) {
        page->in_tag = false;
        finish_tag(page);
        return;
    }
    if (page->quote) {
        if (c == page->quote) page->quote = 0;
    } else if (page->after_equal && (c == '"' || c == '\'')) {
        page->quote = c;
        page->after_equal = false;
    } else if (!white(c)) {
        page->after_equal = c == '=';
    }
    if (page->tag_used < TAG_MAX) page->tag[page->tag_used++] = c ? (char)c : '?';
    else page->tag_long = true;
    if (page->tag_used == 3 && !memcmp(page->tag, "!--", 3)) {
        page->in_tag = false;
        page->comment = true;
        page->comment_dashes = 0;
        page->comment_bang = false;
    }
}

static void html_byte(browser_page_t *page, unsigned char c)
{
    if (page->raw) {
        raw_byte(page, c);
        return;
    }
    if (page->comment) {
        if (c == '>' && page->comment_dashes >= 2) {
            page->comment = false;
        } else if (c == '!' && page->comment_dashes >= 2 && !page->comment_bang) {
            page->comment_bang = true;
        } else if (c == '-' && !page->comment_bang) {
            if (page->comment_dashes < 2) ++page->comment_dashes;
        } else {
            page->comment_dashes = c == '-' ? 1 : 0;
            page->comment_bang = false;
        }
        return;
    }
    if (page->in_tag) {
        tag_byte(page, c);
        return;
    }
    if (page->in_entity) {
        if (c == ';') {
            uint32_t code;
            if (entity_code(page->entity, page->entity_used, &code)) add_code(page, code);
            else {
                literal_entity(page);
                add_code(page, ';');
            }
            page->in_entity = false;
            return;
        }
        if (page->entity_used < ENTITY_MAX && (alpha(c) || digit(c) || c == '#')) {
            page->entity[page->entity_used++] = (char)c;
            return;
        }
        literal_entity(page);
    }
    if (c == '<' || c == '&') {
        if (page->utf8.left) {
            page->utf8.left = 0;
            add_code(page, '?');
        }
        if (c == '<') {
            page->in_tag = true;
            page->tag_used = 0;
            page->quote = 0;
            page->tag_long = page->after_equal = false;
        } else {
            page->in_entity = true;
            page->entity_used = 0;
        }
    } else {
        process_text_byte(page, c);
    }
}

bool browser_page_feed(browser_page_t *page, const void *data, size_t size, bool plain_text)
{
    if (page->finished) return false;
    if (plain_text) {
        page->pre = true;
        page->role = BROWSER_PAGE_PREFORMATTED;
    }
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size && !page->truncated; ++i) {
        if (plain_text) process_text_byte(page, bytes[i]);
        else html_byte(page, bytes[i]);
    }
    return !page->truncated;
}

void browser_page_finish(browser_page_t *page)
{
    if (page->finished) return;
    page->finished = true;
    if (!page->truncated) {
        if (page->in_entity) literal_entity(page);
        if (page->in_tag && !page->tag_used) add_code(page, '<');
        if (page->utf8.left) add_code(page, '?');
        line_break(page);
    }
    if (!page->count) page->anchor_count = 0;
    for (size_t i = 0; i < page->anchor_count; ++i)
        if (page->anchors[i].block >= page->count) page->anchors[i].block = page->count - 1;
}
