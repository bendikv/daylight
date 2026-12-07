#pragma once
#include "instruments.h"
#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    uint32_t rate, offset, bytes;
    uint16_t channels;
} instrument_wav_t;

bool instrument_wav_open(const char *path, instrument_wav_t *wav);
bool instrument_audio_start(unsigned id, const char *path, uint32_t generation, uint32_t start, int bpm, int beats);
void instrument_audio_tempo(int bpm, int beats);
void instrument_audio_stop(void);
typedef struct { bool active, failed, finished; uint32_t elapsed; } instrument_audio_status_t;
instrument_audio_status_t instrument_audio_status(void);
bool instrument_audio_test(void);

const char *instrument_dir(void);
bool instrument_output_path(char *path, size_t cap, const char *prefix, const char *ext);
bool instrument_find_file(const char *ext, const char *previous, int step, char *out, size_t cap, uint32_t *generation, bool (*keep)(unsigned), unsigned token);
bool instrument_read_begin(const char *path, uint32_t generation);
void instrument_read_end(const char *path,uint32_t generation);
void instrument_save_int(const char *key, int value);
int instrument_load_int(const char *key, int fallback);

lv_obj_t *instrument_label(lv_obj_t *p,int x,int y,int w,const char *s);
lv_obj_t *instrument_button(lv_obj_t *p,int x,int y,int w,const char *s,lv_event_cb_t cb,int cmd);
void instrument_media_open(unsigned id, lv_obj_t *p);
void instrument_media_close(void);
void instrument_image_open(unsigned id, lv_obj_t *p);
void instrument_image_close(void);
bool instrument_image_test(void);
typedef void (*instrument_pick_cb)(const char *full_path,uint32_t generation);
void instrument_browse(lv_obj_t *parent,instrument_pick_cb accept);
