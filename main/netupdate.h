#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* New firmware over Wi-Fi.

   The device is told, over USB, the address of a release description: a few
   lines naming an image (version, build, size, SHA-256) under a signature.
   Asked to check, it fetches the description and takes it only when the
   signature fits the public key this firmware was built with
   (main/update_key.h). An image is then fetched into the firmware copy that
   is not running, hashed as it arrives, and chosen for the next start only
   when it is the image that was signed. From there main/update.h applies:
   the first start is a trial, and a start that fails goes back.

   So where the files are kept need not be trusted, only the key. The shell
   asks after Wi-Fi joins and, on EMO-Dot, every six hours thereafter.
   A newer release is offered on Home. An image is fetched only when
   someone says so. The address may be plain HTTP on a home
   network. A token, when one is set, is sent as "Authorization: Bearer" only
   over HTTPS and only to the host of the address that was set, never to a
   host a redirection or the description leads to. For a different build the
   release serial must be higher than the newest installed or recognized one.

   tools/release.py makes the key, signs releases and publishes them. */

enum {
    NU_URL_MOST = 200,   /* an address that is set or named in a description */
    NU_HOP_MOST = 1023,  /* one a redirection gives */
    NU_TOKEN_MOST = 255,
    NU_TEXT_MOST = 700,  /* a description */
    NU_HOPS = 4,
    NU_IMAGE_LEAST = 64 * 1024,
    NU_IMAGE_MOST = 16 * 1024 * 1024
};

typedef enum { NU_IDLE, NU_CHECKING, NU_CURRENT, NU_AVAILABLE, NU_DOWNLOADING, NU_READY, NU_FAILED } nu_state_t;

typedef struct {
    char version[16], build[9];
    uint32_t serial, size; /* serial: when it was released, in seconds; larger is newer */
    uint8_t sha256[32];
    char image[NU_URL_MOST + 1]; /* a name beside the description, or a whole address */
} nu_release_t;

typedef struct {
    nu_state_t state;
    uint32_t revision; /* goes up whenever anything here changes */
    bool source_set, token_set, plain; /* plain: the address is HTTP, not HTTPS */
    char host[64];
    char version[16], build[9]; /* this firmware */
    nu_release_t offer;         /* from NU_CURRENT on: what the source holds */
    uint32_t received;          /* bytes of the image so far */
    char message[160];          /* why it failed, or why it will not start */
} nu_view_t;

void netupdate_init(void);
void netupdate_view(nu_view_t *out);
/* "" forgets it. False with the reason when the address is not one it can use. */
bool netupdate_set_source(const char *url, char *why, size_t capacity);
bool netupdate_set_token(const char *token, char *why, size_t capacity);
/* Each starts work in the background and returns at once; the view and
   EVENT_UPDATE tell how it goes. False when it did not start (the view's
   message says why). power_ok: on a charger, or enough battery to finish. */
bool netupdate_check(void);
bool netupdate_install(bool power_ok);
/* From NU_CURRENT: fetches the release that is already running into the other
   copy, as a repair or a test of the whole path. Only the console asks. */
bool netupdate_reinstall(bool power_ok);
void netupdate_cancel(void);
bool netupdate_busy(void);
const char *netupdate_state_name(nu_state_t state);
/* "state=available source=example.org token=set mine=0.9.0/1a2b3c4d offer=0.9.1/5e6f7a8b serial=... size=... received=..." */
void netupdate_report(char *out, size_t capacity);
/* The rules above, on any machine, against releases signed for the tests. */
bool netupdate_selftest(char *message, size_t capacity);

/* ---- the rules, kept apart so they can be tested ---- */
bool nu_url_ok(const char *url);
bool nu_same_host(const char *a, const char *b);
/* Where a description at source keeps the image it names. */
bool nu_resolve(const char *source, const char *image, char *out, size_t capacity);
/* Where a redirection from current to location leads; false when it will not go there. */
bool nu_follow(const char *current, const char *location, char *out, size_t capacity);
/* Reads a description and checks its signature against key (65 bytes: 04, X, Y). */
bool nu_parse(const char *text, size_t length, const uint8_t *key, nu_release_t *out, char *why, size_t capacity);

/* ---- what it needs from the device, replaceable for the tests ---- */
typedef bool (*nu_sink_t)(void *context, const void *data, size_t size);
typedef struct {
    /* One request, no redirection followed. Returns the HTTP status; the body
       goes to sink only with 200, and at most `most` bytes of it. With a
       redirection, location is where. 0: no answer, a sink that said stop, or
       too long a body; why may say which. */
    int (*get)(const char *url, const char *token, size_t most, nu_sink_t sink, void *context, char *location,
               size_t location_capacity, char *why, size_t capacity);
    bool (*begin)(size_t size, char *why, size_t capacity);
    bool (*write)(const void *data, size_t size);
    bool (*finish)(char *why, size_t capacity);
    void (*abort)(void);
    void (*spawn)(void (*job)(void));
    bool (*online)(void);
} nu_port_t;
const nu_port_t *netupdate_device_port(void);
void netupdate_task_unavailable(void);

/* ---- for the simulator's tests ---- */
void netupdate_test_port(const nu_port_t *port);                    /* NULL: the machine's own */
void netupdate_test_identity(const char *version, const char *build); /* NULL: its own */
void netupdate_test_key(const uint8_t *key);                        /* NULL: the real one */
void netupdate_test_reset(void);                                    /* idle, nothing set, nothing kept */
/* On the desktop a job waits here until the test runs it. */
bool netupdate_test_run(void);
/* count bytes, from byte `from`, of the image the test releases name. */
void nu_fixture_image(uint8_t *out, size_t from, size_t count, bool older);

#ifdef __cplusplus
}
#endif
