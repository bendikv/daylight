#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum {
    MEMO_RATE = 22050,
    MEMO_LAST_NUMBER = 9999999,
    MEMO_INTERNAL_SECONDS = 60,
    MEMO_CARD_SECONDS = 30 * 60,
    MEMO_INTERNAL_BYTES = MEMO_INTERNAL_SECONDS * MEMO_RATE * sizeof(int16_t),
    MEMO_CARD_BYTES = MEMO_CARD_SECONDS * MEMO_RATE * sizeof(int16_t),
};

typedef struct {
    char riff[4]; uint32_t riff_size;
    char wave_fmt[8]; uint32_t fmt_size;
    uint16_t encoding, channels; uint32_t rate, byte_rate;
    uint16_t alignment, bits;
    char data[4]; uint32_t bytes;
} memo_wav_t;

memo_wav_t memo_wav_header(uint32_t bytes);
bool memo_wav_valid(memo_wav_t header);

typedef enum { MEMO_ARCHIVE_ABSENT, MEMO_ARCHIVE_READY, MEMO_ARCHIVE_OCCUPIED, MEMO_ARCHIVE_IO } memo_archive_state_t;

/* Try an existing archive, or create it when explicitly requested. */
memo_archive_state_t memo_archive_open(const char *directory, bool create);
/* Call archive operations while holding the SD volume lock. */
FILE *memo_archive_begin(const char *directory, int floor, int *number);
bool memo_archive_finish(const char *directory, FILE *file, int number, uint32_t bytes);
bool memo_archive_recover(const char *directory, unsigned *saved);
/* The payload follows a regular WAV header with a Daylight JUNK chunk. */
bool memo_archive_read_header(FILE *file, uint32_t *bytes);
