#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A small cat that lives on the clock card of the first Home page.

   It sits between the time and the mountains, blinks, swishes its tail, and
   now and then does something: washes, licks its tummy, sharpens its claws
   on the card's edge, sneezes, rubs its head on the time, naps, peeks round
   the edge of the screen, jumps down and walks along the foot of the page,
   plays with a ball of yarn, eats, and leaves a pile to be tapped away.

   A tap on the cat pets it or wakes it. On CoreS3 four quick taps annoy
   it. On EMO-Dot taps cycle through five playful reactions, a stroke makes
   it bounce and a hold rubs its chin. Other touches still go to the page.

   Three needs run down while the device is on: food (six hours), play (four)
   and company (three). When one is low the cat asks once: it comes forward,
   meows and waits under a yellow "!". A tap gives it what it wants. It asks
   at most every twenty minutes and never during a Focus session, while an
   alarm rings, at night (22:00 to 07:00) or with the display dimmed. Nothing
   is lost when it is ignored: after three asks the feeder fills the bowl, a
   bored cat plays by itself, a lonely one sulks a little.

   The cat moves only while its page is showing and the display is lit.
   Dimmed, it lies down and nothing is redrawn; dark or locked, nothing runs.

   The drawings are in tools/cat_art.py. Call everything here from the UI
   thread. */

typedef enum { CAT_SAYS_MEOW, CAT_SAYS_TRILL, CAT_SAYS_PURR, CAT_SAYS_SNEEZE, CAT_SAYS_CRUNCH, CAT_SAYS_SCRATCH, CAT_SOUNDS } cat_says_t;
typedef enum { CAT_QUIET_OFF, CAT_QUIET, CAT_NORMAL } cat_volume_t;
typedef enum { CAT_WHITE, CAT_GINGER, CAT_BLUE, CAT_COATS } cat_coat_t;
enum { CAT_NAME_MOST = 24 }; /* bytes */

/* What the cat knows of the world; given about once a second. */
typedef struct {
    uint32_t uptime_s;
    bool clock_valid;
    int hour, minute;
    bool focus; /* a Focus session is running */
    bool alarm; /* an alarm is ringing */
    bool audio; /* a note is being recorded or played */
} cat_world_t;

/* The first Home page was built: the cat moves in. NULL: the page is going. */
void cat_attach(lv_obj_t *page);
/* The same on a page laid out otherwise. All in the page's own pixels: the
   line it sits on, the lower line it jumps down to (the same line when there
   is none), how far left and right it goes, where it sits, where it rubs its
   head, where its pile and its bowl go, how tall the page is, and how far
   round the cat and its pile a finger still counts as on them: nothing where
   other things stand close, as on the clock card. */
typedef struct { int floor, ground, left, right, home_x, rub_x, pile_x, bowl_x, tall, around; } cat_place_t;
void cat_attach_at(lv_obj_t *page, const cat_place_t *where);
/* The sun or the moon on its page, in the page's pixels. Now and then, and
   when cat_do("sky") asks, the cat jumps at it, climbs with its back to you
   and slides off, and the marks of its claws stay a few seconds. lit tells
   whether a pixel of the page is a lit part of the disc; the marks show only
   there. No radius: there is none within reach. */
void cat_sky(int x, int y, int radius, bool (*lit)(int x, int y));
/* A finger rested at this point on the screen. Requests and the pile
   take a hold as a tap on both devices. */
bool cat_held(int x, int y);
#ifdef CONFIG_DAYLIGHT_EMODOT
/* Test at press time. Once the launcher commits the gesture, a stroke
   trills and a sustained chin rub purrs, unless sounds are muted. */
bool cat_pet_target(int screen_x, int screen_y);
bool cat_sky_target(int screen_x, int screen_y);
void cat_pet_gesture(bool rub);
typedef enum { CAT_FEED, CAT_PLAY, CAT_PET, CAT_BRUSH, CAT_NAP, CAT_ACTIONS } cat_action_t;
void cat_care(cat_action_t action);
void cat_arcade_reward(void);
#endif
/* The owner pointed at the sun or the moon: the cat goes for it now, woken
   if it slept. False when the cat is off or the light is out of its reach. */
bool cat_to_the_sky(void);
void cat_world(const cat_world_t *world);
/* 0: the display is lit. 1: dimmed. 2: off. */
void cat_rest(int level);
/* Who makes its sounds: called with the sound and CAT_QUIET or CAT_NORMAL,
   only when a sound is allowed. Without one the cat is silent. */
void cat_set_voice(void (*play)(cat_says_t sound, cat_volume_t volume));

/* Settings > Cat. */
bool cat_enabled(void);
void cat_set_enabled(bool on);
bool cat_needs_attention(void);
void cat_set_needs_attention(bool on);
cat_volume_t cat_volume(void);
void cat_set_volume(cat_volume_t volume);
cat_coat_t cat_coat(void);
void cat_set_coat(cat_coat_t coat);
/* "" when it has none. */
const char *cat_name(void);
void cat_set_name(const char *name);

/* For the console. An activity by name (swish, wash, tummy, eat, poop, claws,
   peek, sneeze, rub, sleep, yarn, down, sky), or hungry, bored, lonely to make it
   ask. False for an unknown name or when the cat is off. */
bool cat_do(const char *what);
/* One of its sounds now, whatever the hour, at the level set in Settings
   (Quiet when sounds are off): meow, trill, purr, sneeze, crunch, scratch. */
bool cat_say(const char *name);
/* "on=1 shown=1 doing=idle x=200 y=84 food=80 play=70 company=80 pile=0 ..." */
void cat_report(char *out, size_t capacity);
/* The rules above, on any machine: every activity runs to its end, the
   touches, the needs, when it may ask and when it may make a sound. */
bool cat_selftest(char *message, size_t capacity);
/* On the device, with the first Home page showing: a tap through the touch
   path pets it, a touch beside it is not the cat's, and how long a frame
   takes to draw. Its needs are put back as they were. */
bool cat_devicecheck(char *message, size_t capacity);

#ifdef __cplusplus
}
#endif
