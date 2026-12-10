#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { BROWSER_APP_ID = 74 };

/* USB diagnostics use the same navigation, fetch and reader as the app. */
bool browser_open_address(const char *address);
bool browser_submit_address(const char *entry);
bool browser_open_sample(void);
bool browser_save_current(void);
bool browser_open_saved(const char *key);
bool browser_reveal_image(unsigned ordinal);
bool browser_check_open_viewer(unsigned ordinal);
bool browser_check_close_viewer(void);
bool browser_check_swipe_viewer(int direction);
bool browser_check_slide(char *message, size_t capacity);
bool browser_check_viewer(char *message, size_t capacity);
bool browser_toggle_bookmark(void);
void browser_report(char *message, size_t capacity);
/* Exercise the normal touch path on a temporary document under the display lock. */
bool browser_check_scroll(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
