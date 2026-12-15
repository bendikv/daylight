#include "netupdate.h"
#include "lang.h"
#include "events.h"
#include "netupdate_fixture.h"
#include "settings.h"
#include "update.h"
#include "update_key.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/sha256.h"

static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() portENTER_CRITICAL(&guard)
#define UNLOCK() portEXIT_CRITICAL(&guard)

typedef mbedtls_sha256_context hash_t;
static void hash_begin(hash_t *hash)
{
    mbedtls_sha256_init(hash);
    mbedtls_sha256_starts(hash, 0);
}
static void hash_add(hash_t *hash, const void *data, size_t size) { mbedtls_sha256_update(hash, data, size); }
static void hash_end(hash_t *hash, uint8_t out[32])
{
    mbedtls_sha256_finish(hash, out);
    mbedtls_sha256_free(hash);
}
static bool signed_by(const uint8_t *key, const uint8_t digest[32], const uint8_t *signature, size_t length)
{
    mbedtls_ecdsa_context ecdsa;
    mbedtls_ecdsa_init(&ecdsa);
    bool ok = !mbedtls_ecp_group_load(&ecdsa.MBEDTLS_PRIVATE(grp), MBEDTLS_ECP_DP_SECP256R1) &&
              !mbedtls_ecp_point_read_binary(&ecdsa.MBEDTLS_PRIVATE(grp), &ecdsa.MBEDTLS_PRIVATE(Q), key, 65) &&
              !mbedtls_ecp_check_pubkey(&ecdsa.MBEDTLS_PRIVATE(grp), &ecdsa.MBEDTLS_PRIVATE(Q)) &&
              !mbedtls_ecdsa_read_signature(&ecdsa, digest, 32, signature, length);
    mbedtls_ecdsa_free(&ecdsa);
    return ok;
}
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <Security/Security.h>

#define LOCK() (void)0
#define UNLOCK() (void)0

