#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The one on-screen keyboard. It takes the whole 320x240 screen while open, so
   the keys can be 32 pixels wide and up to 43 tall, and every app gets the same
   behaviour:

   - a key is typed when the finger lifts, so sliding to the neighbour first
     corrects a miss, and sliding up out of the keys cancels;
   - the pressed key is shown enlarged above the finger;
   - holding a key types the small character in its corner (digits on the top
     row, punctuation below), without changing page;
   - Shift is for one letter; a second tap locks capitals;
   - holding Erase repeats and then speeds up;
   - dragging along the space bar moves the cursor;
   - the globe key changes the letters between English and Russian; the choice
     is remembered. On the Russian page holding е types ё and holding ь types ъ,
     and a longer hold of е types its digit;
   - the limit is in bytes, the room the app has: a Russian letter takes two;
   - fields that only take numbers, addresses, times, dates, sums or hex get a
     pad with large keys instead of letters. */

typedef enum {
    KEYS_TEXT,     /* letters, with digits and symbols one hold or one page away */
    KEYS_SENTENCE, /* as KEYS_TEXT, starting each sentence with a capital */
    KEYS_URL,      /* letters with / - . : in the bottom row and no space bar */
    KEYS_DIGITS,   /* 0-9 */
    KEYS_NUMBER,   /* 0-9 . - */
    KEYS_ADDRESS,  /* 0-9 . */
    KEYS_TIME,     /* 0-9 : */
    KEYS_DATE,     /* 0-9 - */
    KEYS_MATH,     /* 0-9 . + - * / % ( ) */
    KEYS_HEX,      /* 0-9 a-f */
    KEYS_OFFSET    /* 0-9 : + -, for a UTC offset */
} keyboard_kind_t;

/* text is NULL when the user cancelled. It is only valid during the call. The
   keyboard stays open: redraw the owner to leave it, or call keyboard_message()
   to explain why the text was not accepted. */
typedef void (*keyboard_done_t)(const char *text, void *context);

typedef struct {
    const char *title;  /* what is being entered */
    const char *value;  /* text to start from, or NULL */
    const char *hint;   /* shown while the field is empty, or NULL */
    const char *accept; /* label of the confirming button; "Done" when NULL */
    size_t limit;       /* most characters accepted */
    keyboard_kind_t kind;
    bool secret;    /* masked, with a Show / Hide button; wiped on close */
    bool multiline; /* Enter starts a new line instead of confirming */
    bool clear_button; /* Offer a one-tap way to replace a prefilled value. */
    keyboard_done_t done;
    void *context;
} keyboard_t;

/* Opens the keyboard for an app. It closes by itself when owner is cleaned or
   deleted. Returns the text field, or NULL when memory ran out. */
lv_obj_t *keyboard_open(lv_obj_t *owner, const keyboard_t *request);
void keyboard_close(void);
/* Performs the same cancellation as Cancel. Returns false if already closed. */
bool keyboard_cancel(void);
bool keyboard_is_open(void);
/* The text typed so far; "" when closed. */
const char *keyboard_text(void);
/* The letters the keyboard opens with, as its language key chooses them:
   Russian or English. Settings > Language sets them along with the texts. */
void keyboard_letters(bool russian);
/* Replaces the title with a notice until the next key. */
void keyboard_message(const char *message);

/* Keys that are not characters, for keyboard_key_point(). */
enum {
    KEYBOARD_SHIFT = 1, KEYBOARD_ERASE, KEYBOARD_SYMBOLS, KEYBOARD_MORE, KEYBOARD_LETTERS,
    KEYBOARD_ENTER, KEYBOARD_LEFT, KEYBOARD_RIGHT, KEYBOARD_LANGUAGE
};
/* Where a key of the page now showing is on screen; a letter is named by its
   Unicode number. Checks and tests use it to type through the real touch path. */
bool keyboard_key_point(uint32_t key, lv_point_t *centre);
bool keyboard_selftest(char *message, size_t capacity);
/* Types through the installed pointer and leaves the screen as it was. The
   caller holds the display lock. */
bool keyboard_devicecheck(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
