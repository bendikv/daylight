#include "crashlog.h"
#include "settings.h"
#include <stdio.h>
#include <string.h>

static const char area[] = "dl_crash";
static crashlog_state_t state;
static bool safe, faulted, settled;

bool crashlog_begin(crashlog_state_t *s, bool fault, const crash_t *record)
{
    if (s->count > CRASHLOG_RECORDS) s->count = 0;
    uint32_t ended = s->boots;
    ++s->boots;
    if (!fault) {
        /* Switched off, restarted on purpose, or updated: not a failure. */
        s->failed_starts = 0;
        return false;
    }
    crash_t entry = {0};
    if (record) entry = *record;
    entry.boot = ended;
    entry.reason[sizeof(entry.reason) - 1] = 0;
    entry.build[sizeof(entry.build) - 1] = 0;
    memmove(s->last + 1, s->last, sizeof(s->last) - sizeof(s->last[0]));
    s->last[0] = entry;
    if (s->count < CRASHLOG_RECORDS) ++s->count;
    /* With no note there is no telling how long it ran: counted as early. */
    bool early = !record || record->uptime_s < CRASHLOG_EARLY_S;
    if (!early) s->failed_starts = 0;
    else if (s->failed_starts < 255) ++s->failed_starts;
    return s->failed_starts >= CRASHLOG_SAFE_AFTER;
}

static const char *reset_name(unsigned reset);

void crashlog_line(const crash_t *c, char *out, size_t capacity)
{
    int used = snprintf(out, capacity, "boot=%lu up=%lus app=%u reset=%s core=%u build=%s pc=0x%08lx trace=",
                        (unsigned long)c->boot, (unsigned long)c->uptime_s, (unsigned)c->app, reset_name(c->reset),
                        (unsigned)c->core, c->build[0] ? c->build : "?", (unsigned long)c->pc);
    for (unsigned i = 0; i < CRASHLOG_TRACE && c->trace[i] && used > 0 && (size_t)used < capacity; ++i)
        used += snprintf(out + used, capacity - (size_t)used, "%s0x%08lx", i ? "," : "", (unsigned long)c->trace[i]);
    if (used > 0 && (size_t)used < capacity)
        snprintf(out + used, capacity - (size_t)used, " reason=%s", c->reason[0] ? c->reason : "unknown");
}

bool crashlog_safe_start(void) { return safe; }
bool crashlog_restarted_by_fault(void) { return faulted; }
unsigned crashlog_count(void) { return state.count; }
bool crashlog_get(unsigned n, crash_t *out)
{
    if (n >= state.count) return false;
    *out = state.last[n];
    return true;
}

bool crashlog_selftest(char *message, size_t capacity)
{
#define NEED(condition, text) if (!(condition)) { snprintf(message, capacity, "Crash log: %s", text); return false; }
    crashlog_state_t s = {0};
    crash_t early = {.uptime_s = 12, .pc = 0x42001234, .app = 21, .reason = "LoadProhibited"};
    crash_t late = {.uptime_s = 900, .reason = "Task watchdog"};
    NEED(!crashlog_begin(&s, false, NULL) && s.boots == 1 && !s.count, "a clean start records nothing");
    NEED(!crashlog_begin(&s, true, &early) && s.count == 1 && s.failed_starts == 1 && s.last[0].boot == 1,
         "a fault is recorded against the start it ended");
    NEED(!crashlog_begin(&s, true, NULL) && s.failed_starts == 2 && s.count == 2 && s.last[1].pc == 0x42001234,
         "a fault with no note counts as early, and the newest record is first");
    NEED(crashlog_begin(&s, true, &early) && s.failed_starts == 3, "the third early fault in a row asks for a safe start");
    NEED(!crashlog_begin(&s, false, NULL) && !s.failed_starts && s.count == 3, "a clean restart clears the count and keeps the records");
    NEED(!crashlog_begin(&s, true, &early) && !crashlog_begin(&s, true, &late) && !s.failed_starts,
         "a fault after the first minute is not a failed start");
    NEED(s.count == CRASHLOG_RECORDS && !strcmp(s.last[0].reason, "Task watchdog") && s.last[3].boot == 2,
         "four records are kept, the oldest dropped");
    char line[224];
    crash_t shown = early;
    shown.boot = 7;
    shown.trace[0] = 0x42001234;
    shown.trace[1] = 0x42005678;
    snprintf(shown.build, sizeof(shown.build), "1a2b3c4d");
    crashlog_line(&shown, line, sizeof(line));
    NEED(strstr(line, "boot=7 up=12s app=21") && strstr(line, "build=1a2b3c4d pc=0x42001234 trace=0x42001234,0x42005678 reason=LoadProhibited"),
         "a record prints as one line");
    snprintf(message, capacity, "Crash log passed: records, order, early faults and the safe start.");
    return true;
#undef NEED
}

#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xtensa_context.h"

/* The note: memory the processor keeps through a restart, though not through
   a loss of power. magic says it was written by a start of this firmware. */
enum { MAGIC = 0xDA71C0DE };
typedef struct {
    uint32_t magic, uptime_s;
    uint16_t app;
    uint8_t panicked, core;
    uint32_t pc, trace[CRASHLOG_TRACE];
    char reason[40];
    char build[12];
} note_t;
static RTC_NOINIT_ATTR note_t note;

static const char *reset_name(unsigned reset)
{
    switch (reset) {
    case ESP_RST_POWERON: return "power";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt-watchdog";
    case ESP_RST_TASK_WDT: return "task-watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "sleep";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_CPU_LOCKUP: return "lockup";
    default: return "unknown";
    }
}

static void copy_text(char *to, size_t capacity, const char *from)
{
    size_t n = 0;
    for (; from && from[n] && n + 1 < capacity; ++n) to[n] = from[n] >= 32 && from[n] < 127 ? from[n] : ' ';
    to[n] = 0;
}

