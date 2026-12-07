#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* News from outside the page being shown: a card that was put in, a network
   that was joined, a save that finished after its app was left. One line at
   the foot of the screen, over whatever is there. It leaves by itself after
   a few seconds, or as soon as anything is pressed, and a newer line takes
   its place. It takes no touches itself: a button under it still works.
   While the keyboard is open it waits, so that it never covers a key.

   Call from the UI thread. */
typedef enum { TOAST_NOTE, TOAST_WARN } toast_kind_t;
void toast_show(toast_kind_t kind, const char *text);
/* The line on screen or waiting for the keyboard to close; "" when there is none. */
const char *toast_text(void);
void toast_dismiss(void);

/* Background work is running. When it goes on for more than a moment, a short
   yellow line travels along the top edge of the screen until it ends. */
void toast_working(bool busy);
bool toast_working_shown(void);

#ifdef __cplusplus
}
#endif
