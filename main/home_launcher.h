#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "model.h"

/* All calls run on the LVGL thread or with the display lock held. */
bool home_launcher_classic(void);
/* classic draws the clock-and-focus page into the container it is given, and
   is called with NULL just before that container is deleted. */
void home_launcher_open(lv_obj_t *screen, void (*launch)(uint8_t), void (*repaint)(void), const view_t *view,
                        void (*classic)(lv_obj_t *page));
void home_launcher_update(const view_t *view);
void home_launcher_close(void);
void home_launcher_leave(void);
void home_launcher_first(void);
void home_launcher_edit(void);
bool home_launcher_back(void);
/* True while Home is being edited. */
bool home_launcher_editing(void);
bool home_launcher_pin_guest(const char *id,const char *title,const char *hash);
/* Times the repaints of this page dragged across the screen towards the next
   one, and leaves it showing. Display lock held, Home showing. */
bool home_launcher_swipe_times(unsigned page,uint32_t *mean_us,uint32_t *worst_us,uint32_t (*now_us)(void));
bool home_launcher_check(char *summary, size_t capacity);
#ifdef __cplusplus
}
#endif
