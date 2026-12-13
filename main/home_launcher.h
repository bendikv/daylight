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
/* Two Homes, and the owner's choice between them is kept. Scenic: a first
   page the shell draws over the whole screen, then shelves of apps. Cards:
   the clock card, pages of tiles the owner arranges, a page of controls. A
   finger held on a scenic page, or Home style on the cards' last page, opens
   the choice. EMO-Dot inserts Games after the first page of either style. */
enum { HOME_SCENIC, HOME_CARDS };
int home_launcher_style(void);
/* The page showing, counted from 0. */
unsigned home_launcher_page(void);
bool home_launcher_set_style(int style);
/* True when Home is to be drawn scenic now: that style, and its pages showing. */
bool home_launcher_scenic(void);
/* A finger held on a page opens the choice of Home or, in Cards, the editor,
   unless it is the first page and held takes it: true when the finger at
   that point was for something on the page. */
void home_launcher_on_hold(bool (*held)(lv_point_t point));
/* The checks were written for the cards: they see those whatever is kept. */
void home_launcher_cards_only(bool on);
/* "WED 9 DEC" for the day in the view; nothing while the clock is not set. */
void home_launcher_date(const view_t *view, char *out, size_t capacity);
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
