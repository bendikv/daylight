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
size_t fidget_pcm(int16_t *out,size_t count,bool first,int request);
#ifdef __cplusplus
}
#endif
