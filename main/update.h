#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* New firmware without a way to lose the old one.

   The flash holds two copies of Daylight. An update is written to the copy
   that is not running, checked whole (its length, its checksum, that it is
   Daylight for this processor), and only then chosen for the next start. The
   running copy is never written to.

   The first start of new firmware is a trial. If it faults, hangs or is
   switched off before it has run for half a minute, the boot loader starts
   the old copy again and the new one is marked bad. After half a minute the
   new copy confirms itself and becomes the one to keep.

   On a device whose flash was laid out before there were two copies, every
   call here says so and changes nothing. */

enum { UPDATE_TRIAL_S = 30, EMODOT_IMAGE_MAX = 0x290000 };
/* False on the previous EMO-Dot single application layout. */
bool update_slots_ready(void);

/* "running=ota_0 state=confirmed version=0.9.0 other=ota_1:0.9.0 room=2555904" */
void update_report(char *out, size_t capacity);
/* Starts receiving size bytes into the other copy. False with the reason. */
bool update_begin(size_t size, char *why, size_t capacity);
bool update_write(const void *data, size_t size);
/* All bytes are in: checks them and chooses the new copy for the next start. */
bool update_finish(char *why, size_t capacity);
void update_abort(void);
/* Chooses the other copy for the next start after verifying its image and confirmed state. */
bool update_back(char *why, size_t capacity);
/* From the main loop: confirms a trial start once it has lasted. True the one time it does. */
bool update_beat(uint32_t uptime_s);
/* True while this start is a trial of new firmware. */
bool update_on_trial(void);

#ifdef __cplusplus
}
#endif