typedef CC_SHA256_CTX hash_t;
static void hash_begin(hash_t *hash) { CC_SHA256_Init(hash); }
static void hash_add(hash_t *hash, const void *data, size_t size) { CC_SHA256_Update(hash, data, (CC_LONG)size); }
static void hash_end(hash_t *hash, uint8_t out[32]) { CC_SHA256_Final(out, hash); }
static bool signed_by(const uint8_t *key, const uint8_t digest[32], const uint8_t *signature, size_t length)
{
    const void *names[] = {kSecAttrKeyType, kSecAttrKeyClass}, *values[] = {kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeyClassPublic};
    CFDictionaryRef kind = CFDictionaryCreate(NULL, names, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDataRef point = CFDataCreate(NULL, key, 65), hashed = CFDataCreate(NULL, digest, 32), mark = CFDataCreate(NULL, signature, (CFIndex)length);
    SecKeyRef public_key = SecKeyCreateWithData(point, kind, NULL);
    bool ok = public_key && SecKeyVerifySignature(public_key, kSecKeyAlgorithmECDSASignatureDigestX962SHA256, hashed, mark, NULL);
    if (public_key) CFRelease(public_key);
    CFRelease(mark);
    CFRelease(hashed);
    CFRelease(point);
    CFRelease(kind);
    return ok;
}
#else
#include <openssl/evp.h>
#include <openssl/x509.h>

#define LOCK() (void)0
#define UNLOCK() (void)0

typedef EVP_MD_CTX *hash_t;
static void hash_begin(hash_t *hash)
{
    *hash = EVP_MD_CTX_new();
    EVP_DigestInit_ex(*hash, EVP_sha256(), NULL);
}
static void hash_add(hash_t *hash, const void *data, size_t size) { EVP_DigestUpdate(*hash, data, size); }
static void hash_end(hash_t *hash, uint8_t out[32])
{
    EVP_DigestFinal_ex(*hash, out, NULL);
    EVP_MD_CTX_free(*hash);
}
static bool signed_by(const uint8_t *key, const uint8_t digest[32], const uint8_t *signature, size_t length)
{
    /* The key wrapped as a certificate would carry it. */
    uint8_t wrapped[26 + 65] = {0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01,
                                0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
    memcpy(wrapped + 26, key, 65);
    const uint8_t *at = wrapped;
    EVP_PKEY *public_key = d2i_PUBKEY(NULL, &at, sizeof(wrapped));
    EVP_PKEY_CTX *context = public_key ? EVP_PKEY_CTX_new(public_key, NULL) : NULL;
    bool ok = context && EVP_PKEY_verify_init(context) == 1 && EVP_PKEY_CTX_set_signature_md(context, EVP_sha256()) == 1 &&
              EVP_PKEY_verify(context, signature, length, digest, 32) == 1;
    EVP_PKEY_CTX_free(context);
    EVP_PKEY_free(public_key);
    return ok;
}
#endif

#ifdef CONFIG_DAYLIGHT_EMODOT
/* Separate from any experimental Core feed or credentials stored before
   migration. A deliberate "source none" still survives a restart. */
static const char AREA[] = "dl_emo_ota";
static const char CAT_FEED[] = "https://raw.githubusercontent.com/bendikv/daylight/emodot-updates/daylight-update.txt";
#else
static const char AREA[] = "dl_update";
#endif
static const char CONFIG_KEY[] = "origin_v2";
typedef struct {
    char source[NU_URL_MOST + 1], token[NU_TOKEN_MOST + 1];
} update_config_t;

static atomic_flag request_busy = ATOMIC_FLAG_INIT;
static bool try_request(void) { return !atomic_flag_test_and_set(&request_busy); }
static void release_request(void) { atomic_flag_clear(&request_busy); }

static struct {
    nu_view_t view; /* under LOCK */
    /* Changed only while nothing is running, by the thread that starts the work. */
    update_config_t config;
    atomic_uint seen; /* newest signed serial installed or matched to this firmware */
    const nu_port_t *port;
    const uint8_t *key;
    atomic_bool stop;
    bool loaded, testing, self_test;
    void (*waiting)(void); /* desktop: a job not yet run */
} nu;

const char *netupdate_state_name(nu_state_t state)
{
    static const char *const names[] = {"idle", "checking", "current", "available", "downloading", "ready", "failed"};
    return names[state];
}

/* ---- addresses ---- */
static size_t origin_length(const char *url)
{
    size_t scheme = !strncmp(url, "https://", 8) ? 8 : !strncmp(url, "http://", 7) ? 7 : 0;
    return scheme ? scheme + strcspn(url + scheme, "/?#") : 0;
}

bool nu_url_ok(const char *url)
{
    size_t length = strlen(url), origin = origin_length(url);
    if (!origin) return false;
    size_t scheme = url[4] == 's' ? 8 : 7;
    if (origin == scheme || length > NU_HOP_MOST) return false;
    for (size_t i = scheme; i < origin; ++i)
        if (!isalnum((unsigned char)url[i]) && !strchr(".-:", url[i])) return false;
    for (size_t i = origin; i < length; ++i)
        if (url[i] <= ' ' || url[i] >= 127 || strchr("\"<>\\^`{|}", url[i])) return false;
    return true;
}

bool nu_same_host(const char *a, const char *b)
{
    size_t length = origin_length(a);
    return length && length == origin_length(b) && !strncasecmp(a, b, length);
}

bool nu_resolve(const char *source, const char *image, char *out, size_t capacity)
{
    if (strstr(image, "://")) return strlen(image) < capacity && nu_url_ok(image) && snprintf(out, capacity, "%s", image) > 0;
    size_t path = strcspn(source, "?#"), folder = path;
    while (folder > origin_length(source) && source[folder - 1] != '/') --folder;
    if (!origin_length(source) || folder <= origin_length(source) || folder + strlen(image) >= capacity) return false;
    snprintf(out, capacity, "%.*s%s", (int)folder, source, image);
    return true;
}

bool nu_follow(const char *current, const char *location, char *out, size_t capacity)
{
    char next[NU_HOP_MOST + 1];
    if (location[0] == '/' && location[1] != '/') {
        if (snprintf(next, sizeof(next), "%.*s%s", (int)origin_length(current), current, location) >= (int)sizeof(next)) return false;
    } else if (snprintf(next, sizeof(next), "%s", location) >= (int)sizeof(next)) return false;
    /* Never from an encrypted address to a plain one. */
    if (!nu_url_ok(next) || (current[4] == 's' && next[4] != 's') || strlen(next) >= capacity) return false;
    snprintf(out, capacity, "%s", next);
    return true;
}

/* ---- the description ---- */
/* The value of "name value\n" at *at, which then moves past the line. */
static bool field(const char **at, const char *end, const char *name, char *value, size_t capacity)
{
    size_t named = strlen(name);
    const char *line = *at, *stop = memchr(line, '\n', (size_t)(end - line));
    if (!stop || (size_t)(stop - line) <= named + 1 || memcmp(line, name, named) || line[named] != ' ') return false;
    size_t length = (size_t)(stop - line) - named - 1;
    if (length >= capacity) return false;
    memcpy(value, line + named + 1, length);
    value[length] = 0;
    *at = stop + 1;
    return true;
}

static bool all(const char *text, int (*kind)(int), const char *also)
{
    for (; *text; ++text)
        if (!kind((unsigned char)*text) && !strchr(also, *text)) return false;
    return true;
}

static bool from_hex(const char *text, uint8_t *out, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        unsigned byte;
        if (!isxdigit((unsigned char)text[2 * i]) || !isxdigit((unsigned char)text[2 * i + 1]) || sscanf(text + 2 * i, "%2x", &byte) != 1)
            return false;
        out[i] = (uint8_t)byte;
    }
    return true;
}

bool nu_parse(const char *text, size_t length, const uint8_t *key, nu_release_t *out, char *why, size_t capacity)
{
    char kind[4], serial[12], size[12], sum[66], mark[150];
    const char *at = text, *end = text + length;
    nu_release_t release = {0};
    snprintf(why, capacity, "%s", N_("That is not a release description"));
    if (length > NU_TEXT_MOST || memchr(text, 0, length)) return false;
    if (!field(&at, end, "daylight-update", kind, sizeof(kind)) || strcmp(kind, "1") ||
        !field(&at, end, "version", release.version, sizeof(release.version)) ||
        !field(&at, end, "build", release.build, sizeof(release.build)) || !field(&at, end, "serial", serial, sizeof(serial)) ||
        !field(&at, end, "size", size, sizeof(size)) || !field(&at, end, "sha256", sum, sizeof(sum)) ||
        !field(&at, end, "image", release.image, sizeof(release.image)))
        return false;
    size_t covered = (size_t)(at - text);
    if (!field(&at, end, "signature", mark, sizeof(mark)) || at != end) return false;
    if (!release.version[0] || !all(release.version, isalnum, ".+-") || strlen(release.build) != 8 || !all(release.build, isxdigit, "") ||
        !serial[0] || strlen(serial) > 10 || !all(serial, isdigit, "") || !size[0] || strlen(size) > 8 || !all(size, isdigit, "") ||
        strlen(sum) != 64 || !from_hex(sum, release.sha256, 32))
        return false;
    unsigned long long when = strtoull(serial, NULL, 10);
    release.serial = (uint32_t)when;
    release.size = (uint32_t)strtoul(size, NULL, 10);
    if (when > UINT32_MAX || release.size < NU_IMAGE_LEAST || release.size > NU_IMAGE_MOST) return false;
    if (strstr(release.image, "://") ? !nu_url_ok(release.image) : !release.image[0] || !all(release.image, isalnum, "._-")) return false;
    uint8_t signature[72], digest[32];
    size_t marked = strlen(mark) / 2;
    if (strlen(mark) % 2 || marked < 8 || marked > sizeof(signature) || !from_hex(mark, signature, marked)) return false;
    hash_t hash;
    hash_begin(&hash);
    hash_add(&hash, text, covered);
    hash_end(&hash, digest);
    if (!signed_by(key, digest, signature, marked)) {
        snprintf(why, capacity, "%s", N_("The release is not signed for this device"));
        return false;
    }
    *out = release;
    why[0] = 0;
    return true;
}

/* ---- the state everybody sees ---- */
static void move(nu_state_t state, const char *message)
{
    LOCK();
    nu.view.state = state;
    snprintf(nu.view.message, sizeof(nu.view.message), "%s", message ? message : "");
    ++nu.view.revision;
    UNLOCK();
    if (!nu.self_test) events_post(EVENT_UPDATE);
}

void netupdate_task_unavailable(void)
{
    move(NU_FAILED, N_("No memory for the request"));
}

static void describe_source(void)
{
    size_t origin = origin_length(nu.config.source), scheme = nu.config.source[4] == 's' ? 8 : 7;
    LOCK();
    nu.view.source_set = nu.config.source[0];
    nu.view.token_set = nu.config.token[0];
    nu.view.plain = nu.config.source[0] && nu.config.source[4] != 's';
    snprintf(nu.view.host, sizeof(nu.view.host), "%.*s", nu.config.source[0] ? (int)(origin - scheme) : 0, nu.config.source + (nu.config.source[0] ? scheme : 0));
    ++nu.view.revision;
    UNLOCK();
}

bool netupdate_busy(void)
{
    LOCK();
    bool busy = nu.view.state == NU_CHECKING || nu.view.state == NU_DOWNLOADING;
    UNLOCK();
    return busy;
}

void netupdate_view(nu_view_t *out)
{
    LOCK();
    *out = nu.view;
    UNLOCK();
}

/* ---- fetching ---- */
static const char *answer(int status, char *text, size_t capacity)
{
    if (status == 401 || status == 403) snprintf(text, capacity, tr("The source refused: check the token (HTTP %d)"), status);
    else if (status == 404) snprintf(text, capacity, "%s", nu.config.token[0] ? N_("Nothing is published there (HTTP 404)") : N_("Nothing there, or it needs a token (HTTP 404)"));
    else snprintf(text, capacity, tr("The source answered HTTP %d"), status);
    return text;
}

static bool fetch(const char *first, size_t most, nu_sink_t sink, void *context, char *why, size_t capacity)
{
    struct {
        char url[NU_HOP_MOST + 1], next[NU_HOP_MOST + 1];
    } *addresses;
#ifdef ESP_PLATFORM
    addresses = heap_caps_malloc_prefer(sizeof(*addresses), 2,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    addresses = malloc(sizeof(*addresses));
#endif
    if (!addresses) {
        snprintf(why, capacity, "%s", N_("No memory for the request"));
        return false;
    }
    char *url = addresses->url, *next = addresses->next;
    bool ok = false;
    snprintf(url, sizeof(addresses->url), "%s", first);
    why[0] = 0;
    for (int hop = 0; hop < NU_HOPS; ++hop) {
        /* The token is for the host that was set, over an encrypted line. */
        bool trusted = nu.config.token[0] && url[4] == 's' && nu_same_host(url, nu.config.source);
        next[0] = why[0] = 0;
        int status = nu.port->get(url, trusted ? nu.config.token : NULL, most, sink, context,
                                  next, sizeof(addresses->next), why, capacity);
        if (status == 200) {
            ok = true;
            break;
        }
        if (!status) break;
        if (status / 100 != 3 || !next[0]) {
            answer(status, why, capacity);
            break;
        }
        if (!nu_follow(url, next, url, sizeof(addresses->url))) {
            snprintf(why, capacity, "%s", N_("The source redirects somewhere it will not go"));
            break;
        }
        if (hop == NU_HOPS - 1)
            snprintf(why, capacity, "%s", N_("The source redirects too many times"));
    }
    free(addresses);
    return ok;
}

typedef struct {
    char *text;
    size_t used;
} gather_t;

static bool gather(void *context, const void *data, size_t size)
{
    gather_t *all_of_it = context;
    if (all_of_it->used + size > NU_TEXT_MOST) return false;
    memcpy(all_of_it->text + all_of_it->used, data, size);
    all_of_it->used += size;
    return !atomic_load(&nu.stop);
}

static void remember_serial(uint32_t serial)
{
    if (serial <= nu.seen) return;
    nu.seen = serial;
    if (!nu.testing) settings_write(AREA, "seen_v1", &serial, sizeof(serial));
}

static void check_job(void)
{
    char text[NU_TEXT_MOST + 1];
    char why[sizeof(nu.view.message)] = "";
    gather_t got = {text, 0};
    nu_release_t offer;
    if (!fetch(nu.config.source, NU_TEXT_MOST, gather, &got, why, sizeof(why))) {
        move(NU_FAILED, atomic_load(&nu.stop) ? N_("Stopped") : why[0] ? why : N_("The source did not answer"));
        return;
    }
    if (!nu_parse(text, got.used, nu.key, &offer, why, sizeof(why))) {
        move(NU_FAILED, why);
        return;
    }
    /* The image field is covered by the signature. Refuse the other
       board's feed before offering anything or opening the spare slot.
       Self-test fixtures have their own throwaway verification key. */
    if (nu.key == update_key) {
#ifdef CONFIG_DAYLIGHT_EMODOT
        bool fits = !strcmp(offer.image, "daylight-emodot.bin") && offer.size <= EMODOT_IMAGE_MAX;
#else
        bool fits = strcmp(offer.image, "daylight-emodot.bin") != 0;
#endif
        if (!fits) {
            move(NU_FAILED, N_("The release is not signed for this device"));
            return;
        }
    }
    char image[NU_URL_MOST + 1];
    if (!nu_resolve(nu.config.source, offer.image, image, sizeof(image))) {
        move(NU_FAILED, N_("The release names an image it cannot reach"));
        return;
    }
    snprintf(offer.image, sizeof(offer.image), "%s", image);
    LOCK();
    nu.view.offer = offer;
    nu.view.received = 0;
    bool same = !strcmp(offer.build, nu.view.build);
    UNLOCK();
    if (same) {
        remember_serial(offer.serial);
        move(NU_CURRENT, NULL);
    } else if (offer.serial <= nu.seen) {
        move(NU_FAILED, N_("The source holds an older release than this one"));
    } else {
        move(NU_AVAILABLE, NULL);
    }
}

typedef struct {
    hash_t hash;
    uint32_t received, size, told;
    const char *reason;
    const nu_release_t *offer;
    uint8_t header[0xb4]; /* ESP header through the build ID in esp_app_desc_t */
    char refusal[sizeof(nu.view.message)];
    bool opened;
} pour_t;

/* Beginning an ESP-IDF transfer invalidates the spare slot's OTA record.
   Wait for a matching header first, even if split across HTTP reads. */
static bool open_image(pour_t *into)
{
    const uint8_t *h = into->header;
    const char *project = "daylight";
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (nu.key == update_key) project = "daylight_emodot";
#endif
    uint8_t build[4];
    if (h[0] != 0xe9 || memcmp(h+0x20, "\x32\x54\xcd\xab", 4) ||
        strncmp((const char *)h+0x50, project, 32) ||
        strncmp((const char *)h+0x30, into->offer->version, 32) ||
        !from_hex(into->offer->build, build, 4) || memcmp(h+0xb0, build, 4)) {
        into->reason = N_("The image is not the one that was signed");
        return false;
    }
    if (!nu.port->begin(into->size, into->refusal, sizeof(into->refusal))) {
        into->reason = into->refusal;
        return false;
    }
    into->opened = true;
    if (nu.port->write(h, sizeof(into->header))) return true;
    into->reason = N_("The flash refused the update");
    return false;
}

static bool pour(void *context, const void *data, size_t size)
{
    pour_t *into = context;
    if (atomic_load(&nu.stop)) into->reason = N_("Stopped");
    else if (into->received + size > into->size) into->reason = N_("The image is larger than the release says");
    if (into->reason) return false;
    size_t prefix = 0;
    if (!into->opened) {
        size_t need = sizeof(into->header) - into->received;
        prefix = size < need ? size : need;
        memcpy(into->header + into->received, data, prefix);
        if (prefix == need && !open_image(into)) return false;
    }
    if (size > prefix && !nu.port->write((const uint8_t *)data + prefix, size - prefix)) {
        into->reason = N_("The flash refused the update");
        return false;
    }
    hash_add(&into->hash, data, size);
    into->received += (uint32_t)size;
    LOCK();
    nu.view.received = into->received;
    UNLOCK();
    if (into->received - into->told >= into->size / 100 || into->received == into->size) { /* a word for every percent */
        into->told = into->received;
        LOCK();
        ++nu.view.revision;
        UNLOCK();
        if (!nu.self_test) events_post(EVENT_UPDATE);
    }
    return true;
}

static void install_job(void)
{
    char why[sizeof(nu.view.message)] = "";
    nu_release_t offer;
    LOCK();
    offer = nu.view.offer;
    UNLOCK();
    pour_t into = {.size = offer.size, .offer = &offer};
    uint8_t sum[32];
    hash_begin(&into.hash);
    bool arrived = fetch(offer.image, offer.size, pour, &into, why, sizeof(why));
    hash_end(&into.hash, sum);
    const char *wrong = atomic_load(&nu.stop) ? N_("Stopped") : !arrived ? (into.reason ? into.reason : why[0] ? why : "The download stopped") :
                        into.received != offer.size ? N_("The image is shorter than the release says") :
                        memcmp(sum, offer.sha256, 32) ? N_("The image is not the one that was signed") : NULL;
    if (wrong) {
        if (into.opened) nu.port->abort();
        move(NU_FAILED, wrong);
        return;
    }
    if (!nu.port->finish(why, sizeof(why))) {
        move(NU_FAILED, why);
        return;
    }
    remember_serial(offer.serial);
    if (!nu.testing) settings_flush();
    move(NU_READY, NULL);
}

static bool check(void)
{
    if (netupdate_busy()) return false;
    const char *cannot = !nu.config.source[0] ? N_("No source is set") : !nu.port->online() ? N_("Wi-Fi is not connected") : NULL;
    if (cannot) {
        move(NU_FAILED, cannot);
        return false;
    }
    atomic_store(&nu.stop, false);
    move(NU_CHECKING, NULL);
    nu.port->spawn(check_job);
    return true;
}

static bool start_install(bool power_ok, nu_state_t from)
{
    LOCK();
    bool offered = nu.view.state == from;
    UNLOCK();
    if (!offered) return false;
    const char *cannot = !nu.port->online() ? N_("Wi-Fi is not connected") : !power_ok ? N_("Charge the battery first") : NULL;
    if (cannot) {
        move(from, cannot);
        return false;
    }
    atomic_store(&nu.stop, false);
    LOCK();
    nu.view.received = 0;
    UNLOCK();
    move(NU_DOWNLOADING, NULL);
    nu.port->spawn(install_job);
    return true;
}
bool netupdate_check(void)
{
    if (!try_request()) return false;
    bool started = check();
    release_request();
    return started;
}

static bool request_install(bool power_ok, nu_state_t from)
{
    if (!try_request()) return false;
    bool started = start_install(power_ok, from);
    release_request();
    return started;
}

bool netupdate_install(bool power_ok) { return request_install(power_ok, NU_AVAILABLE); }
bool netupdate_reinstall(bool power_ok) { return request_install(power_ok, NU_CURRENT); }

void netupdate_cancel(void)
{
    if (netupdate_busy()) atomic_store(&nu.stop, true);
}

/* ---- what is kept ---- */
static bool source_ok(const char *url)
{
    return !url[0] || (strlen(url) <= NU_URL_MOST && nu_url_ok(url) && origin_length(url) < strlen(url));
}

static bool token_ok(const char *token)
{
    if (strlen(token) > NU_TOKEN_MOST) return false;
    for (const char *at = token; *at; ++at)
        if (*at <= ' ' || *at >= 127) return false;
    return true;
}

static bool set_config(const char *value, bool is_source, char *why, size_t capacity)
{
    if (netupdate_busy()) {
        snprintf(why, capacity, "Busy: wait or cancel first");
        return false;
    }
    update_config_t next = nu.config;
    if (is_source) {
        /* A change of host, scheme or port also forgets the old credential. */
        if (!nu_same_host(next.source, value)) memset(next.token, 0, sizeof(next.token));
        memset(next.source, 0, sizeof(next.source));
        snprintf(next.source, sizeof(next.source), "%s", value);
    } else {
        if (value[0] && strncmp(next.source, "https://", 8)) {
            snprintf(why, capacity, "Set an HTTPS update source before setting a token");
            return false;
        }
        memset(next.token, 0, sizeof(next.token));
        snprintf(next.token, sizeof(next.token), "%s", value);
    }
    /* One record keeps the token and the source it was entered for together
       even if power is lost while a setting is being saved. */
    bool kept = nu.testing || settings_write(AREA, CONFIG_KEY, &next, sizeof(next));
    if (kept) {
        nu.config = next;
        describe_source();
        move(NU_IDLE, NULL);
    } else {
        snprintf(why, capacity, "The update settings could not be saved");
    }
    memset(next.token, 0, sizeof(next.token));
    return kept;
}

static bool set_source(const char *url, char *why, size_t capacity)
{
    if (source_ok(url)) return set_config(url, true, why, capacity);
    snprintf(why, capacity, "Use the whole address of a release description: https://host/folder/daylight-update.txt");
    return false;
}

static bool set_token(const char *token, char *why, size_t capacity)
{
    if (token_ok(token)) return set_config(token, false, why, capacity);
    snprintf(why, capacity, "A token is up to %d letters, digits and signs, without spaces", NU_TOKEN_MOST);
    return false;
}

static bool config_request(const char *value, bool source, char *why, size_t capacity)
{
    if (!try_request()) {
        snprintf(why, capacity, "Busy: wait or cancel first");
        return false;
    }
    bool kept = source ? set_source(value, why, capacity) : set_token(value, why, capacity);
    release_request();
    return kept;
}

bool netupdate_set_source(const char *url, char *why, size_t capacity)
{
    return config_request(url, true, why, capacity);
}

bool netupdate_set_token(const char *token, char *why, size_t capacity)
{
    return config_request(token, false, why, capacity);
}

static void load_config(update_config_t *config, const char *area)
{
    /* A legacy token was stored separately from its source, so its origin
       cannot be verified. */
    if (settings_has(area, "token_v1")) settings_erase(area, "token_v1");
    if (settings_read(area, CONFIG_KEY, config, sizeof(*config))) {
        if (config->source[NU_URL_MOST] || !source_ok(config->source))
            memset(config->source, 0, sizeof(config->source));
        if (config->token[NU_TOKEN_MOST] || !token_ok(config->token) || strncmp(config->source, "https://", 8))
            memset(config->token, 0, sizeof(config->token));
        return;
    }
    memset(config, 0, sizeof(*config));
    size_t kept = settings_load(area, "source_v1", config->source, sizeof(config->source));
    if (!kept || config->source[kept - 1] || !source_ok(config->source))
        memset(config->source, 0, sizeof(config->source));

}

static void own_identity(void)
{
#ifdef ESP_PLATFORM
    const esp_app_desc_t *mine = esp_app_get_description();
    snprintf(nu.view.version, sizeof(nu.view.version), "%.15s", mine->version);
    snprintf(nu.view.build, sizeof(nu.view.build), "%02x%02x%02x%02x", mine->app_elf_sha256[0], mine->app_elf_sha256[1],
             mine->app_elf_sha256[2], mine->app_elf_sha256[3]);
#else
    snprintf(nu.view.version, sizeof(nu.view.version), "0.9.0");
    snprintf(nu.view.build, sizeof(nu.view.build), "de5c7090");
#endif
}

/* ---- the desktop has no network: jobs wait for a test to run them ---- */
#ifndef ESP_PLATFORM
static int no_get(const char *url, const char *token, size_t most, nu_sink_t sink, void *context, char *location,
                  size_t location_capacity, char *why, size_t capacity)
{
    (void)url; (void)token; (void)most; (void)sink; (void)context; (void)location; (void)location_capacity;
    snprintf(why, capacity, "%s", N_("No network here"));
    return 0;
}
static void later(void (*job)(void)) { nu.waiting = job; }
static bool always(void) { return true; }
static const nu_port_t desk = {no_get, update_begin, update_write, update_finish, update_abort, later, always};
#endif

bool netupdate_test_run(void)
{
    void (*job)(void) = nu.waiting;
    nu.waiting = NULL;
    if (job) job();
    return job != NULL;
}

static const nu_port_t *own_port(void)
{
#ifdef ESP_PLATFORM
    return netupdate_device_port();
#else
    return &desk;
#endif
}

void netupdate_init(void)
{
    if (nu.loaded) return;
    nu.loaded = true;
    nu.port = own_port();
    nu.key = update_key;
    own_identity();
    load_config(&nu.config, AREA);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (!settings_has(AREA, CONFIG_KEY) && !nu.config.source[0])
        snprintf(nu.config.source, sizeof(nu.config.source), "%s", CAT_FEED);
#endif
    uint32_t seen = 0;
    settings_read(AREA, "seen_v1", &seen, sizeof(seen));
    nu.seen = seen;
    describe_source();
}

void netupdate_test_port(const nu_port_t *port) { nu.port = port ? port : own_port(); }
void netupdate_test_key(const uint8_t *key) { nu.key = key ? key : update_key; }
void netupdate_test_identity(const char *version, const char *build)
{
    if (!version || !build) {
        own_identity();
        return;
    }
    snprintf(nu.view.version, sizeof(nu.view.version), "%s", version);
    snprintf(nu.view.build, sizeof(nu.view.build), "%s", build);
}
void netupdate_test_reset(void)
{
    netupdate_init();
    nu.testing = true; /* nothing a test sets is kept */
    nu.config.source[0] = nu.config.token[0] = 0;
    nu.seen = 0;
    nu.waiting = NULL;
    memset(&nu.view.offer, 0, sizeof(nu.view.offer));
    nu.view.received = 0;
    describe_source();
    move(NU_IDLE, NULL);
}

void netupdate_report(char *out, size_t capacity)
{
    nu_view_t v;
    netupdate_view(&v);
    int used = snprintf(out, capacity, "state=%s source=%s%s token=%s mine=%s/%s seen=%lu", netupdate_state_name(v.state),
                        v.source_set ? v.host : "none", v.plain ? "(plain)" : "", v.token_set ? "set" : "none", v.version, v.build,
                        (unsigned long)nu.seen);
    if (v.state >= NU_CURRENT && v.offer.build[0] && used < (int)capacity)
        used += snprintf(out + used, capacity - (size_t)used, " offer=%s/%s serial=%lu size=%lu received=%lu", v.offer.version, v.offer.build,
                         (unsigned long)v.offer.serial, (unsigned long)v.offer.size, (unsigned long)v.received);
    if (v.message[0] && used < (int)capacity) snprintf(out + used, capacity - (size_t)used, " note=%s", v.message);
}

/* ---- the tests ---- */
void nu_fixture_image(uint8_t *out, size_t from, size_t count, bool older)
{
    static const uint8_t magic[4] = {0x32, 0x54, 0xcd, 0xab}, new_build[4] = {0xa1, 0xb2, 0xc3, 0xd4}, old_build[4] = {0x0d, 0xdb, 0xa1, 0x1f};
    const char *version = older ? "0.8.9" : "0.9.1", *project = "daylight";
    for (size_t n = 0; n < count; ++n) {
        size_t i = from + n;
        out[n] = i == 0 ? 0xE9 : i >= 0x20 && i < 0x24 ? magic[i - 0x20] :
                 i >= 0x30 && i < 0x50 ? (i - 0x30 < strlen(version) ? (uint8_t)version[i - 0x30] : 0) :
                 i >= 0x50 && i < 0x70 ? (i - 0x50 < strlen(project) ? (uint8_t)project[i - 0x50] : 0) :
                 i >= 0xB0 && i < 0xB4 ? (older ? old_build : new_build)[i - 0xB0] : (uint8_t)((i * 7 + 3) & 0xFF);
    }
}

static struct {
    const char *text, *moved_from, *moved_to;
    bool older, spoil, stall, offline, missing, wrong_project;
    int calls;
    bool with_token[2];
    char asked[2][96];
    unsigned begun, written, finished, aborted;
} fake;

static int fake_get(const char *url, const char *token, size_t most, nu_sink_t sink, void *context, char *location,
                    size_t location_capacity, char *why, size_t capacity)
{
    (void)why; (void)capacity;
    if (fake.calls < 2) {
        fake.with_token[fake.calls] = token != NULL;
        snprintf(fake.asked[fake.calls], sizeof(fake.asked[0]), "%s", url);
    }
    ++fake.calls;
    if (fake.moved_from && !strcmp(url, fake.moved_from)) {
        snprintf(location, location_capacity, "%s", fake.moved_to);
        return 302;
    }
    if (strstr(url, ".bin")) {
        if (fake.missing) return 404;
        uint8_t block[500];
        for (size_t at = 0; at < NU_FIXTURE_SIZE; at += sizeof(block)) {
            size_t count = NU_FIXTURE_SIZE - at < sizeof(block) ? NU_FIXTURE_SIZE - at : sizeof(block);
            if (at + count > most) return 0;
            nu_fixture_image(block, at, count, fake.older);
            if (fake.spoil && at == 5000) block[7] ^= 1;
            if (fake.wrong_project && !at) block[0x50] ^= 1;
            if (fake.stall && at == 10000) netupdate_cancel();
            if (!at) {
                if (!sink(context, block, 41) || !sink(context, block+41, count-41)) return 0;
            } else if (!sink(context, block, count)) return 0;
        }
        return 200;
    }
    if (strstr(url, ".txt")) return sink(context, fake.text, strlen(fake.text)) ? 200 : 0;
    return 404;
}
static bool fake_begin(size_t size, char *why, size_t capacity)
{
    (void)why; (void)capacity;
    ++fake.begun;
    fake.written = 0;
    return size == NU_FIXTURE_SIZE;
}
static bool fake_write(const void *data, size_t size)
{
    (void)data;
    fake.written += (unsigned)size;
    return true;
}
static bool fake_finish(char *why, size_t capacity)
{
    (void)why; (void)capacity;
    ++fake.finished;
    return true;
}
static void fake_abort(void) { ++fake.aborted; }
static void at_once(void (*job)(void)) { job(); }
static bool fake_online(void) { return !fake.offline; }

static bool fail(char *message, size_t capacity, const char *what)
{
    snprintf(message, capacity, "netupdate: %s (%s, %s)", what, netupdate_state_name(nu.view.state), nu.view.message);
    return false;
}

static void again(const char *text)
{
    memset(&fake, 0, sizeof(fake));
    fake.text = text;
}

static bool rules(char *message, size_t capacity)
{
    static const char SOURCE[] = "https://raw.example.org/owner/repo/updates/daylight-update.txt";
    char out[NU_HOP_MOST + 1], why[72], spoiled[sizeof(NU_FIXTURE_NEW)];
    nu_release_t release;
    size_t length = strlen(NU_FIXTURE_NEW);

    if (!nu_url_ok(SOURCE) || !nu_url_ok("http://192.168.1.20:8000/daylight-update.txt") || nu_url_ok("ftp://example.org/x") ||
        nu_url_ok("https:///x") || nu_url_ok("https://exa mple.org/x") || nu_url_ok("https://example.org/a b") ||
        nu_url_ok("https://user@example.org/x"))
        return fail(message, capacity, "which addresses are addresses");
    if (!nu_same_host(SOURCE, "https://RAW.example.org/other") || nu_same_host(SOURCE, "http://raw.example.org/x") ||
        nu_same_host(SOURCE, "https://raw.example.org.evil.net/x") || nu_same_host(SOURCE, "https://raw.example.org:444/x"))
        return fail(message, capacity, "which hosts are the same");
    if (!nu_resolve(SOURCE, "daylight-app.bin", out, sizeof(out)) || strcmp(out, "https://raw.example.org/owner/repo/updates/daylight-app.bin") ||
        !nu_resolve("https://example.org/f/d.txt?x=1/2", "a.bin", out, sizeof(out)) || strcmp(out, "https://example.org/f/a.bin") ||
        !nu_resolve(SOURCE, "https://files.example.net/a.bin", out, sizeof(out)) || strcmp(out, "https://files.example.net/a.bin"))
        return fail(message, capacity, "where the image is");
    if (!nu_follow(SOURCE, "/moved/x.txt", out, sizeof(out)) || strcmp(out, "https://raw.example.org/moved/x.txt") ||
        !nu_follow(SOURCE, "https://cdn.example.net/x.txt?sig=1&se=2", out, sizeof(out)) || nu_follow(SOURCE, "http://cdn.example.net/x", out, sizeof(out)) ||
        nu_follow(SOURCE, "x.txt", out, sizeof(out)) || !nu_follow("http://192.168.1.2/a", "https://example.org/b", out, sizeof(out)))
        return fail(message, capacity, "where a redirection leads");

    if (!nu_parse(NU_FIXTURE_NEW, length, nu_fixture_key, &release, why, sizeof(why)) || strcmp(release.version, "0.9.1") ||
        strcmp(release.build, "a1b2c3d4") || release.serial != 1800000000u || release.size != NU_FIXTURE_SIZE ||
        strcmp(release.image, "daylight-app.bin") || release.sha256[0] != 0xc0 || release.sha256[31] != 0xc7)
        return fail(message, capacity, "reading a release");
    memcpy(spoiled, NU_FIXTURE_NEW, sizeof(spoiled));
    *strstr(spoiled, "0.9.1") = '1';
    if (nu_parse(spoiled, length, nu_fixture_key, &release, why, sizeof(why)) || !strstr(why, "not signed"))
        return fail(message, capacity, "a changed release was taken");
    if (nu_parse(NU_FIXTURE_NEW, length, update_key, &release, why, sizeof(why)))
        return fail(message, capacity, "a release under another key was taken");
    if (nu_parse(NU_FIXTURE_NEW, length - 1, nu_fixture_key, &release, why, sizeof(why)) ||
        nu_parse(NU_FIXTURE_NEW, length - 30, nu_fixture_key, &release, why, sizeof(why)))
        return fail(message, capacity, "a cut release was taken");
    memcpy(spoiled, NU_FIXTURE_NEW, sizeof(spoiled));
    memcpy(strstr(spoiled, "size 70000"), "size 70001", 10);
    if (nu_parse(spoiled, length, nu_fixture_key, &release, why, sizeof(why))) return fail(message, capacity, "a changed size was taken");

    static const nu_port_t port = {fake_get, fake_begin, fake_write, fake_finish, fake_abort, at_once, fake_online};
    nu.port = &port;
    nu.key = nu_fixture_key;
    if (!set_source(SOURCE, why, sizeof(why)) ||
        !set_token("fixture-token", why, sizeof(why)))
        return fail(message, capacity, "setting the source and its token");
    nu.seen = 0;
    snprintf(nu.view.build, sizeof(nu.view.build), "00000000");

    /* Found, fetched whole, chosen; the token went to the source's host both times. */
    again(NU_FIXTURE_NEW);
    if (!check() || nu.view.state != NU_AVAILABLE || fake.calls != 1 || !fake.with_token[0] || strcmp(nu.view.offer.version, "0.9.1"))
        return fail(message, capacity, "finding a release");
    if (start_install(false, NU_AVAILABLE) || nu.view.state != NU_AVAILABLE || !strstr(nu.view.message, "battery") || fake.begun)
        return fail(message, capacity, "a low battery did not hold it back");
    if (!start_install(true, NU_AVAILABLE) || nu.view.state != NU_READY || nu.view.received != NU_FIXTURE_SIZE || fake.written != NU_FIXTURE_SIZE ||
        fake.begun != 1 || fake.finished != 1 || fake.aborted || nu.seen != 1800000000u || fake.calls != 2 || !fake.with_token[1] ||
        strcmp(fake.asked[1], "https://raw.example.org/owner/repo/updates/daylight-app.bin"))
        return fail(message, capacity, "installing a release");
    if (start_install(true, NU_AVAILABLE)) return fail(message, capacity, "installing twice");

    /* The same build is nothing new; an older release is refused. */
    snprintf(nu.view.build, sizeof(nu.view.build), "a1b2c3d4");
    again(NU_FIXTURE_NEW);
    if (!check() || nu.view.state != NU_CURRENT || start_install(true, NU_AVAILABLE)) return fail(message, capacity, "the same build");
    /* Asked for by name, it is fetched again into the other copy. */
    if (start_install(false, NU_CURRENT) || nu.view.state != NU_CURRENT || fake.begun)
        return fail(message, capacity, "a low battery did not hold a reinstall back");
    if (!start_install(true, NU_CURRENT) || nu.view.state != NU_READY || fake.written != NU_FIXTURE_SIZE || fake.begun != 1 || fake.finished != 1)
        return fail(message, capacity, "installing the same build again");
    again(NU_FIXTURE_OLD);
    fake.older = true;
    if (!check() || nu.view.state != NU_FAILED || !strstr(nu.view.message, "older") || start_install(true, NU_AVAILABLE))
        return fail(message, capacity, "an older release was offered");
    snprintf(nu.view.build, sizeof(nu.view.build), "00000000");
    again(NU_FIXTURE_NEW);
    if (!check() || nu.view.state != NU_FAILED || start_install(true, NU_AVAILABLE))
        return fail(message, capacity, "a previously seen release was offered to a different build");
    nu.seen = 0;

    /* A redirection to another host goes without the token; one on the same host keeps it. */
    again(NU_FIXTURE_NEW);
    fake.moved_from = SOURCE;
    fake.moved_to = "https://cdn.example.net/blob/daylight-update.txt?sig=abc";
    if (!check() || nu.view.state != NU_AVAILABLE || fake.calls != 2 || !fake.with_token[0] || fake.with_token[1])
        return fail(message, capacity, "the token followed a redirection");
    again(NU_FIXTURE_NEW);
    fake.moved_from = SOURCE;
    fake.moved_to = "/elsewhere/daylight-update.txt";
    if (!check() || nu.view.state != NU_AVAILABLE || fake.calls != 2 || !fake.with_token[1] ||
        strcmp(fake.asked[1], "https://raw.example.org/elsewhere/daylight-update.txt"))
        return fail(message, capacity, "a redirection on the same host");
    again(NU_FIXTURE_NEW);
    fake.moved_from = SOURCE;
    fake.moved_to = "http://raw.example.org/plain.txt";
    if (check() && nu.view.state != NU_FAILED) return fail(message, capacity, "a redirection to a plain address");
    if (fake.calls != 1) return fail(message, capacity, "a plain redirection was followed");
    again(NU_FIXTURE_NEW);
    fake.moved_from = SOURCE;
    fake.moved_to = SOURCE;
    check();
    if (nu.view.state != NU_FAILED || fake.calls != NU_HOPS) return fail(message, capacity, "a redirection in a circle");

    /* An image kept elsewhere is fetched without the token. */
    again(NU_FIXTURE_ELSEWHERE);
    if (!check() || nu.view.state != NU_AVAILABLE || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_READY || fake.with_token[1] ||
        strcmp(fake.asked[1], "https://files.example.net/fw/daylight-app.bin"))
        return fail(message, capacity, "an image kept elsewhere");
    nu.seen = 0;

    /* A wrong byte, a stop, a missing network: nothing is chosen. */
    again(NU_FIXTURE_NEW);
    fake.missing = true;
    if (!check() || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_FAILED || fake.begun || fake.aborted)
        return fail(message, capacity, "a missing image touched the fallback");
    again(NU_FIXTURE_NEW);
    fake.wrong_project = true;
    if (!check() || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_FAILED || fake.begun || fake.aborted)
        return fail(message, capacity, "a wrong project touched the fallback");
    again(NU_FIXTURE_NEW);
    fake.spoil = true;
    if (!check() || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_FAILED || !strstr(nu.view.message, "not the one") ||
        fake.finished || fake.aborted != 1 || nu.seen)
        return fail(message, capacity, "a changed image was chosen");
    again(NU_FIXTURE_NEW);
    fake.stall = true;
    if (!check() || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_FAILED || strcmp(nu.view.message, "Stopped") ||
        fake.finished || fake.aborted != 1 || fake.written != 10000)
        return fail(message, capacity, "stopping a download");
    again(NU_FIXTURE_NEW);
    fake.offline = true;
    if (check() || nu.view.state != NU_FAILED || !strstr(nu.view.message, "Wi-Fi") || fake.calls)
        return fail(message, capacity, "checking without Wi-Fi");
    again("daylight-update 1\nversion 9\n");
    if (!check() || nu.view.state != NU_FAILED || !strstr(nu.view.message, "not a release"))
        return fail(message, capacity, "something that is no release");

    if (!set_source("https://RAW.example.org/new/daylight-update.txt", why, sizeof(why)))
        return fail(message, capacity, "changing the path of the source");
    again(NU_FIXTURE_NEW);
    if (!check() || !fake.with_token[0])
        return fail(message, capacity, "a new path on the same origin lost its token");

    if (!set_source("https://other.example.org/daylight-update.txt", why, sizeof(why)))
        return fail(message, capacity, "changing the source origin");
    again(NU_FIXTURE_NEW);
    if (!check() || fake.with_token[0] || nu.view.token_set)
        return fail(message, capacity, "a changed origin kept the old token");

    if (!set_token("another-fixture-token", why, sizeof(why)) ||
        !set_source("", why, sizeof(why)) ||
        !set_source("https://other.example.org/daylight-update.txt", why, sizeof(why)) ||
        nu.view.token_set)
        return fail(message, capacity, "a removed source kept its token");

#ifndef ESP_PLATFORM
    /* The desktop settings adapter holds writes in RAM, under a test namespace. */
    static const char settings_fixture[] = "dl_update_test";
    update_config_t restored;
    settings_erase(settings_fixture, CONFIG_KEY);
    if (!settings_write(settings_fixture, "source_v1", SOURCE, sizeof(SOURCE)) ||
        !settings_write(settings_fixture, "token_v1", "legacy", sizeof("legacy")))
        return fail(message, capacity, "preparing the old settings");
    load_config(&restored, settings_fixture);
    if (strcmp(restored.source, SOURCE) || restored.token[0] || settings_has(settings_fixture, "token_v1"))
        return fail(message, capacity, "a previous token was reused without a bound origin");
    if (!set_token("fixture-token", why, sizeof(why)) ||
        !settings_write(settings_fixture, CONFIG_KEY, &nu.config, sizeof(nu.config)))
        return fail(message, capacity, "saving origin-bound settings");
    load_config(&restored, settings_fixture);
    if (memcmp(&restored, &nu.config, sizeof(restored)))
        return fail(message, capacity, "loading the source and token together");
    settings_erase(settings_fixture, CONFIG_KEY);
    settings_erase(settings_fixture, "source_v1");
#endif

    /* A plain address never carries the token. */
    if (!set_source("http://192.168.1.20:8000/daylight-update.txt", why, sizeof(why)) ||
        set_token("fixture-token", why, sizeof(why)))
        return fail(message, capacity, "a plain source accepted a token");
    again(NU_FIXTURE_NEW);
    if (!check() || nu.view.state != NU_AVAILABLE || fake.with_token[0] || !start_install(true, NU_AVAILABLE) || nu.view.state != NU_READY ||
        fake.with_token[1])
        return fail(message, capacity, "the token went over a plain address");

    nu.config.source[0] = 0;
    again(NU_FIXTURE_NEW);
    if (check() || !strstr(nu.view.message, "No source")) return fail(message, capacity, "checking without a source");
    if (set_source("example.org/x", why, sizeof(why)) || set_source("https://example.org", why, sizeof(why)) ||
        set_token("two words", why, sizeof(why)))
        return fail(message, capacity, "what may be set");
    snprintf(message, capacity, "netupdate: addresses, signatures, the token's reach, older releases, changed images and stops passed");
    return true;
}

bool netupdate_selftest(char *message, size_t capacity)
{
    netupdate_init();
    if (!try_request()) {
        snprintf(message, capacity, "netupdate: busy");
        return false;
    }
    if (netupdate_busy()) {
        release_request();
        snprintf(message, capacity, "netupdate: busy");
        return false;
    }
    /* Everything the test touches is put back; nothing it sets is kept. */
    const nu_port_t *port = nu.port;
    const uint8_t *key = nu.key;
    nu_view_t view;
    netupdate_view(&view);
    uint32_t seen = nu.seen;
    bool testing = nu.testing;
    update_config_t config = nu.config;
    nu.testing = true;
    nu.self_test = true;
    bool ok = rules(message, capacity);
    nu.self_test = false;
    nu.config = config;
    memset(config.token, 0, sizeof(config.token));
    nu.port = port;
    nu.key = key;
    nu.seen = seen;
    nu.testing = testing;
    LOCK();
    uint32_t revision = nu.view.revision + 1;
    nu.view = view;
    nu.view.revision = revision;
    UNLOCK();
    release_request();
    events_post(EVENT_UPDATE);
    return ok;
}