/* The two ways down. Both are reached with the rest of the system stopped:
   they write to the note and nothing else. */
void __real_esp_panic_handler(panic_info_t *info);
void __real_esp_system_abort(const char *details) __attribute__((noreturn));

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    if (note.magic == MAGIC && !note.panicked) {
        note.panicked = 1;
        note.core = (uint8_t)info->core;
        note.pc = (uint32_t)(uintptr_t)info->addr;
        /* An assertion has already left its own words. */
        if (!note.reason[0]) copy_text(note.reason, sizeof(note.reason), info->reason ? info->reason : info->description);
        const XtExcFrame *frame = info->frame;
        if (frame) {
            esp_backtrace_frame_t at = {.pc = (uint32_t)frame->pc, .sp = (uint32_t)frame->a1, .next_pc = (uint32_t)frame->a0, .exc_frame = frame};
            unsigned n = 0;
            note.trace[n++] = esp_cpu_process_stack_pc(at.pc);
            while (n < CRASHLOG_TRACE && at.next_pc && esp_backtrace_get_next_frame(&at))
                note.trace[n++] = esp_cpu_process_stack_pc(at.pc);
        }
    }
    __real_esp_panic_handler(info);
}

void __wrap_esp_system_abort(const char *details)
{
    if (note.magic == MAGIC && !note.reason[0]) copy_text(note.reason, sizeof(note.reason), details);
    __real_esp_system_abort(details);
}

static void this_build(char *out, size_t capacity)
{
    char hash[17] = "";
    esp_app_get_elf_sha256(hash, sizeof(hash));
    snprintf(out, capacity, "%.8s", hash);
}

void crashlog_start(void)
{
    esp_reset_reason_t why = esp_reset_reason();
    bool fault = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
                 why == ESP_RST_BROWNOUT || why == ESP_RST_CPU_LOCKUP;
    bool noted = note.magic == MAGIC && note.uptime_s < 400u * 24 * 3600;
    if (!settings_read(area, "log_v1", &state, sizeof(state))) memset(&state, 0, sizeof(state));
    crash_t record = {.reset = (uint8_t)why};
    if (noted) {
        record.uptime_s = note.uptime_s;
        record.app = note.app;
        memcpy(record.build, note.build, sizeof(record.build));
        if (note.panicked) {
            record.core = note.core;
            record.pc = note.pc;
            memcpy(record.trace, note.trace, sizeof(record.trace));
        }
        memcpy(record.reason, note.reason, sizeof(record.reason));
    }
    /* The task watchdog comes down without words of its own. */
    if (why == ESP_RST_TASK_WDT) copy_text(record.reason, sizeof(record.reason), "A task kept a processor for 10 s");
    if (!record.reason[0]) copy_text(record.reason, sizeof(record.reason), reset_name(why));
    faulted = fault;
    safe = crashlog_begin(&state, fault, noted ? &record : NULL);
    /* Without a note the record still says which kind of reset it was. */
    if (fault && !noted) {
        state.last[0].reset = (uint8_t)why;
        copy_text(state.last[0].reason, sizeof(state.last[0].reason), reset_name(why));
    }
    /* The count of starts is written when the store next writes anyway; a
       record of a fault is written now. */
    settings_write(area, "log_v1", &state, sizeof(state));
    if (fault) settings_flush();
    memset(&note, 0, sizeof(note));
    this_build(note.build, sizeof(note.build));
    note.magic = MAGIC;
}

void crashlog_beat(uint32_t uptime_s, unsigned app)
{
    note.uptime_s = uptime_s;
    note.app = (uint16_t)app;
    /* This start has lasted: the next one is an ordinary one. */
    if (!settled && uptime_s >= CRASHLOG_EARLY_S) {
        settled = true;
        if (state.failed_starts) {
            state.failed_starts = 0;
            settings_write(area, "log_v1", &state, sizeof(state));
        }
    }
}

void crashlog_report(char *out, size_t capacity)
{
    char build[12];
    this_build(build, sizeof(build));
    snprintf(out, capacity, "boots=%lu records=%u failed_starts=%u safe=%d last_reset=%s build=%s",
             (unsigned long)state.boots, (unsigned)state.count, (unsigned)state.failed_starts, safe,
             reset_name(esp_reset_reason()), build);
}

void crashlog_clear(void)
{
    uint32_t boots = state.boots;
    memset(&state, 0, sizeof(state));
    state.boots = boots;
    settings_write(area, "log_v1", &state, sizeof(state));
    settings_flush();
}

void crashlog_test(const char *kind)
{
    settings_flush();
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!strcmp(kind, "hang")) {
        /* Keeps a processor to itself: the task watchdog has to notice. */
        for (volatile uint32_t spin = 0;; ++spin) {}
    }
    if (!strcmp(kind, "assert")) {
        esp_system_abort("crash test: assertion");
    }
    /* A read through a null pointer. */
    volatile uint32_t *nowhere = NULL;
    volatile uint32_t value = *nowhere;
    (void)value;
    for (;;) {}
}
#else
static const char *reset_name(unsigned reset)
{
    return reset == 4 ? "panic" : reset == 6 ? "task-watchdog" : "unknown";
}
void crashlog_start(void) { state.boots = 1; }
void crashlog_beat(uint32_t uptime_s, unsigned app) { (void)uptime_s; (void)app; (void)settled; }
void crashlog_report(char *out, size_t capacity) { snprintf(out, capacity, "boots=%lu records=0", (unsigned long)state.boots); }
void crashlog_clear(void) { memset(&state, 0, sizeof(state)); }
void crashlog_test(const char *kind) { (void)kind; (void)area; }
#endif
