#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
// UI producer and single 22.05 kHz mono audio worker.
void fidget_note(int tone,bool quiet);
void fidget_silence(void);
bool fidget_pending(void);
// Request 0 plays queued notes. A Home request of 60..65 starts a friend
// call on the first block only. Use -60..-65 for Quiet. Off skips the request.
size_t fidget_pcm(int16_t *out,size_t count,bool first,int request);
#ifdef __cplusplus
}
#endif
