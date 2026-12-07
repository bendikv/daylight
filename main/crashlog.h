#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What went wrong the last times the device restarted itself, kept across
   restarts, and a guard against a start that keeps failing.

   While it runs, the device notes in memory that survives a restart how long
   it has been up and which app is showing. When the processor faults, an
   assertion fails or a watchdog fires, the reason, the address and the chain
   of calls are added to that note on the way down. Nothing is written to the
   flash until the next start, which turns the note into a record. The last
   four records are kept.

   A start is counted as failed when it ended in a fault within its first
   minute. After three in a row the next start is a safe one: the parts that
   read what may be broken or bring up what may be at fault are left out
   (the card, Wi-Fi, the saved Home layout), so the device can be reached and
   put right. A start that lasts a minute clears the count. */

enum { CRASHLOG_RECORDS = 4, CRASHLOG_TRACE = 8, CRASHLOG_EARLY_S = 60, CRASHLOG_SAFE_AFTER = 3 };

typedef struct {
    uint32_t boot;                  /* which start it happened in, counted from the first */
    uint32_t uptime_s;              /* how long that start had lasted */
    uint32_t pc;                    /* where the processor was; 0 when unknown */
    uint32_t trace[CRASHLOG_TRACE]; /* the calls that led there, innermost first; 0 ends it */
    uint16_t app;                   /* the app that was showing; 0 for Home or unknown */
    uint8_t reset;                  /* esp_reset_reason_t */
    uint8_t core;
    char reason[40];
    char build[12];                 /* the firmware it happened in: the start of its ELF hash */
} crash_t;

/* Call once, after settings_init and before anything that a safe start skips. */
void crashlog_start(void);
/* True when this start leaves out the card, Wi-Fi and the saved Home layout. */
bool crashlog_safe_start(void);
/* True when the start before this one ended in a fault. */
bool crashlog_restarted_by_fault(void);
/* From the main loop, about once a second: costs two writes to memory. */
void crashlog_beat(uint32_t uptime_s, unsigned app);
/* Records kept, newest first. */
unsigned crashlog_count(void);
bool crashlog_get(unsigned n, crash_t *out);
/* "boots=12 records=1 failed_starts=0 safe=0 last_reset=restart build=1a2b3c4d" */
void crashlog_report(char *out, size_t capacity);
/* One record as a line: "boot=11 up=42s app=21 reset=panic core=0 build=1a2b3c4d pc=0x4200abcd trace=0x...,0x... reason=LoadProhibited" */
void crashlog_line(const crash_t *record, char *out, size_t capacity);
void crashlog_clear(void);
/* For the console: ends this start in a fault of the named kind. Does not return. */
void crashlog_test(const char *kind);
/* The rules above, on any machine. */
bool crashlog_selftest(char *message, size_t capacity);

/* ---- the rules, kept apart from the device so they can be tested ---- */
typedef struct {
    uint8_t count;
    uint8_t failed_starts;
    uint8_t reserved[2];
    uint32_t boots;
    crash_t last[CRASHLOG_RECORDS];
} crashlog_state_t;
/* A start has begun. fault says the one before ended in a fault, described by
   record when one was noted (NULL otherwise). Returns true for a safe start. */
bool crashlog_begin(crashlog_state_t *state, bool fault, const crash_t *record);

#ifdef __cplusplus
}
#endif
