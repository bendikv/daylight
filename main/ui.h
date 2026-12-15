#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "model.h"
#include "os_stage.h"
#include <stddef.h>

/* Call while holding the display lock (or on the simulator's LVGL thread). */
void ui_init(void (*dispatch)(action_t));
void ui_render(const view_t *view);
/* The side button: Quick controls on Home, Back everywhere else. */
void ui_system_button(void);
/* Quick controls: opens them, or from them goes Home. */
void ui_system_controls(void);
#if DAYLIGHT_STAGE >= 4
bool ui_visits_ready(void);
void ui_invite_dock(bool visible);
struct _lv_obj_t;
struct _lv_obj_t *ui_classic_care(struct _lv_obj_t *stage);
#endif
#ifdef CONFIG_DAYLIGHT_EMODOT
struct round_wallpaper;
struct round_wallpaper ui_round_wallpaper(void);
#endif
/* Simulate a new start for update checks. The next Wi-Fi connection is
   due for a check. A saved EMO-Dot reminder survives the restart. */
void ui_update_offer_reset(void);
/* The language was changed from outside Settings: what is showing is built again. */
void ui_language_changed(void);
/* The owner's Home becomes HOME_SCENIC or HOME_CARDS (home_launcher.h) and is
   drawn again when it is showing. False when the choice could not be kept. */
bool ui_home_style(int style);
/* The device's checks were written for the Home of cards: while this is on
   they find it, whatever the owner chose. Display lock held. */
void ui_home_for_checks(bool cards);
/* Shows the lock screen when a PIN is set (lock.h): at start, when the display
   has turned itself off, from Quick controls. */
void ui_lock(void);

bool ui_check_launch(unsigned id);
#if DAYLIGHT_STAGE >= 4 && defined(ESP_PLATFORM)
bool ui_check_visit(const char *cmd, char *reply, size_t size);
bool ui_check_duel(const char *cmd, char *reply, size_t size);
#endif
/* The Library number of what is showing; 0 for Home's own pages without one. */
unsigned ui_showing_app(void);
/* The app that was left for Home and waits out of sight, or 0. */
unsigned ui_kept_app(void);
/* Closes it: the display is going dark, or a check is about to use the apps. */
void ui_release_kept(void);
void ui_pin_sd_app(const char *id, const char *title, const char *hash);

/* Call under the display lock from Home while audio is idle. */
bool ui_check_core(char *summary, size_t capacity);
