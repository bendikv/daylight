#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The one settings store. Everything Daylight remembers across a restart goes
   through here: the shell's preferences, the Home layout, each app's choices
   and where an app was left.

   - A value is named by an area (one per module, at most 15 characters) and a
     key. A key's name ends in its version ("pages_v2"): a new layout gets a
     new key and the old one is read once to migrate.
   - A value is typed by its size: reading with another size fails, so a
     structure that changed is never read as if it had not.
   - Writing never touches the flash. The value is kept in memory, readers see
     it at once, and it is written after it has been quiet for a moment, so
     ten taps on a + button are one write and the screen never waits for one.
     settings_flush() writes everything now: before power off, or when a value
     must not be lost.

   The store is the device's NVS memory, which is not encrypted on this
   board. On the desktop build values simply live as long as the program. */

/* How many bytes key holds, copied to value; 0 when missing or larger than capacity. */
size_t settings_load(const char *area, const char *key, void *value, size_t capacity);
/* True when key holds exactly size bytes, now in value. */
bool settings_read(const char *area, const char *key, void *value, size_t size);
bool settings_write(const char *area, const char *key, const void *value, size_t size);
bool settings_erase(const char *area, const char *key);
bool settings_has(const char *area, const char *key);
int32_t settings_int(const char *area, const char *key, int32_t fallback);
bool settings_set_int(const char *area, const char *key, int32_t value);

void settings_init(void);
/* From the main loop: writes what has been quiet long enough. */
void settings_service(void);
/* Writes everything waiting. False when the flash refused something. */
bool settings_flush(void);
unsigned settings_waiting(void);
bool settings_selftest(char *message, size_t capacity);
/* On the device: writes scratch keys to the settings memory, reads them back
   from the flash and erases them. No other key is touched. */
bool settings_devicecheck(char *message, size_t capacity);

/* Where an app was left, to open it there again. */
bool resume_load(unsigned app, void *state, size_t size);
void resume_save(unsigned app, const void *state, size_t size);

#ifdef __cplusplus
}
#endif
