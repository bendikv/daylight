#pragma once

#include <stddef.h>
#include <stdio.h>
#include "model.h"
#include "os_stage.h"

void memos_init(void);
void memos_record(void);
void memos_play(void);
void memos_stop(void);
void memos_rescan(void);
void memos_toggle_storage(void);
void memos_chime(void);
// Daily Alarm can save an active recording or temporarily pause playback.
// 0 is visual only. Positive levels are independent of media volume.
enum { MEMOS_ALARM_TIMEOUT_MS = 180000 };
void memos_alarm_start(int volume_percent);
void memos_alarm_cancel(void);
// A sound of at most five seconds made by block, 22.05 kHz mono, on the audio
// worker: block fills out and returns how many samples it made; fewer than
// capacity ends the sound. first is true on the first call. False, and nothing
// plays, while a note is recorded or played or another short sound is on.
bool memos_short_sound(size_t (*block)(int16_t *out, size_t capacity, bool first, int request), int request);
#ifdef CONFIG_DAYLIGHT_EMODOT
// A footfall yields its next audio slot to a tap or recall.
bool memos_paw_step(int request);
#endif
// How many of them the speaker has taken to the end.
unsigned memos_short_sounds(void);
void memos_test_audio(void);
void memos_set_volume(int percent);
// Foreground instruments use the same exclusive codec worker, 22.05 kHz mono.
// Return output samples, or zero to finish. Callbacks run on the worker.
bool memos_stream_start(size_t (*block)(int16_t *, size_t), void (*ended)(bool));
void memos_stream_stop(void);
#if DAYLIGHT_STAGE >= 4
/* Exclusive, foreground microphone using the Voice Notes audio worker. A
   release stops intake and returns features through the caller's callbacks.
   An abort (including system stop/shutdown) discards the result. */
typedef void (*memos_prompt_block_t)(const int16_t *pcm);
typedef void (*memos_prompt_end_t)(bool valid);
bool memos_prompt_start(memos_prompt_block_t block, memos_prompt_end_t done);
enum { MEMOS_PROMPT_ALARM_ACTIVE = 1u };
uint32_t memos_prompt_context(void);
bool memos_prompt_listening(void);
void memos_prompt_stop(bool discard);
#endif
// Waits up to eight seconds for queued work and the recording file to close.
// Success pauses new requests until shutdown or memos_cancel_shutdown().
bool memos_prepare_shutdown(void);
void memos_cancel_shutdown(void);
void memos_select(int direction);
void memos_latest(void);
void memos_delete_selected(void);
bool memos_internal_ready(void);
void memos_status(view_t *view);

// Scans signed 16-bit mono PCM and restores the starting file position.
bool memos_pcm_levels(FILE *file, uint32_t pcm_bytes, unsigned *peak, unsigned *rms);
bool memos_measure_file(FILE *file, uint32_t *duration_ms, unsigned *peak, unsigned *rms);
