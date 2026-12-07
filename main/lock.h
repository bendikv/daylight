#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A PIN to open the device, off until one is set in Settings.

   When a PIN is set, the device shows the lock screen when it starts, when
   the display has turned itself off, and when Lock is chosen in Quick
   controls. The lock screen covers everything and takes every touch. Behind
   it the device goes on as before: the clock, a timer, an alarm (which can
   be dismissed without the PIN) and the radios.

   The PIN is 4 to 8 digits. What is kept is not the PIN but a salted hash of
   it. Five wrong tries are free; after that each wrong try costs a wait: 30 s,
   1, 2 and 5 minutes, then 15 minutes each time. The count is kept across
   restarts.

   What this is not: the settings memory and the notes are not encrypted on
   this board, so the lock stops someone holding the device, not someone who
   reads its flash over USB. A forgotten PIN is removed, with every other
   setting, by erasing the settings memory over USB. */

enum { LOCK_PIN_LEAST = 4, LOCK_PIN_MOST = 8, LOCK_FREE_TRIES = 5 };
typedef enum { LOCK_RIGHT, LOCK_WRONG, LOCK_WAIT } lock_answer_t;

bool lock_enabled(void);
/* 4 to 8 digits. */
bool lock_pin_ok(const char *pin);
/* Sets the PIN and with it the lock. False when the PIN is not acceptable. */
bool lock_set(const char *pin);
/* Compares pin with the one set. A wrong one is counted; LOCK_WAIT when a
   wait is running, and then nothing was compared. */
lock_answer_t lock_try(const char *pin);
/* Seconds until the next try is taken; 0 when one may be made now. */
unsigned lock_wait_s(void);
/* Forgets the PIN and opens the device. Call after lock_try said LOCK_RIGHT. */
void lock_clear(void);

/* ---- the lock screen; UI thread ---- */
bool lock_locked(void);
/* Shows the lock screen when a PIN is set. */
void lock_engage(void);
/* lock_try, and the lock screen goes when the PIN is right. */
lock_answer_t lock_open(const char *pin);
/* The time and the battery shown on the lock screen. percent < 0: unknown. */
void lock_refresh(bool clock_valid, int hour, int minute, int percent);

/* Where a key of the lock screen is: '0' to '9', or 'x' for Erase. */
bool lock_key_point(char key, lv_point_t *centre);
/* The rules above, on any machine. Leaves the PIN and the lock as they were. */
bool lock_selftest(char *message, size_t capacity);
/* On the device, in two steps, with a PIN that is never written to the
   settings memory. begin: false when the owner has set a PIN (nothing is
   done then) or the lock would not take one. finish: types a wrong PIN and
   the right one on the lock screen through the installed pointer, and takes
   the PIN away again whatever happened. The caller holds the display lock. */
bool lock_devicecheck_begin(char *message, size_t capacity);
bool lock_devicecheck_finish(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
