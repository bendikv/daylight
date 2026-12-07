#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The status icons: USB, Wi-Fi, Bluetooth and battery, in that order, drawn
   as one 74x14 block wherever a header has room for it. Every stroke is two
   pixels, the weight of the text beside it.

   Colour carries a radio's state, the same way for both: grey is off, light
   blue is on with nothing happening, yellow is working (searching, joining,
   visible to phones, or sharing a hotspot) and white is connected. A joined
   Wi-Fi network lights its dot, then one arc, then both, for the signal.
   The battery fills in proportion to its charge, turns yellow at 20% and
   below, and carries a yellow bolt while charging.

   The plug at the left is there only while power comes in from outside:
   white when a computer is at the other end of the cable, light blue when it
   is only power (a charger, or a base). Unplugged, its place is empty. A
   header whose title would otherwise be cut short asks for the block without
   the plug's place, 58 pixels wide. */
typedef enum { PLUG_NONE, PLUG_POWER, PLUG_COMPUTER } status_plug_t;
typedef enum { RADIO_WIFI_OFF, RADIO_WIFI_IDLE, RADIO_WIFI_BUSY, RADIO_WIFI_WEAK, RADIO_WIFI_FAIR,
               RADIO_WIFI_STRONG, RADIO_WIFI_HOTSPOT } radio_wifi_t;
typedef enum { RADIO_BT_OFF, RADIO_BT_READY, RADIO_BT_BUSY, RADIO_BT_LINKED } radio_bt_t;
typedef struct {
    radio_wifi_t wifi;
    radio_bt_t bluetooth;
    int battery; /* 0 to 100, or negative when there is no reading */
    bool charging;
    status_plug_t plug;
} status_icons_t;
/* The radios start STATUS_RADIOS_LEFT pixels into the block. */
enum { STATUS_ICONS_WIDE = 74, STATUS_ICONS_NARROW = 58, STATUS_ICONS_TALL = 14, STATUS_RADIOS_WIDE = 30, STATUS_RADIOS_LEFT = 16 };

/* x and y are the block's top-left corner. One block is on screen at a time.
   plug: with the plug's place, STATUS_ICONS_WIDE wide; without, STATUS_ICONS_NARROW. */
lv_obj_t *status_icons_create(lv_obj_t *parent, int x, int y, bool plug);
/* The battery reading and what is plugged in, from the power controller. */
void status_icons_power(int percent, bool charging, status_plug_t plug);
/* Reads the radios again and redraws the block if anything changed. */
void status_icons_refresh(void);
status_icons_t status_icons_read(void);
/* The app that manages the radio now in use: Bluetooth when it is on, otherwise Wi-Fi. */
unsigned status_icons_app(void);
/* Where each icon is on screen, for checks. False when no block is showing. */
bool status_icons_places(lv_area_t *wifi, lv_area_t *bluetooth, lv_area_t *battery);
/* Where the plug is drawn; false when there is none on screen. */
bool status_icons_plug_place(lv_area_t *plug);
/* Shows chosen radio states instead of the radios' own, for checks. Negative values return to the radios. */
void status_icons_pretend(int wifi, int bluetooth);
/* Turns each radio on and off and reads back what the icons drew. */
bool status_icons_devicecheck(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
