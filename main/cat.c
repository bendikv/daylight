#include "cat.h"
#if DAYLIGHT_STAGE >= 4
#include "cat_look.h"
#include "hatch.h"
#include "fidget_sound.h"
#include "visits.h"
#ifdef ESP_PLATFORM
#include "memos.h"
#endif
#include "visit_scene.h"
#include "ui.h"
#endif
#include "lang.h"
#include "cat_art.h"
#include "kit.h"
#include "lvgl_private.h"
#include "lock.h"
#include "settings.h"
#include "toast.h"
#include "touch_input.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Places are counted in pixels of the Home page (320 x 172, below the status
   line) and time in ticks of 125 ms. A drawing is placed by the middle of its
   bottom edge. One cell of a drawing is CELL pixels square: the cat is 60 by
   48. The script's distances were written for two-pixel cells; U() brings
   them to the size in use. */
enum { TICK_MS = 125, CELL = 3, THINGS = 12 };
/* Where it lives on its page; the clock card unless the page says otherwise. */
static const cat_place_t on_the_clock_card = {.floor = 84, .ground = 172, .left = 14, .right = 306, .home_x = 200, .rub_x = 199, .pile_x = 292, .bowl_x = 252, .tall = 172};
static cat_place_t place = {.floor = 84, .ground = 172, .left = 14, .right = 306, .home_x = 200, .rub_x = 199, .pile_x = 292, .bowl_x = 252, .tall = 172};
#define FLOOR (place.floor)
#define GROUND (place.ground)
#define LEFT (place.left)
#define RIGHT (place.right)
#define HOME_X (place.home_x)
#define RUB_X (place.rub_x)
#define PILE_X (place.pile_x)
#define GUEST_PILE_X (FLOOR < 100 ? 263 : 24)
#define BOWL_X ((FLOOR < 100 && cat.guest_pile >= 0) ? GUEST_PILE_X-26 : place.bowl_x)
#define U(n) ((n) * CELL / 2)
enum { PINK = 0xFF8FA8 }; /* nose, tongue, inner ear: the one colour outside the kit */
enum { ASK_EVERY_S = 20 * 60, ASK_FOR_TICKS = 400, MEAL_TO_PILE_S = 90, PILE_GRACE_S = 25, PILE_LASTS_S = 12 * 3600, NIGHT_FROM = 22, NIGHT_TO = 7 };
typedef enum { NEED_FOOD, NEED_PLAY, NEED_COMPANY, NEEDS } need_t;
static const float need_lasts_s[NEEDS] = {6 * 3600.0f, 4 * 3600.0f, 3 * 3600.0f};
static const char *const need_names[NEEDS] = {"food", "play", "company"};

typedef enum {
    A_IDLE, A_SWISH, A_WASH, A_TUMMY, A_EAT, A_POOP, A_CLAWS, A_PEEK, A_SNEEZE, A_RUB, A_SLEEP, A_YARN, A_DOWN,
#if DAYLIGHT_STAGE >= 4
    A_BUTTERFLY, A_STAR, A_KNEAD, A_BOX, A_LEAF, A_BRUSH,
#endif
    A_SKY, A_ASK, A_PETTED, A_ANNOYED, A_WOKEN, A_HOME, A_SULK, A_STRETCH,
#if DAYLIGHT_STAGE >= 4
    A_FRIEND,
#endif
    ACTS
} act_t;
static const char *const act_names[ACTS] = {"idle", "swish", "wash", "tummy", "eat", "poop", "claws", "peek", "sneeze", "rub", "sleep",
                                            "yarn", "down",
#if DAYLIGHT_STAGE >= 4
                                            "butterfly", "star", "knead", "box", "leaf", "brush",
#endif
                                            "sky", "ask", "petted", "annoyed", "woken", "home", "sulk", "stretch",
#if DAYLIGHT_STAGE >= 4
                                            "friend",
#endif
};

#if DAYLIGHT_STAGE >= 4
typedef enum { PET_TAP, PET_POUNCE, PET_ROLL, PET_WAVE, PET_STRETCH, PET_STROKE, PET_CHIN } pet_t;
static const char *const pet_names[] = {"petted", "pounce", "roll", "wave", "stretch", "stroke", "chin"};
#endif

enum { T_NONE, T_PROP, T_SCRATCH, T_TOY, T_FRIEND };
typedef struct {
    uint8_t kind, prop;
    bool hide, thread; /* thread: a line lies from where it started to where it is */
    float x, y, rise, from;
    uint32_t until; /* the tick it goes at; 0 stays */
    lv_area_t was;
    bool was_shown;
    uint32_t sig;
} thing_t;

typedef struct { uint8_t version, level[NEEDS], pile, guest_pile, reserved[2]; } kept_t;

static struct cat_state {
    /* the owner's choices */
    bool loaded, on, needs_on;
    uint8_t sounds, coat;
#if DAYLIGHT_STAGE >= 4
    cat_look_t look;
#endif
    char name[CAT_NAME_MOST + 1];
    /* the world */
    cat_world_t world;
    bool world_known, minute_turned;
    int rest;
    float need[NEEDS];
    uint8_t ignored[NEEDS];
    kept_t kept;
    uint32_t asked_at_s, owes_at_s, pile_since_s;
    bool asked_ever;
    /* the animal */
    float x;
    int y, dir, dx, dy;
    uint8_t pose;
    bool hidden, asleep, dozing, running;
    act_t act;
    int queued, wants; /* an activity to follow, a need being asked for; -1 none */
    /* where its activity has got to */
    uint16_t line;
    int i, j, k, h, n, step, d, way;
    int sky_x, sky_y, sky_r; /* the sun or the moon on its page; no radius, none within reach */
    int lit_x, lit_y, lit_r; /* the same as it was when it jumped */
    bool (*sky_lit)(int x, int y);
    float to, v, x0, x1, turn;
    uint32_t ticks, taps[4], seed;
    uint8_t tap_count;
#if DAYLIGHT_STAGE >= 4
    pet_t pet;
    uint8_t next_game, friend_id;
    uint16_t friend_wait;
    bool chase, friend_ready;
    bool replied;
    uint32_t replied_at_ms, friend_heart_until;
#endif
    thing_t things[THINGS + 1]; /* the last one takes what does not fit and is never drawn */
    int bowl, ball, pile, guest_pile, mark;
    uint32_t guest_since_s;
    /* the screen */
    lv_obj_t *stage;
    lv_timer_t *timer;
    lv_area_t was;
    bool was_shown;
    uint32_t sig;
    void (*voice)(cat_says_t, cat_volume_t);
    /* checks */
    bool testing, overflow;
    int said;
    unsigned said_count;
} cat, saved; /* saved: the cat as it was, while a check uses it */

static uint32_t rnd(uint32_t n)
{
    cat.seed = cat.seed * 1664525u + 1013904223u;
    return (cat.seed >> 10) % n;
}
static bool night(void)
{
    return cat.world.clock_valid && (cat.world.hour >= NIGHT_FROM || cat.world.hour < NIGHT_TO);
}

/* ---- what is kept across a restart ---- */
static void keep(void)
{
    if (cat.testing) return;
    kept_t now = {.version = 1, .pile = cat.pile >= 0, .guest_pile = cat.guest_pile >= 0};
    for (int n = 0; n < NEEDS; ++n) now.level[n] = (uint8_t)lroundf(cat.need[n] * 16);
    if (!memcmp(&now, &cat.kept, sizeof(now))) return;
    cat.kept = now;
    settings_write("dl_cat", "state_v1", &now, sizeof(now));
}
static int thing_new(int prop, float x, float y)
{
    int slot = 0;
    while (slot < THINGS && cat.things[slot].kind != T_NONE) ++slot;
    if (slot == THINGS) cat.overflow = true;
    thing_t *thing = &cat.things[slot];
    lv_area_t was = thing->was;
    bool was_shown = thing->was_shown;
    memset(thing, 0, sizeof(*thing));
    thing->was = was;
    thing->was_shown = was_shown;
    thing->kind = T_PROP;
    thing->prop = (uint8_t)prop;
    thing->x = x;
    thing->y = y;
    return slot;
}
static void thing_drop(int *slot)
{
    if (*slot >= 0) cat.things[*slot].kind = T_NONE;
    *slot = -1;
}
static void at_home(void)
{
    for (int n = 0; n <= THINGS; ++n) cat.things[n].kind = T_NONE;
    cat.bowl = cat.ball = cat.pile = cat.guest_pile = cat.mark = cat.queued = cat.wants = -1;
    cat.x = HOME_X;
    cat.y = FLOOR;
    cat.dir = 1;
    cat.dx = cat.dy = 0;
    cat.pose = CAT_SIT_A;
    cat.hidden = cat.asleep = cat.dozing = cat.running = false;
    cat.act = A_IDLE;
    cat.line = 0;
    cat.tap_count = 0;
}
static void load(void)
{
    if (cat.loaded) return;
    cat.loaded = true;
    cat.on = settings_int("dl_cat", "on_v1", 1) != 0;
    cat.needs_on = settings_int("dl_cat", "needs_v1", 1) != 0;
    int32_t sounds = settings_int("dl_cat", "sounds_v1", CAT_QUIET), coat = settings_int("dl_cat", "coat_v1", CAT_WHITE);
    cat.sounds = (uint8_t)(sounds < 0 || sounds > CAT_NORMAL ? CAT_QUIET : sounds);
    cat.coat = (uint8_t)(coat < 0 || coat >= CAT_COATS ? CAT_WHITE : coat);
#if DAYLIGHT_STAGE >= 4
    if (!settings_read("dl_cat", "look_v1", &cat.look, sizeof(cat.look)) || !cat_look_valid(&cat.look))
        cat.look = (cat_look_t){.fur = cat.coat, .ink = 5};
    cat.coat = cat.look.fur < CAT_COATS ? cat.look.fur : CAT_WHITE;
#endif
    char name[CAT_NAME_MOST + 1];
    if (settings_read("dl_cat", "name_v1", name, sizeof(name))) {
        name[CAT_NAME_MOST] = 0;
        memcpy(cat.name, name, sizeof(cat.name));
    }
    at_home();
    cat.need[NEED_FOOD] = 0.8f;
    cat.need[NEED_PLAY] = 0.7f;
    cat.need[NEED_COMPANY] = 0.8f;
    kept_t kept;
    if (settings_read("dl_cat", "state_v1", &kept, sizeof(kept)) && kept.version == 1) {
        cat.kept = kept;
        for (int n = 0; n < NEEDS; ++n) cat.need[n] = (kept.level[n] > 16 ? 16 : kept.level[n]) / 16.0f;
        if (kept.pile) cat.pile = thing_new(CAT_PILE, PILE_X, FLOOR);
        if (kept.guest_pile) cat.guest_pile = thing_new(CAT_PILE, GUEST_PILE_X, FLOOR);
    }
    cat.seed = lv_tick_get() * 2654435761u + 12345u;
#if DAYLIGHT_STAGE >= 4
    cat.friend_wait = (45+cat.seed%46)*1000/TICK_MS;
#endif
}

/* ---- sounds and words ---- */
static void speak(cat_says_t sound, bool reply)
{
    if (cat.sounds == CAT_QUIET_OFF || cat.world.audio || cat.rest) return;
    if (!reply && (cat.world.focus || night())) return;
#if DAYLIGHT_STAGE >= 4
    if (cat.world.alarm) return;
    /* Give the tap one clear reply, even when the next animation frame
       would otherwise make a sound. Quick taps still change the pose. */
    uint32_t now = cat.testing ? cat.ticks * TICK_MS : lv_tick_get();
    if (cat.replied && now - cat.replied_at_ms < 1000) return;
    if (reply) {
        cat.replied = true;
        cat.replied_at_ms = now;
    }
#endif
    cat.said = sound;
    ++cat.said_count;
    if (!cat.testing && cat.voice) cat.voice(sound, (cat_volume_t)cat.sounds);
}
static void say(cat_says_t sound) { speak(sound, false); }
#if DAYLIGHT_STAGE >= 4
static uint32_t paw_time, paw_count;
static void paw_step(void)
{
    uint32_t now=lv_tick_get();
    if(!cat.sounds || cat.rest || cat.testing || cat.world.focus || night() ||
       cat.world.audio || cat.world.alarm || now-paw_time<210 ||
       (cat.replied && now-cat.replied_at_ms<1000))return;
#ifdef ESP_PLATFORM
    int req=(cat.sounds==CAT_NORMAL?2:0)|(paw_count&1);
    if(!memos_paw_step(req))return;
#endif
    paw_time=now;
    ++paw_count;
}
#endif
static void announce(void)
{
    static const char *const what[NEEDS] = {N_("is hungry"), N_("wants to play"), N_("wants company")};
    if (cat.testing || cat.wants < 0) return;
    char line[CAT_NAME_MOST + 64];
    snprintf(line, sizeof(line), "%s %s", cat.name[0] ? cat.name : tr("The cat"), tr(what[cat.wants]));
    toast_show(TOAST_NOTE, line);
}
static void given(need_t need)
{
    /* Extra servings never postpone the first meal. Visits use this path too. */
    if (need == NEED_FOOD && !cat.owes_at_s)
        cat.owes_at_s = cat.world.uptime_s + MEAL_TO_PILE_S;
    cat.need[need] = 1;
    cat.ignored[need] = 0;
    keep();
}
static void heart(float x, float y)
{
    thing_t *thing = &cat.things[thing_new(CAT_HEART, x, y)];
    thing->rise = 1;
    thing->until = cat.ticks + 10;
}

/* ---- what it does. An activity is a function that is called once a tick and
   carries on from where it stopped (cat.line); it returns false when it is
   over. Nothing an activity needs across ticks is a local variable. One YIELD
   to a source line. ---- */
#define BEGIN switch (cat.line) { case 0:
#define YIELD do { cat.line = __LINE__; return true; case __LINE__:; } while (0)
#define END } return false
#define HOLD(a_pose, count) for (cat.h = 0; cat.h < (count); ++cat.h) { cat.pose = (a_pose); YIELD; }
#define GO(target, pace, low_bit) \
    for (cat.step = 0, cat.to = (float)(target); fabsf(cat.x - cat.to) > (pace);) { \
        cat.dir = cat.to > cat.x ? 1 : -1; \
        cat.x += (float)(pace) * cat.dir; \
        cat.pose = (cat.step++ >> (low_bit)) % 2 ? CAT_WALK_B : CAT_WALK_A; \
        YIELD; \
    }
#define WALK(target, pace) GO(target, pace, 1) cat.x = cat.to
static float card(float x)
{
    return x < LEFT + U(20) ? LEFT + U(20) : x > RIGHT - U(20) ? RIGHT - U(20) : x;
}
#define RUN(target) GO(card(target), U(5), 0)
#define LEAP(to_y, from_y, height) \
    for (cat.i = 1; cat.i <= 8; ++cat.i) { \
        cat.pose = CAT_LEAP; \
        cat.x += 5; \
        cat.y = (from_y) + ((to_y) - (from_y)) * cat.i / 8; \
        cat.dy = -(int)lroundf((height) * sinf(3.14159265f * cat.i / 8)); \
        YIELD; \
    } \
    cat.dy = 0; \
    cat.y = (to_y)

static const uint8_t swishing[] = {CAT_SIT_A, CAT_SIT_B, CAT_SIT_C, CAT_SIT_D, CAT_SIT_D, CAT_SIT_C, CAT_SIT_B};

static bool act_idle(void)
{
    BEGIN;
    cat.n = 32 + (int)rnd(64);
    for (cat.i = 0; cat.i < cat.n; ++cat.i) {
        cat.pose = cat.i % 26 == 20 ? CAT_SIT_BLINK : CAT_SIT_A;
        YIELD;
    }
    END;
}
static bool act_swish(void)
{
    BEGIN;
    for (cat.i = 0; cat.i < 28; ++cat.i) {
        cat.pose = swishing[(cat.i >> 1) % 7];
        YIELD;
    }
    END;
}
static bool act_wash(void)
{
    BEGIN;
    for (cat.j = 0; cat.j < 3; ++cat.j) {
        for (cat.i = 0; cat.i < 6; ++cat.i) { /* licks the paw */
            cat.pose = CAT_WASH_A;
            cat.dy = cat.i % 2;
            YIELD;
        }
        cat.dy = 0;
        for (cat.i = 0; cat.i < 8; ++cat.i) { /* wipes it over face and ear */
            cat.pose = (cat.i >> 1) % 2 ? CAT_WASH_C : CAT_WASH_B;
            YIELD;
        }
    }
    HOLD(CAT_SIT_BLINK, 2);
    END;
}
static bool act_tummy(void)
{
    BEGIN;
    for (cat.i = 0; cat.i < 36; ++cat.i) {
        cat.pose = (cat.i >> 1) % 2 ? CAT_TUMMY_B : CAT_TUMMY_A;
        YIELD;
    }
    HOLD(CAT_SIT_BLINK, 3);
    END;
}
static bool act_eat(void)
{
    BEGIN;
    /* Serve once, even if a dock action or a page change cuts the meal short. */
    given(NEED_FOOD);
    cat.bowl = thing_new(CAT_BOWL_FULL, BOWL_X, FLOOR);
    say(CAT_SAYS_TRILL);
    WALK(BOWL_X - U(26), U(2));
    cat.dir = 1;
    for (cat.i = 0; cat.i < 40; ++cat.i) {
        cat.pose = (cat.i >> 1) % 2 ? CAT_EAT_B : CAT_EAT_A;
        if (cat.i % 8 == 0) say(CAT_SAYS_CRUNCH);
        if (cat.i == 14 && cat.bowl >= 0) cat.things[cat.bowl].prop = CAT_BOWL_HALF;
        if (cat.i == 30 && cat.bowl >= 0) cat.things[cat.bowl].prop = CAT_BOWL_EMPTY;
        YIELD;
    }
    HOLD(CAT_STAND, 3);
    for (cat.i = 0; cat.i < 8; ++cat.i) { /* and licks a paw afterwards */
        cat.pose = CAT_WASH_A;
        cat.dy = cat.i % 2;
        YIELD;
    }
    cat.dy = 0;
    thing_drop(&cat.bowl);
    END;
}
static bool pile_due(void)
{
    return cat.owes_at_s && cat.world.uptime_s >= cat.owes_at_s;
}
static void show(void);
static void leave_pile(void)
{
    if (cat.pile >= 0) return;
    cat.pile = thing_new(CAT_PILE, PILE_X, FLOOR);
    cat.pile_since_s = cat.world.uptime_s;
    keep();
    if (cat.rest < 2) show();
}
static bool act_poop(void)
{
    BEGIN;
    WALK(PILE_X - U(20), U(2));
    cat.dir = -1; /* its back to the corner */
    HOLD(CAT_SQUAT, 6);
    for (cat.i = 0; cat.i < 14; ++cat.i) {
        cat.pose = CAT_SQUAT_B;
        cat.dx = cat.i % 2;
        YIELD;
    }
    cat.dx = 0;
    cat.owes_at_s = 0;
    leave_pile();
    HOLD(CAT_SQUAT, 3);
    WALK(cat.x - U(40), U(2));
    cat.dir = 1;
    HOLD(CAT_SIT_A, 4);
    END;
}
static bool act_claws(void)
{
    BEGIN;
    WALK(LEFT + U(22), U(2));
    cat.dir = -1;
    for (cat.i = 0; cat.i < 32; ++cat.i) {
        cat.pose = (cat.i >> 1) % 2 ? CAT_CLAWS_B : CAT_CLAWS_A;
        if (cat.i % 8 == 0) say(CAT_SAYS_SCRATCH);
        if (cat.i % 4 == 0 && cat.i < 20) { /* the marks it leaves fade in a few seconds */
            thing_t *mark = &cat.things[thing_new(0, LEFT + 3, FLOOR - U(26) + U(cat.i))];
            mark->kind = T_SCRATCH;
            mark->until = cat.ticks + 60;
        }
        YIELD;
    }
    HOLD(CAT_STAND, 2);
    END;
}
static bool act_peek(void)
{
    /* Off the right edge, then an ear and one wide eye come back round it. */
    enum { OUT = 320 + CAT_ART_W * CELL / 2 }; /* where it is just out of sight */
    static const uint16_t in[] = {OUT, OUT - U(4), OUT - U(8), OUT - U(12), OUT - U(16), OUT - U(16)}, away[] = {OUT - U(6), OUT + 4},
                          back[] = {OUT - U(6), OUT - U(16)};
    BEGIN;
    WALK(OUT + 6, U(3));
    cat.hidden = true;
    HOLD(CAT_SIT_A, 6);
    cat.hidden = false;
    cat.dir = 1;
    cat.pose = CAT_SIT_WIDE;
    for (cat.i = 0; cat.i < 6; ++cat.i) {
        cat.x = in[cat.i];
        YIELD;
    }
    for (cat.i = 0; cat.i < 18; ++cat.i) {
        cat.pose = cat.i == 8 ? CAT_SIT_BLINK : CAT_SIT_WIDE;
        YIELD;
    }
    for (cat.i = 0; cat.i < 2; ++cat.i) {
        cat.x = away[cat.i];
        YIELD;
    }
    HOLD(CAT_SIT_WIDE, 6);
    for (cat.i = 0; cat.i < 2; ++cat.i) {
        cat.x = back[cat.i];
        YIELD;
    }
    HOLD(CAT_SIT_WIDE, 8);
    cat.x = OUT + 6;
    WALK(HOME_X, U(3));
    cat.dir = 1;
    END;
}
static bool act_sneeze(void)
{
    BEGIN;
    HOLD(CAT_SIT_SHUT, 3);
    HOLD(CAT_SNEEZE_A, 5);
    say(CAT_SAYS_SNEEZE);
    cat.things[thing_new(CAT_BURST, cat.x - U(22) * cat.dir, cat.y - U(6))].until = cat.ticks + 3;
    cat.dy = -2;
    HOLD(CAT_SNEEZE_B, 1);
    cat.dy = 0;
    HOLD(CAT_SNEEZE_B, 3);
    HOLD(CAT_SIT_BLINK, 2);
    HOLD(CAT_SIT_WIDE, 5);
    END;
}
static bool act_rub(void)
{
    static const int8_t lean[] = {0, 1, 2, 2, 1, 0, 0, 0};
    BEGIN;
    WALK(RUB_X, U(2)); /* its head just reaches the last digit of the time */
    cat.dir = -1;
    say(CAT_SAYS_PURR);
    for (cat.i = 0; cat.i < 30; ++cat.i) {
        cat.pose = (cat.i >> 2) % 2 ? CAT_RUB_B : CAT_RUB_A;
        cat.dx = lean[cat.i % 8];
        if (cat.i == 12) heart(cat.x - U(6), cat.y - U(34));
        YIELD;
    }
    cat.dx = 0;
    cat.dir = 1;
    cat.need[NEED_COMPANY] = fminf(1, cat.need[NEED_COMPANY] + 0.2f);
    HOLD(CAT_SIT_HAPPY, 6);
    END;
}
static bool act_sleep(void)
{
    BEGIN;
#if DAYLIGHT_STAGE >= 4
    WALK(HOME_X, U(6));
#else
    WALK(HOME_X, U(2)); /* in its place, clear of the time */
#endif
    cat.dir = 1;
    HOLD(CAT_SIT_BLINK, 3); /* heavy eyes first */
    HOLD(CAT_SIT_A, 3);
    HOLD(CAT_SIT_SHUT, 6);
    cat.asleep = true;
    cat.n = 96 + (int)rnd(96);
    for (cat.i = 0; cat.asleep && (cat.i < cat.n || night()); ++cat.i) { /* a slow breath every three seconds */
        cat.pose = cat.i % 24 < 10 ? CAT_SLEEP_B : CAT_SLEEP_A;
        if (cat.i % 24 == 10) {
            thing_t *zed = &cat.things[thing_new(CAT_ZED, cat.x + U(2) * cat.dir, cat.y - U(24))];
            zed->rise = 0.5f;
            zed->until = cat.ticks + 16;
        }
        YIELD;
    }
    cat.asleep = false;
    HOLD(CAT_SIT_SHUT, 3);
    HOLD(CAT_SIT_BLINK, 2);
    HOLD(CAT_BOW, 8); /* a stretch */
    if (!rnd(2)) cat.queued = A_CLAWS;
    END;
}
static int side(void) /* which way the ball lies */
{
    return cat.ball >= 0 && cat.things[cat.ball].x > cat.x ? 1 : -1;
}
static float ball_x(void)
{
    return cat.ball >= 0 ? cat.things[cat.ball].x : cat.x;
}
/* The ball rolls for a tick: it slows, turns as far as it travels, and comes
   back off the ends of the card. */
static void roll(void)
{
    if (cat.ball < 0) {
        cat.v = 0;
        return;
    }
    thing_t *ball = &cat.things[cat.ball];
    ball->x += cat.v;
    if (ball->x < LEFT + U(8) || ball->x > RIGHT - U(8)) {
        ball->x = ball->x < LEFT + U(8) ? LEFT + U(8) : RIGHT - U(8);
        cat.v = -cat.v * 0.5f;
    }
    cat.turn += cat.v / U(5);
    ball->prop = (uint8_t)(CAT_YARN_A + (((int)floorf(cat.turn) % 4) + 4) % 4);
    cat.v *= 0.78f;
}
#define ROLL(speed, poses) \
    for (cat.v = (float)(speed), cat.k = 0; fabsf(cat.v) > 0.7f; ++cat.k) { \
        roll(); \
        cat.pose = (poses)[cat.k < (int)sizeof(poses) - 1 ? cat.k : (int)sizeof(poses) - 1]; \
        YIELD; \
    }
static bool act_yarn(void)
{
    static const uint8_t sees[] = {CAT_SIT_A, CAT_SIT_A, CAT_SIT_WIDE}, squirts[] = {CAT_BOW, CAT_BOW, CAT_BOW_B, CAT_STAND},
                         swatted[] = {CAT_PAT_B, CAT_STAND};
    BEGIN;
    /* It rolls in from the far end, unwinding its thread, and the cat sees it. */
    cat.ball = thing_new(CAT_YARN_A, cat.x > 160 ? LEFT + U(10) : RIGHT - U(10), FLOOR);
    cat.things[cat.ball].from = cat.things[cat.ball].x;
    cat.things[cat.ball].thread = true;
    cat.turn = 0;
    cat.dir = 1;
    ROLL(-side() * 20, sees);
    HOLD(CAT_SIT_WIDE, 4);
    cat.dir = side();
    HOLD(CAT_STAND, 2);
    if (fabsf(ball_x() - cat.x) > U(70)) {
        RUN(ball_x() - U(56) * side());
    }
    /* It stalks, and pounces in an arc. */
    cat.dir = side();
    for (cat.i = 0; cat.i < 10; ++cat.i) {
        cat.pose = (cat.i >> 1) % 2 ? CAT_BOW_B : CAT_BOW;
        YIELD;
    }
    cat.d = side();
    cat.x0 = cat.x;
    cat.x1 = ball_x() - U(16) * cat.d;
    for (cat.i = 1; cat.i <= 5; ++cat.i) {
        cat.pose = CAT_LEAP;
        cat.x = cat.x0 + (cat.x1 - cat.x0) * cat.i / 5;
        cat.dy = -(int)lroundf(U(13) * sinf(3.14159265f * cat.i / 5));
        YIELD;
    }
    cat.dy = 0;
    say(CAT_SAYS_TRILL);
    /* The ball squirts out from under its paws. */
    ROLL(cat.d * 8, squirts);
    /* It chases the ball and swats it along, three times, toward the end with more room. */
    for (cat.j = 0; cat.j < 3; ++cat.j) {
        cat.way = ball_x() < 160 ? 1 : -1;
        RUN(ball_x() - U(26) * cat.way);
        cat.dir = cat.way;
        HOLD(CAT_PAT_A, 2);
        cat.pose = CAT_PAT_B;
        YIELD;
        ROLL(cat.way * 9, swatted);
    }
    /* Caught: a paw on it. */
    RUN(ball_x() - U(24) * side());
    cat.d = side();
    cat.x = ball_x() - U(22) * cat.d;
    cat.dir = -cat.d;
    heart(cat.x, cat.y - U(34));
    HOLD(CAT_CAUGHT, 14);
    given(NEED_PLAY);
    thing_drop(&cat.ball);
    cat.dir = 1;
    HOLD(CAT_SIT_A, 3);
    END;
}
static bool act_down(void)
{
    BEGIN;
    WALK(60, U(2));
    cat.dir = 1;
    LEAP(GROUND, FLOOR, U(10));
    WALK(250, U(2));
    for (cat.i = 0; cat.i < 10; ++cat.i) {
        cat.pose = cat.i == 6 ? CAT_SIT_BLINK : CAT_SIT_A;
        YIELD;
    }
    for (cat.i = 0; cat.i < 28; ++cat.i) {
        cat.pose = swishing[(cat.i >> 1) % 7];
        YIELD;
    }
    WALK(110, U(2));
    cat.dir = 1;
    LEAP(FLOOR, GROUND, U(18));
    WALK(HOME_X, U(2));
    END;
}
/* It jumps at the sun or the moon, climbs, and slides off. From the jump to
   the fall it is seen from behind, and the tips of its ears are the top of
   its drawing. The marks its claws leave stay a few seconds. */
static bool act_sky(void)
{
    enum { TALL = CAT_ART_H * CELL };
    BEGIN;
    if (!cat.sky_r) return false;
    WALK(card((float)cat.sky_x), U(2));
    cat.dir = 1;
    HOLD(CAT_SIT_WIDE, 8); /* it has seen it */
    HOLD(CAT_BOW, 2);
    HOLD(CAT_BOW_B, 2);
    HOLD(CAT_BOW, 2);
    if (!cat.sky_r) return false;
    cat.lit_x = cat.sky_x;
    cat.lit_y = cat.sky_y;
    cat.lit_r = cat.sky_r;
    cat.x = card((float)cat.lit_x);
    cat.n = FLOOR - TALL - cat.lit_y; /* how far up: its ears to the middle of the disc */
    if (cat.n < U(8)) return false;
    for (cat.i = 1; cat.i <= 5; ++cat.i) {
        cat.pose = CAT_BACK_JUMP;
        cat.dy = -(int)lroundf((float)cat.n * sinf(1.5707963f * (float)cat.i / 5));
        YIELD;
    }
    for (cat.i = 0; cat.i < 10; ++cat.i) { /* paw over paw, half the disc's radius higher */
        cat.pose = (cat.i >> 1) % 2 ? CAT_BACK_HANG_B : CAT_BACK_HANG_A;
        if (cat.i < cat.lit_r / 4) cat.dy -= 2;
        if (cat.i % 4 == 0) say(CAT_SAYS_SCRATCH);
        YIELD;
    }
    for (cat.i = 0;; ++cat.i) { /* and down again, its claws in it all the way to the lower edge */
        cat.k = FLOOR + cat.dy - TALL;
        if (cat.k >= cat.lit_y + cat.lit_r) break;
        cat.pose = CAT_BACK_SLIDE;
        if (cat.i % 3 == 0 && cat.k + 4 * CELL <= cat.lit_y + cat.lit_r - 2) { /* a mark, where the whole of it is on the disc */
            thing_t *mark = &cat.things[thing_new(1, (float)(cat.lit_x - CELL - CELL / 2), (float)cat.k)];
            mark->kind = T_SCRATCH;
            mark->until = cat.ticks + 40;
        }
        if (cat.i % 6 == 3) say(CAT_SAYS_SCRATCH);
        cat.dy += CELL;
        if (cat.dy > 0) cat.dy = 0;
        YIELD;
    }
    HOLD(CAT_BACK_HANG, 6); /* under it, by the tips of its claws */
    for (cat.step = 0; cat.dy < 0;) {
        cat.pose = CAT_BACK_SLIDE;
        cat.step += 5;
        cat.dy += 4 + cat.step;
        if (cat.dy > 0) cat.dy = 0;
        YIELD;
    }
    cat.dy = 0;
    HOLD(CAT_FLAT, 8);
    HOLD(CAT_SIT_SHUT, 4);
    for (cat.i = 0; cat.i < 12; ++cat.i) { /* a wash, as if nothing had happened */
        cat.pose = cat.i < 6 ? CAT_WASH_A : (cat.i >> 1) % 2 ? CAT_WASH_C : CAT_WASH_B;
        YIELD;
    }
    HOLD(CAT_SIT_A, 3);
    END;
}
/* Back to its place: up from the foot of the page when it is down there. */
static bool act_home(void)
{
    BEGIN;
    if (cat.y != FLOOR) {
        WALK(110, U(2));
        cat.dir = 1;
        LEAP(FLOOR, GROUND, U(18));
    }
    WALK(HOME_X, U(2));
    cat.dir = 1;
    cat.pose = CAT_SIT_A;
    END;
}
static void unanswered(void)
{
    need_t need = (need_t)cat.wants;
    cat.wants = -1;
    if (need == NEED_FOOD) {
        if (++cat.ignored[need] >= 3) cat.queued = A_EAT; /* the feeder fills the bowl */
    } else cat.queued = need == NEED_PLAY ? A_YARN : A_SULK;
}
static bool act_ask(void)
{
    BEGIN;
    WALK(HOME_X, U(2));
    cat.dir = 1;
    cat.asked_at_s = cat.world.uptime_s;
    cat.asked_ever = true;
    say(CAT_SAYS_MEOW);
    announce();
    cat.mark = thing_new(CAT_BANG, cat.x + U(12), cat.y - U(34));
    for (cat.i = 0; cat.i < ASK_FOR_TICKS && cat.wants >= 0; ++cat.i) {
        cat.pose = cat.i < 5 ? CAT_SIT_MEOW : cat.i % 30 == 12 ? CAT_SIT_BLINK : CAT_SIT_WIDE;
        if (cat.mark >= 0) cat.things[cat.mark].hide = cat.i % 8 > 5;
        YIELD;
    }
    thing_drop(&cat.mark);
    if (cat.wants >= 0) unanswered();
    END;
}
#if DAYLIGHT_STAGE >= 4
/* Each interaction gets its first pose immediately, then one frame every
   125 ms. The feet land in the same spot so another tap can interrupt it. */
static bool act_petted(void)
{
    int frame = cat.i++;
    if (frame >= (cat.pet == PET_CHIN ? 20 : 12)) return false;
    cat.pose = CAT_SIT_HAPPY;
    cat.dx = cat.dy = 0;
    switch (cat.pet) {
    case PET_TAP:
        cat.dx = frame % 2;
        break;
    case PET_POUNCE: {
        static const int8_t arc[] = {0, 0, -7, -12, -10, -5, 0};
        if (frame < 7) {
            cat.dy = arc[frame];
            cat.pose = frame < 2 ? CAT_BOW_B : frame == 6 ? CAT_FLAT : CAT_LEAP;
        }
        break;
    }
    case PET_ROLL:
        if (frame < 9) {
            cat.pose = (frame / 2) % 2 ? CAT_TUMMY_B : CAT_TUMMY_A;
            cat.dx = (frame / 2) % 2 ? 3 : -3;
        }
        break;
    case PET_WAVE:
        if (frame < 8) cat.pose = (frame / 2) % 2 ? CAT_PAT_B : CAT_PAT_A;
        break;
    case PET_STRETCH:
        if (frame < 3) cat.pose = CAT_SIT_SHUT;
        else if (frame < 8) cat.pose = CAT_BOW;
        else if (frame < 11) cat.pose = swishing[frame - 7];
        break;
    case PET_STROKE: {
        static const int8_t bounce[] = {-4, -7, -4, 0};
        if (frame < 4) cat.dy = bounce[frame];
        break;
    }
    case PET_CHIN:
        if (frame < 16) {
            cat.pose = (frame / 3) % 2 ? CAT_RUB_B : CAT_RUB_A;
            cat.dx = (frame / 3) % 2 ? 3 : -2;
            if (frame == 5 || frame == 10) heart(cat.x + (frame == 5 ? U(14) : -U(14)), cat.y - U(32));
        }
        break;
    }
    return true;
}
#else
static bool act_petted(void)
{
    BEGIN;
    say(CAT_SAYS_PURR);
    heart(cat.x + U(4), cat.y - U(34));
    for (cat.i = 0; cat.i < 14; ++cat.i) {
        cat.pose = CAT_SIT_HAPPY;
        cat.dx = cat.i % 2;
        YIELD;
    }
    cat.dx = 0;
    given(NEED_COMPANY);
    END;
}
#endif
static bool act_annoyed(void)
{
    BEGIN;
    for (cat.i = 0; cat.i < 10; ++cat.i) { /* ears flat, then the tail lashes */
        cat.pose = cat.i < 4 ? CAT_FLAT : cat.i % 2 ? CAT_SIT_C : CAT_SIT_D;
        YIELD;
    }
    cat.n = cat.x > 160 ? 60 : 270;
    WALK(cat.n, U(3));
    cat.dir = cat.x > 160 ? 1 : -1; /* its back to things */
    HOLD(CAT_SIT_D, 12);
    END;
}
static bool act_sulk(void)
{
    BEGIN;
    for (cat.i = 0; cat.i < 8; ++cat.i) {
        cat.pose = cat.i % 2 ? CAT_SIT_C : CAT_SIT_D;
        YIELD;
    }
    cat.dir = -1;
    HOLD(CAT_SIT_D, 40);
    cat.dir = 1;
    if (cat.need[NEED_COMPANY] < 0.5f) cat.need[NEED_COMPANY] = 0.5f;
    keep();
    END;
}
static bool act_woken(void)
{
    BEGIN;
#if DAYLIGHT_STAGE < 4
    say(CAT_SAYS_TRILL);
#endif
    HOLD(CAT_SIT_WIDE, 6);
    HOLD(CAT_BOW, 8);
    END;
}
static bool act_stretch(void)
{
    BEGIN;
    HOLD(CAT_SIT_SHUT, 3);
    HOLD(CAT_SIT_BLINK, 2);
    HOLD(CAT_BOW, 8);
    END;
}
#if DAYLIGHT_STAGE >= 4
/* The plaything is drawn in front of the cat, so it can hide behind a
   carton or press each paw into a cushion. Like yarn, it goes away on
   interruption. All five games are silent. */
enum { WINGS_OPEN, WINGS_CLOSED, STAR, TWINKLE, PAW_LEFT, PAW_RIGHT, CARTON, LEAF, EDGE_ON, COMB };
static void toy(int prop, float x, int y)
{
    if (cat.ball < 0) cat.ball = thing_new(prop, x, y);
    thing_t *t = &cat.things[cat.ball];
    t->kind = T_TOY;
    t->prop = prop;
    t->x = x;
    t->y = y;
}
static bool act_brush(void)
{
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = 1;
    for (cat.i = 0; cat.i < 30; ++cat.i) {
        cat.j = cat.i % 10;
        cat.pose = cat.j < 6 ? CAT_RUB_A : CAT_RUB_B;
        cat.dx = cat.j < 6 ? 2 : -2;
        toy(COMB, cat.x + 16 - 4 * (cat.j < 6 ? cat.j : 10 - cat.j),
            FLOOR - (cat.j < 6 ? 24 : 32));
        if (cat.j == 4) heart(cat.x - 22, FLOOR - 40);
        YIELD;
    }
    cat.dx = 0;
    thing_drop(&cat.ball);
    HOLD(CAT_SIT_HAPPY, 4);
    END;
}
static bool act_butterfly(void)
{
    static const int8_t flutter[] = {0, -4, -7, -6, -2, 3, 5, 4};
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = -1;
    for (cat.i = 0; cat.i < 8; ++cat.i) {
        cat.pose = cat.i < 4 ? CAT_STAND : CAT_BOW_B;
        toy(cat.i & 1 ? WINGS_CLOSED : WINGS_OPEN, cat.x - 73 + 5 * cat.i, FLOOR - 32 + flutter[cat.i]);
        YIELD;
    }
    /* The butterfly stays just ahead of the nose, then doubles back to
       settle between the ears. */
    for (cat.i = 0; cat.i < 12; ++cat.i) {
        cat.x -= 5;
        cat.pose = cat.i & 1 ? CAT_WALK_A : CAT_WALK_B;
        toy(cat.i & 2 ? WINGS_CLOSED : WINGS_OPEN, cat.x - 41, FLOOR - 39 + flutter[cat.i % 8]);
        YIELD;
    }
    cat.dir = 1;
    for (cat.i = 0; cat.i < 16; ++cat.i) {
        cat.pose = cat.i < 11 ? CAT_SIT_WIDE : CAT_SIT_HAPPY;
        toy(cat.i & 2 ? WINGS_CLOSED : WINGS_OPEN, cat.x - 8 - (cat.i < 8 ? 4 * (8 - cat.i) : 0),
            FLOOR - 41 - (cat.i < 12 ? 0 : (cat.i - 11) * 5));
        YIELD;
    }
    thing_drop(&cat.ball);
    WALK(HOME_X, 6);
    HOLD(CAT_SIT_A, 2);
    END;
}
static bool act_star(void)
{
    static const int8_t arc[] = {0, 7, 13, 17, 19, 20, 19, 17, 13, 7};
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = 1;
    for (cat.i = 0; cat.i < 30; ++cat.i) {
        /* Three headers. The cat leans alternately left and right. */
        cat.j = cat.i % 10;
        cat.dx = (cat.i / 10 % 2 ? 1 : -1) * (5 - cat.j);
        cat.dy = cat.j == 0 ? -3 : 0;
        cat.pose = cat.j == 0 ? CAT_SIT_BLINK : CAT_SIT_WIDE;
        toy(STAR, cat.x + cat.dx - 8, FLOOR - 39 + cat.dy - arc[cat.j]);
        YIELD;
    }
    cat.dx = 0;
    toy(TWINKLE, cat.x - 8, FLOOR - 42);
    HOLD(CAT_SIT_HAPPY, 4);
    thing_drop(&cat.ball);
    HOLD(CAT_SIT_A, 2);
    END;
}
static bool act_knead(void)
{
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = 1;
    for (cat.i = 0; cat.i < 30; ++cat.i) {
        cat.j = (cat.i / 3) & 1;
        cat.pose = cat.i < 6 || cat.i >= 24 ? CAT_SIT_HAPPY : CAT_SIT_SHUT;
        cat.dx = cat.j ? 1 : -1;
        cat.dy = cat.i % 3 == 0 ? -2 : 0;
        toy(cat.j ? PAW_RIGHT : PAW_LEFT, cat.x - 8, FLOOR);
        YIELD;
    }
    cat.dx = 0;
    thing_drop(&cat.ball);
    HOLD(CAT_SIT_HAPPY, 4);
    END;
}
static bool act_box(void)
{
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = -1;
    toy(CARTON, HOME_X - 64, FLOOR);
    HOLD(CAT_BOW, 4);
    for (cat.i = 1; cat.i <= 8; ++cat.i) {
        cat.x -= 8;
        cat.dy = -cat.i * (8 - cat.i) * 3 / 2;
        cat.pose = CAT_LEAP;
        YIELD;
    }
    cat.dy = 0;
    cat.dir = 1;
    HOLD(CAT_SLEEP_A, 5);
    HOLD(CAT_SIT_WIDE, 5);
    HOLD(CAT_SLEEP_B, 4);
    HOLD(CAT_SIT_HAPPY, 5);
    for (cat.i = 1; cat.i <= 8; ++cat.i) {
        cat.x += 8;
        cat.dy = -cat.i * (8 - cat.i) * 3 / 2;
        cat.pose = CAT_LEAP;
        YIELD;
    }
    cat.dy = 0;
    thing_drop(&cat.ball);
    HOLD(CAT_SIT_A, 3);
    END;
}
static bool act_leaf(void)
{
    static const int8_t sway[] = {0, 3, 9, 14, 15, 13, 7, 2};
    BEGIN;
    WALK(HOME_X, 6);
    cat.dir = -1;
    for (cat.i = 0; cat.i < 16; ++cat.i) {
        cat.pose = cat.i < 11 ? CAT_STAND : CAT_PAT_A;
        toy(cat.i % 4 == 2 ? EDGE_ON : LEAF, cat.x - 37 - sway[cat.i % 8], FLOOR - 60 + 4 * cat.i);
        YIELD;
    }
    /* A paw knocks it back into the air. It tumbles down much more slowly. */
    for (cat.i = 0; cat.i <= 16; ++cat.i) {
        cat.pose = cat.i < 3 ? CAT_PAT_B : CAT_STAND;
        toy(cat.i % 4 == 1 ? EDGE_ON : LEAF, cat.x - 35 - 3 * cat.i - sway[cat.i % 8],
            FLOOR - cat.i * (16 - cat.i) * 3 / 4);
        YIELD;
    }
    HOLD(CAT_BOW, 4);
    thing_drop(&cat.ball);
    cat.dir = 1;
    HOLD(CAT_SIT_BLINK, 2);
    END;
}

// Like other playthings, the friend occupies the ball slot. The same
// cancellation path removes it immediately on care, petting or a real visit.
enum { FRIEND_BLINK=8, FRIEND_SMALL=16 };
static void hop(int x, int above, int flags)
{
    toy(cat.friend_id | flags, x, FLOOR-above);
    cat.things[cat.ball].kind = T_FRIEND;
}
static void friend_call(bool reply)
{
    if (!cat.sounds || cat.rest || cat.testing || cat.world.audio || cat.world.alarm ||
        (!reply && (cat.world.focus || night())) ||
        (cat.replied && lv_tick_elaps(cat.replied_at_ms)<1000)) return;
    if (reply) { cat.replied=true; cat.replied_at_ms=lv_tick_get(); }
    int tone=60+cat.friend_id;
#ifdef ESP_PLATFORM
    memos_short_sound(fidget_pcm, cat.sounds==CAT_QUIET ? -tone : tone);
#else
    fidget_note(tone,cat.sounds==CAT_QUIET);
#endif
}
static bool act_friend(void)
{
    BEGIN;
    cat.dir = -1;
    // Two bounds to the cat's nose. The frog has a particularly high leap.
    cat.d = cat.friend_id==3 ? 25 : cat.friend_id==5 ? 8 : 15;
    for (cat.i=0; cat.i<16; ++cat.i) {
        cat.j = cat.i%8;
        cat.pose = cat.i<8 ? CAT_SIT_WIDE : CAT_STAND;
        hop(HOME_X-176+8*cat.i, cat.d*cat.j*(8-cat.j)/16, cat.i<2 ? FRIEND_SMALL : 0);
        if (cat.i==6) friend_call(false);
        YIELD;
    }
    hop(HOME_X-56,0,FRIEND_BLINK);
    HOLD(CAT_BOW_B,2);
    hop(HOME_X-56,0,0);
    HOLD(CAT_BOW,3);
    if (cat.chase) {
        // The friend leads, the cat springs after it, then both stop together.
        for (cat.i=1;cat.i<=12;cat.i++) {
            cat.j=cat.i%6;
            hop(HOME_X-56-7*cat.i,cat.d*cat.j*(6-cat.j)/9,0);
            cat.x=HOME_X-6*cat.i;
            cat.pose=cat.i<9 ? CAT_LEAP : cat.i<11 ? CAT_PAT_A : CAT_PAT_B;
            cat.dy=cat.i<9 ? -cat.i*(8-cat.i) : 0;
            YIELD;
        }
        for (cat.i=1;cat.i<=5;cat.i++) {
            hop(HOME_X-140+3*cat.i,cat.i*(5-cat.i),0);
            cat.pose=CAT_PAT_A;
            YIELD;
        }
    } else {
        // Follow the hop with the eyes, then trade slow blinks.
        for (cat.i=0;cat.i<=10;cat.i++) {
            cat.pose=cat.i<2 || cat.i>8 ? CAT_BOW_B : CAT_SIT_WIDE;
            hop(HOME_X-56,cat.d*cat.i*(10-cat.i)/16,0);
            YIELD;
        }
        HOLD(CAT_SIT_BLINK,2);
        hop(HOME_X-56,0,FRIEND_BLINK);
        HOLD(CAT_SIT_A,2);
    }
    hop(cat.x-54,0,0);
    heart(cat.x-30,FLOOR-43);
    HOLD(CAT_SIT_HAPPY,7);
    for (cat.i=1;cat.i<=9;cat.i++) {
        cat.pose=cat.i<5 ? CAT_PAT_A : CAT_SIT_A;
        hop(cat.x-54-cat.i*8,cat.d*cat.i*(9-cat.i)/20,cat.i>=8?FRIEND_SMALL:0);
        YIELD;
    }
    thing_drop(&cat.ball);
    WALK(HOME_X,6);
    HOLD(CAT_SIT_A,2);
    END;
}
#endif
static bool (*const acts[ACTS])(void) = {act_idle, act_swish, act_wash, act_tummy, act_eat, act_poop, act_claws, act_peek, act_sneeze, act_rub,
                                         act_sleep, act_yarn, act_down,
#if DAYLIGHT_STAGE >= 4
                                         act_butterfly, act_star, act_knead, act_box, act_leaf, act_brush,
#endif
                                         act_sky, act_ask, act_petted, act_annoyed, act_woken, act_home, act_sulk,
                                         act_stretch,
#if DAYLIGHT_STAGE >= 4
                                         act_friend,
#endif
};

/* Activities that begin on the card: from the foot of the page it goes home first. */
static bool on_the_card(act_t act)
{
    return act != A_IDLE && act != A_SWISH && act != A_PETTED && act != A_ANNOYED && act != A_WOKEN && act != A_HOME && act != A_SULK &&
           act != A_STRETCH;
}
static void start(act_t act)
{
    /* What an interrupted activity had out goes with it. */
    thing_drop(&cat.bowl);
    thing_drop(&cat.ball);
    thing_drop(&cat.mark);
    cat.dx = cat.dy = 0;
    cat.hidden = cat.asleep = cat.dozing = false;
    cat.queued = -1;
    if (cat.y != FLOOR && on_the_card(act)) {
        cat.queued = act;
        act = A_HOME;
    }
    if (act != A_ASK && cat.queued != A_ASK) cat.wants = -1;
    cat.act = act;
    cat.line = 0;
    cat.running = true;
}
static bool may_ask(void)
{
    return cat.needs_on && !cat.world.focus && !cat.world.alarm && !night() && !cat.rest &&
           (!cat.asked_ever || cat.world.uptime_s - cat.asked_at_s >= ASK_EVERY_S);
}
static void choose(void)
{
    if (pile_due() && cat.pile < 0) {
        start(A_POOP);
        return;
    }
    if (may_ask())
        for (int n = 0; n < NEEDS; ++n)
            if (cat.need[n] < 0.25f) {
                start(A_ASK);
                cat.wants = n;
                return;
            }
    if (night()) {
        start(A_SLEEP);
        return;
    }
    if (cat.minute_turned) { /* sometimes it greets the new minute */
        cat.minute_turned = false;
        if (!rnd(3)) {
            start(A_RUB);
            return;
        }
    }
    if (cat.act != A_IDLE) { /* a quiet spell between two activities */
        start(A_IDLE);
        return;
    }
    static const uint8_t often[] = {A_SWISH, A_SWISH, A_SWISH, A_SWISH, A_SWISH, A_WASH, A_WASH, A_WASH, A_TUMMY, A_TUMMY, A_TUMMY,
                                    A_SNEEZE, A_RUB, A_RUB, A_CLAWS, A_CLAWS, A_PEEK, A_SLEEP, A_SLEEP, A_DOWN,
#if DAYLIGHT_STAGE >= 4
                                    A_BUTTERFLY, A_STAR, A_KNEAD, A_BOX, A_LEAF,
#endif
    };
    /* Where there is a sun or a moon within reach it has a go at it now and then. */
    if (cat.sky_r && !rnd(9)) {
        start(A_SKY);
        return;
    }
    uint32_t pick = rnd(sizeof(often) + 2);
    if (pick < sizeof(often)) start((act_t)often[pick]);
    /* Bored, it plays by itself. With needs off it eats and plays now and then for the look of it. */
    else if (pick == sizeof(often)) start(cat.needs_on ? (cat.need[NEED_PLAY] < 0.5f ? A_YARN : A_SWISH) : A_YARN);
    else start(cat.needs_on ? A_IDLE : A_EAT);
}
static void tick(void)
{
    ++cat.ticks;
    if (!cat.running) choose();
    if (!acts[cat.act]()) {
        cat.running = false;
        cat.dx = cat.dy = 0;
        if (cat.queued >= 0) start((act_t)cat.queued);
        else if (cat.y != FLOOR) start(A_HOME);
        /* It does not stay sitting on the time. */
        else if (cat.act != A_HOME && fabsf(cat.x - HOME_X) > 4) start(A_HOME);
    }
    for (int n = 0; n < THINGS; ++n) {
        thing_t *thing = &cat.things[n];
        if (thing->kind == T_NONE) continue;
        thing->y -= thing->rise;
        if (thing->until && thing->until <= cat.ticks) thing->kind = T_NONE;
    }
    cat.things[THINGS].kind = T_NONE;
}

/* ---- touch ---- */
static bool on_pile(int x, int y)
{
    if (y < FLOOR-45 || y >= FLOOR+4) return false;
    // Keep the enlarged tap area off the resting cat and clock.
    return (cat.pile >= 0 && abs(x-PILE_X)<=21) ||
           (cat.guest_pile >= 0 && abs(x-GUEST_PILE_X)<=21);
}
static bool on_cat(int x, int y)
{
    /* The frame it is drawn in, and no wider on the clock card, where the time beside it stays the clock's.
       On open ground a finger is wider than the cat, and what is near it counts. */
    int tall = cat.act == A_ASK && cat.mark >= 0 ? U(48) : CAT_ART_H * CELL; /* the "!" over its head is the cat too */
#if DAYLIGHT_STAGE >= 4
    x -= cat.dx * cat.dir;
    y -= cat.dy;
#endif
    return !cat.hidden && fabsf(x - cat.x) <= CAT_ART_W * CELL / 2 + place.around && y <= cat.y + 4 + place.around &&
           y >= cat.y - tall - place.around;
}
#if DAYLIGHT_STAGE >= 4
static bool on_friend(int x, int y)
{
    if (cat.act!=A_FRIEND || cat.ball<0 || cat.ball>=THINGS) return false;
    const thing_t *t=&cat.things[cat.ball];
    return t->kind==T_FRIEND && fabsf(x-t->x)<=24 && fabsf(y-(t->y-16))<=23;
}
static bool finish_activity(void)
{
    return cat.act == A_EAT || cat.act == A_YARN || cat.act == A_SNEEZE || cat.act == A_SKY ||
           cat.act == A_PEEK || cat.act == A_POOP || cat.act == A_DOWN;
}
static void pet(pet_t kind)
{
    if (finish_activity()) {
        /* Acknowledge the touch without dropping a meal, game or climb. */
        speak(CAT_SAYS_MEOW, true);
        return;
    }
    static const cat_says_t sounds[] = {CAT_SAYS_PURR, CAT_SAYS_TRILL, CAT_SAYS_PURR, CAT_SAYS_MEOW,
                                       CAT_SAYS_TRILL, CAT_SAYS_TRILL, CAT_SAYS_PURR};
    start(A_PETTED);
    cat.pet = kind;
    cat.i = 0;
    act_petted();
    /* A new tap replaces the last heart instead of filling the prop pool. */
    for (int n = 0; n < THINGS; ++n)
        if (cat.things[n].kind == T_PROP && cat.things[n].prop == CAT_HEART) cat.things[n].kind = T_NONE;
    heart(cat.x + U(4), cat.y - U(34));
    given(NEED_COMPANY);
    speak(cat.world.focus && kind < PET_STROKE ? CAT_SAYS_MEOW : sounds[kind], true);
}
static void next_pet(void)
{
    pet((pet_t)cat.tap_count);
    if (cat.act == A_PETTED) cat.tap_count = (cat.tap_count + 1) % PET_STROKE;
}
#endif
/* A touch at (x, y) on the page; true when it was the cat's. */
static void clean_pile(bool guest)
{
    thing_drop(guest ? &cat.guest_pile : &cat.pile);
    say(CAT_SAYS_TRILL);
    keep();
}

static bool touched(int x, int y)
{
    if (on_pile(x, y)) {
        clean_pile(cat.guest_pile>=0 && (cat.pile<0 || abs(x-GUEST_PILE_X)<abs(x-PILE_X)));
        return true;
    }
#if DAYLIGHT_STAGE >= 4
    if (on_friend(x,y)) {
        if (cat.ticks>=cat.friend_heart_until) {
            const thing_t *t=&cat.things[cat.ball];
            heart(t->x,t->y-34);
            cat.friend_heart_until=cat.ticks+6;
            friend_call(true);
        }
        return true;
    }
#endif
    if (!on_cat(x, y)) return false;
#if DAYLIGHT_STAGE >= 4
    if (cat.asleep) {
        start(A_WOKEN);
        speak(cat.world.focus ? CAT_SAYS_MEOW : CAT_SAYS_TRILL, true);
    } else if (cat.wants >= 0) {
        int wants = cat.wants;
        cat.ignored[wants] = 0;
        if (wants == NEED_COMPANY) pet(PET_TAP);
        else {
            start(wants == NEED_FOOD ? A_EAT : A_YARN);
            speak(CAT_SAYS_MEOW, true);
        }
    } else {
        next_pet();
    }
#else
    uint8_t recent = 0;
    for (uint8_t n = 0; n < cat.tap_count; ++n)
        if (cat.ticks - cat.taps[n] < 24) cat.taps[recent++] = cat.taps[n];
    if (recent == 4) memmove(cat.taps, cat.taps + 1, sizeof(cat.taps[0]) * --recent);
    cat.taps[recent++] = cat.ticks;
    cat.tap_count = recent;
    if (cat.asleep) start(A_WOKEN);
    else if (cat.act == A_ASK && cat.wants >= 0) {
        int wants = cat.wants;
        cat.ignored[wants] = 0;
        start(wants == NEED_FOOD ? A_EAT : wants == NEED_PLAY ? A_YARN : A_PETTED);
    } else if (recent >= 4) {
        cat.tap_count = 0;
        start(A_ANNOYED);
    } else if (cat.act == A_IDLE || cat.act == A_SWISH || cat.act == A_PETTED || cat.act == A_HOME || cat.act == A_WASH ||
               cat.act == A_TUMMY || cat.act == A_SULK || cat.act == A_STRETCH)
        start(A_PETTED);
#endif
    return true;
}

/* ---- the screen ---- */
static int ink_of(int cell)
{
    static const int coats[CAT_COATS][2] = {{KIT_PAPER, KIT_MUTED}, {KIT_YELLOW, KIT_SKY}, {KIT_SKY, KIT_DEEP}};
    switch (cell) {
    case 1: return KIT_INK;
    case 2: return coats[cat.coat][0];
    case 3: return coats[cat.coat][1];
    case 4: return cat.coat == CAT_GINGER ? KIT_SKY : KIT_YELLOW; /* yarn and hearts stay apart from a yellow coat */
    case 5: return KIT_SKY;
    case 6: return KIT_DEEP;
    default: return PINK;
    }
}
static int cell_at(const uint8_t *cells, int index)
{
    return cells[index >> 1] >> ((index & 1) * 4) & 15;
}
static lv_area_t box_of(float x, float y, int w, int h)
{
    int left = (int)lroundf(x) - w * CELL / 2, top = (int)lroundf(y) - h * CELL;
    return (lv_area_t){left, top, left + w * CELL - 1, top + h * CELL - 1};
}
static void draw_cells(lv_layer_t *layer, const lv_area_t *page, const uint8_t *cells, int w, int h, lv_area_t at, bool flip)
{
    const lv_area_t *clip = &layer->_clip_area;
    if (page->x1 + at.x2 < clip->x1 || page->x1 + at.x1 > clip->x2 || page->y1 + at.y2 < clip->y1 || page->y1 + at.y1 > clip->y2) return;
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w;) {
            int cell = cell_at(cells, r * w + (flip ? w - 1 - c : c)), run = 1;
            while (c + run < w && cell_at(cells, r * w + (flip ? w - 1 - c - run : c + run)) == cell) ++run;
            if (cell) kit_fill(layer, page, at.x1 + c * CELL, at.y1 + r * CELL, run * CELL, CELL, ink_of(cell));
            c += run;
        }
}
static lv_area_t cat_box(void)
{
    return box_of(cat.x + cat.dx * cat.dir, (float)(cat.y + cat.dy), CAT_ART_W, CAT_ART_H);
}
#if DAYLIGHT_STAGE >= 4
/* Small foreground sprites use the same pixel grid as the cat.
   The paws follow its chosen coat. */
typedef struct { uint8_t w, h; const char *rows; } toy_art_t;
static const toy_art_t toys[] = {
    [WINGS_OPEN] = {9, 7,
        "..#...#.."
        "##.#.#.##"
        "#p##.##p#"
        "#pwy#ywp#"
        ".#yp#py#."
        ".#p#.#p#."
        "..#...#.."},
    [WINGS_CLOSED] = {9, 7,
        "..#...#.."
        "...#.#..."
        "..##.##.."
        "..#p#p#.."
        "..#y#y#.."
        "...#.#..."
        "........."},
    [STAR] = {7, 7,
        "...#..."
        "..#y#.."
        "##ywy##"
        "#yyyyy#"
        ".#yyy#."
        ".#y#y#."
        ".##.##."},
    [TWINKLE] = {7, 7,
        "...w..y"
        "...y..."
        "..yyy.."
        "wywwwyw"
        "..yyy.."
        "...y..."
        "y..w..."},
    [PAW_LEFT] = {14, 7,
        "..####..####.."
        "..#oo#..#oo#.."
        ".##oo####oo##."
        "#y#oo#yy####y#"
        "#py##yypppppp#"
        ".#pppppppppp#."
        "..##########.."},
    [PAW_RIGHT] = {14, 7,
        "..####..####.."
        "..#oo#..#oo#.."
        ".##oo####oo##."
        "#y####yy#oo#y#"
        "#ppppppyy##yp#"
        ".#pppppppppp#."
        "..##########.."},
    [CARTON] = {20, 9,
        "####################"
        "#yyyyyyyyyyyyyyyyyy#"
        "##yy############yy##"
        ".#wwwyyyyyyyyyyyyy#."
        ".#w#wyydydydyyyyyy#."
        ".#wwwyyyyyyyyyyyyy#."
        ".#yyyyyydddyyyyyyd#."
        ".#yyyyydddddyyyydd#."
        ".##################."},
    [LEAF] = {7, 7,
        ".....##"
        "...##y#"
        "..#yyw#"
        ".#yywy#"
        ".#ywy#."
        ".#wy#.."
        "#.##..."},
    [EDGE_ON] = {7, 7,
        "......."
        ".....##"
        "....#y#"
        "...#y#."
        "..#y#.."
        ".#y#..."
        "#.#...."},
    [COMB] = {10, 6,
        "........##"
        ".#######y#"
        "#pwpppyy#."
        "########.."
        "#w#w#w#..."
        ".#.#.#...."},
};
static void draw_toy(lv_layer_t *layer, const lv_area_t *page, const thing_t *t)
{
    const toy_art_t *art = &toys[t->prop];
    lv_area_t box = box_of(t->x, t->y, art->w, art->h);
    for (int r = 0; r < art->h; ++r) {
        const char *row = art->rows + r * art->w;
        for (int c = 0; c < art->w;) {
            char ch = row[c];
            int run = 1;
            while (c + run < art->w && row[c + run] == ch) ++run;
            if (ch != '.') {
                int ink = ch == '#' ? KIT_INK : ch == 'y' ? KIT_YELLOW : ch == 'p' ? PINK :
                          ch == 'o' ? cat_look_fur(&cat.look) : ch == 'w' ? KIT_PAPER : KIT_DEEP;
                kit_fill(layer, page, box.x1 + c * CELL, box.y1 + r * CELL, run * CELL, CELL, ink);
            }
            c += run;
        }
    }
}
#endif
// Three staggered wisps curl upward, thin out and fade. The regular cat
// timer advances them at four frames per second only while Home is awake.
static void draw_pile(lv_layer_t *layer, const lv_area_t *page, int x, int scale, unsigned phase)
{
    const cat_prop_art_t *art=&cat_props[CAT_PILE];
    int left=x-art->w*scale/2, top=FLOOR-art->h*scale;
    if (page->x1+left+art->w*scale<=layer->_clip_area.x1 ||
        page->x1+left>layer->_clip_area.x2 || page->y1+FLOOR<=layer->_clip_area.y1 ||
        page->y1+top-8*scale>layer->_clip_area.y2) return;
    for (int r=0;r<art->h;++r) {
        for (int c=0;c<art->w;) {
            int cell=cell_at(art->cells,r*art->w+c), n=1;
            while (c+n<art->w && cell_at(art->cells,r*art->w+c+n)==cell) ++n;
            if (cell) kit_fill(layer,page,left+scale*c,top+scale*r,scale*n,scale,cat_pile_ink[cell]);
            c+=n;
        }
    }
    static const int8_t curve[]={0,0,1,1,0,0,-1,-1};
    static const int mist[]={0xe5ff9c,0xb2eb85,0x76c495,0x61988f};
    for (int i=0;i<3;++i) {
        int count=(i==1 ? 7 : 5)+((phase+2*i)/4)%2;
        for (int h=0;h<count;++h) {
            int bend=curve[(h+2*i-phase)&7];
            int px=x+(i-1)*3*scale+2*bend-1;
            int y=top-(h+1)*scale+(i==1 ? 0 : scale);
            kit_fill(layer,page,px,y,2,scale,mist[h/2]);
        }
    }
}

static lv_area_t thing_box(const thing_t *thing)
{
#if DAYLIGHT_STAGE >= 4
    if (thing->kind == T_FRIEND) {
        int s=thing->prop&FRIEND_SMALL ? 1 : 2, x=thing->x, y=thing->y;
        return (lv_area_t){x-10*s,y-16*s,x+10*s-1,y-1};
    }
    if (thing->kind == T_TOY) return box_of(thing->x, thing->y, toys[thing->prop].w, toys[thing->prop].h);
#endif
    if (thing->kind == T_SCRATCH) return (lv_area_t){(int)thing->x, (int)thing->y, (int)thing->x + 3 * CELL - 1, (int)thing->y + 4 * CELL - 1};
    lv_area_t box = box_of(thing->x, thing->y, cat_props[thing->prop].w, cat_props[thing->prop].h);
    if (thing->prop == CAT_PILE) box.y1-=8*CELL;
    if (thing->thread) {
        int from = (int)lroundf(thing->from);
        if (from < box.x1) box.x1 = from;
        if (from > box.x2) box.x2 = from;
    }
    return box;
}
#if DAYLIGHT_STAGE >= 4
typedef struct { lv_layer_t *layer; const lv_area_t *page; int x, y; } portrait_t;
static void friend_pixel(void *ctx, int x, int y, int s, int rgb)
{
    portrait_t *at=ctx;
    kit_fill(at->layer,at->page,at->x+x,at->y+y,s,s,rgb);
}
static void draw_friend(lv_layer_t *layer, const lv_area_t *page, const thing_t *t)
{
    int scale=t->prop & FRIEND_SMALL ? 1 : 2;
    portrait_t at={layer,page,(int)t->x,(int)t->y-8*scale};
    hatch_portrait(t->prop&7,scale,t->prop&FRIEND_BLINK,false,friend_pixel,&at);
}
static void draw_pet(lv_layer_t *layer, const lv_area_t *page)
{
    lv_area_t at = cat_box();
    const lv_area_t *clip = &layer->_clip_area;
    if (page->x1 + at.x2 < clip->x1 || page->x1 + at.x1 > clip->x2 || page->y1 + at.y2 < clip->y1 || page->y1 + at.y1 > clip->y2) return;
    cat_sprite_t pet;
    cat_look_sprite(&pet, cat.pose, &cat.look);
    for (int y = 0; y < CAT_ART_H; ++y) {
        for (int x = 0; x < CAT_ART_W;) {
            int ink = pet.cells[y][x], n = 1;
            while (x+n < CAT_ART_W && pet.cells[y][x+n] == ink) ++n;
            int left = cat.dir < 0 ? CAT_ART_W-x-n : x;
            if (ink) kit_fill(layer, page, at.x1 + left*CELL, at.y1 + y*CELL, n*CELL, CELL, pet.palette[ink]);
            x += n;
        }
    }
}
#endif
#if DAYLIGHT_STAGE >= 4
static int visit_pile_x(bool guest)
{
    if (FLOOR<100) return guest ? 187 : 299;
    return guest ? GUEST_PILE_X : PILE_X;
}
#endif
static void draw(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t page;
    lv_obj_get_coords(lv_event_get_target(event), &page);
#if DAYLIGHT_STAGE >= 4
    if(!cat.testing && visits_active()) {
        visit_care_t care=visits_care_state();
        care.pile[0]=cat.guest_pile>=0;
        care.pile[1]=cat.pile>=0;
        care.squat[0]=care.pile[0] && cat.guest_since_s && cat.world.uptime_s-cat.guest_since_s<2;
        care.squat[1]=care.pile[1] && cat.pile_since_s && cat.world.uptime_s-cat.pile_since_s<2;
        visit_scene_draw(layer,&page,FLOOR,visits_away(),visits_peer(),visits_elapsed(),visits_cheer_age(),&care);
        if (!visits_away()) {
            int scale=FLOOR<100 ? 2 : CELL;
            unsigned phase=visits_elapsed()/250;
            if (care.pile[0]) draw_pile(layer,&page,visit_pile_x(true),scale,phase);
            if (care.pile[1]) draw_pile(layer,&page,visit_pile_x(false),scale,phase);
        }
        return;
    }
#endif
    for (int n = 0; n < THINGS; ++n) {
        const thing_t *thing = &cat.things[n];
        if (thing->kind == T_NONE || thing->kind == T_TOY || thing->hide) continue;
#if DAYLIGHT_STAGE >= 4
        if (thing->kind == T_FRIEND) {
            draw_friend(layer,&page,thing);
            continue;
        }
#endif
        if (thing->kind == T_SCRATCH) {
            if (!thing->prop) {
                kit_fill(layer, &page, (int)thing->x, (int)thing->y, CELL, 3 * CELL, KIT_SKY);
                kit_fill(layer, &page, (int)thing->x + 2 * CELL, (int)thing->y + CELL, CELL, 3 * CELL, KIT_SKY);
                continue;
            }
            /* On the sun and the moon the marks are dark, and only where the disc is lit: a moon is not all there. */
            for (int stroke = 0; stroke < 2; ++stroke)
                for (int cell = 0; cell < 3; ++cell) {
                    int x = (int)thing->x + stroke * 2 * CELL, y = (int)thing->y + (stroke + cell) * CELL;
                    if (!cat.sky_lit || cat.sky_lit(x + CELL / 2, y + CELL / 2)) kit_fill(layer, &page, x, y, CELL, CELL, KIT_DEEP);
                }
            continue;
        }
        if (thing->prop == CAT_PILE) {
            draw_pile(layer,&page,(int)thing->x,CELL,cat.ticks/2);
            continue;
        }
        const cat_prop_art_t *art = &cat_props[thing->prop];
        if (thing->thread) { /* the thread it has unwound */
            int from = (int)lroundf(thing->from), to = (int)lroundf(thing->x), a = from < to ? from : to, b = from < to ? to : from;
            if (b > a) kit_fill(layer, &page, a, (int)lroundf(thing->y) - CELL, b - a, CELL, ink_of(4));
        }
        draw_cells(layer, &page, art->cells, art->w, art->h, box_of(thing->x, thing->y, art->w, art->h), false);
    }
#if DAYLIGHT_STAGE < 4
    if (!cat.hidden) draw_cells(layer, &page, cat_poses[cat.pose], CAT_ART_W, CAT_ART_H, cat_box(), cat.dir < 0);
#else
    if (!cat.hidden) draw_pet(layer, &page);
    if (cat.ball >= 0 && cat.ball < THINGS && cat.things[cat.ball].kind == T_TOY)
        draw_toy(layer, &page, &cat.things[cat.ball]);
#endif
}
static void smudge(const lv_area_t *box)
{
    lv_area_t page, area = *box;
    lv_obj_get_coords(cat.stage, &page);
    lv_area_move(&area, page.x1, page.y1);
    lv_obj_invalidate_area(cat.stage, &area);
}
static void item(lv_area_t *was, bool *was_shown, uint32_t *sig, bool shown, lv_area_t now, uint32_t now_sig)
{
    if (shown == *was_shown && (!shown || (now_sig == *sig && !memcmp(was, &now, sizeof(now))))) return;
    if (*was_shown) smudge(was);
    if (shown) smudge(&now);
    *was = now;
    *was_shown = shown;
    *sig = now_sig;
}
/* Asks for the parts of the page that changed since the last frame to be drawn again. */
static void show(void)
{
    if (!cat.stage) return;
    item(&cat.was, &cat.was_shown, &cat.sig, !cat.hidden, cat_box(), cat.pose | (cat.dir < 0) << 8 | cat.coat << 9);
    for (int n = 0; n < THINGS; ++n) {
        thing_t *thing = &cat.things[n];
        bool shown = thing->kind != T_NONE && !thing->hide;
        uint32_t sig=thing->kind << 8 | thing->prop;
        if (shown && thing->kind==T_PROP && thing->prop==CAT_PILE) sig|=((cat.ticks/2)%8)<<16;
        item(&thing->was, &thing->was_shown, &thing->sig, shown, shown ? thing_box(thing) : thing->was, sig);
    }
}
static bool showing(void)
{
    return cat.stage && !cat.rest && !lock_locked() && lv_obj_is_visible(cat.stage);
}
#if DAYLIGHT_STAGE >= 4
static lv_obj_t *visit_progress, *answer_bar;
static enum { PLAIN, SEARCH, ASK, WAIT, CARE } visit_panel;
static bool on_home;
static void settle(void);

// Count only lit Scenic Home ticks. A fresh hatch greets the cat at the
// next idle moment. Older friends take turns with a little randomness.
static void friend_arrival(void)
{
    if (FLOOR!=GROUND || !on_home || visit_panel!=PLAIN) return;
    if (cat.friend_wait) --cat.friend_wait;
    bool idle=cat.act==A_IDLE || cat.act==A_SWISH;
    if ((!idle && cat.act!=A_PEEK && cat.act!=A_SLEEP) ||
        cat.y!=FLOOR || (pile_due() && cat.pile<0)) return;
    int id=hatch_take_new_friend();
    if (id<0) {
        if (!idle || cat.friend_wait || night() || fabsf(cat.x-HOME_X)>4) return;
        unsigned mask=hatch_friends();
        if (!mask) { cat.friend_wait=90*1000/TICK_MS; return; }
        unsigned others=mask & ~(1u<<cat.friend_id);
        if (others && cat.friend_ready) mask=others;
        unsigned pick=rnd(__builtin_popcount(mask));
        while (pick>0) { mask &= mask-1; --pick; }
        id=__builtin_ctz(mask);
    }
    cat.friend_ready=true;
    cat.friend_wait=(90+rnd(91))*1000/TICK_MS;
    cat.friend_id=id;
    cat.chase=!night() && !cat.chase;
    // A first hello can replace an ambient peek or nap. Meals, care and
    // sky climbs finish normally. At night the cat watches, then sleeps.
    if (!idle) { settle(); cat.x=HOME_X; }
    start(A_FRIEND);
}
static bool visiting, rewarded, walked_out;
static unsigned last_print, applied;
static void hide_panel(void)
{
    if(visit_progress)lv_obj_delete(visit_progress);
    visit_progress=answer_bar=NULL;
    visit_panel=PLAIN;
}
static void end_visit(void)
{
    on_home=false;
    visits_stop();
    hide_panel();
    if(visiting && cat.stage) lv_obj_invalidate(cat.stage);
    visiting=false;
}
static void cancel_search(lv_event_t *e)
{
    (void)e;
    end_visit();
}

static void answer_visit(lv_event_t *e)
{
    visits_answer(lv_event_get_user_data(e)!=NULL);
}

static void invitation(bool outgoing)
{
    bool ru=lang()==LANG_RUSSIAN;
    lv_obj_t *panel=visit_progress=kit_box(cat.stage,10,FLOOR<100?13:40,300,126,KIT_INK);
    lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *picture=kit_box(panel,6,7,64,56,KIT_PANEL);
    lv_obj_add_event_cb(picture,visit_portrait,LV_EVENT_DRAW_MAIN,(void *)visits_peer());
    const char *title=outgoing?(ru?"Ждём ответа":"Invite sent"):(ru?"Отпустить кота?":"Let your cat visit?");
    kit_fitted(panel,80,12,216,title,KIT_BODY,KIT_YELLOW);
    const char *hint=outgoing?(ru?"Друг решает":"Waiting for their answer"):
                             (ru?"30 сек. Звонок вернёт кота":"30 sec. Ring to call home");
    kit_fitted(panel,80,39,215,hint,KIT_SMALL,KIT_PAPER);
    answer_bar=kit_box(panel,80,58,211,3,KIT_SKY);
    if(outgoing)
        kit_button(panel,7,70,286,50,tr("Cancel"),KIT_DEEP,KIT_PAPER,cancel_search,NULL);
    else {
        kit_button(panel,7,70,140,50,ru?"Отказать":"Decline",KIT_PANEL,KIT_PAPER,answer_visit,NULL);
        kit_button(panel,153,70,140,50,ru?"Отпустить":"Allow",KIT_ROYAL,KIT_PAPER,answer_visit,panel);
    }
}

static void visit_needs(unsigned mask)
{
    if(mask&(1u<<CAT_FEED))given(NEED_FOOD);
    if(mask&(1u<<CAT_PLAY))given(NEED_PLAY);
    if(mask&((1u<<CAT_PET)|(1u<<CAT_BRUSH)))given(NEED_COMPANY);
}
static bool visit_frame(void)
{
    if (!ui_visits_ready()) {
        end_visit();
        ui_invite_dock(false);
        return false;
    }
    if(!on_home) { on_home=true; visits_resume(); }
    visits_tick();
    if (visits_take_pile() && cat.guest_pile < 0) {
        cat.guest_pile = thing_new(CAT_PILE, GUEST_PILE_X, FLOOR);
        cat.guest_since_s = cat.world.uptime_s;
        keep();
        show();
    }
    ui_invite_dock(visits_available());
    int next=visits_asking()?ASK:visits_waiting()?WAIT:visits_finding()?SEARCH:PLAIN;
    if(FLOOR<100 && visits_active() && !visits_away())next=CARE;
    if(next!=(int)visit_panel) {
        hide_panel();
        visit_panel=next;
        if(next==SEARCH) {
            bool small=FLOOR<100;
            visit_progress=kit_button(cat.stage,small?178:10,FLOOR-49,small?128:168,46,
                lang()==LANG_RUSSIAN?"Поиск > Стоп":"Finding > Stop", KIT_DEEP,KIT_PAPER,cancel_search,NULL);
        } else if(next==CARE)visit_progress=ui_classic_care(cat.stage);
        else if(next!=PLAIN)invitation(next==WAIT);
    }
    if(answer_bar) {
        uint32_t elapsed=visits_prompt_ms();
        lv_obj_set_width(answer_bar,elapsed<20000?211-(int)(211*elapsed/20000):0);
    }
    if (visiting!=visits_active()) {
        visiting=visits_active();
        rewarded=false;
        settle();
        cat.x=HOME_X;
        cat.dir=1;
        if(visiting) { walked_out=visits_away(); last_print=0; applied=0; }
        else {
            if(walked_out)paw_step();
            start(A_STRETCH);
        }
        lv_obj_invalidate(cat.stage);
    }
    if(!visiting)return false;
    if (pile_due()) {
        if (!walked_out) leave_pile();
        /* Older hosts cannot receive this event. Keep it until home. */
        if (!walked_out || visits_leave_pile()) cat.owes_at_s = 0;
    }
    if(walked_out && last_print<4 && visits_elapsed()/375>=last_print) {
        ++last_print;
        paw_step();
    }
    if(walked_out) {
        unsigned received=visits_received_care();
        if(received)rewarded=true;
        visit_needs(received&~applied);
        applied=received;
    }
    if(!rewarded && visits_elapsed()>=8000 && cat.needs_on) {
        rewarded=true;
        given(NEED_COMPANY);
        given(NEED_PLAY);
    }
    lv_area_t area={FLOOR<100?178:32,FLOOR-68,FLOOR<100?305:287,FLOOR-1};
    if (!walked_out && cat.guest_pile>=0) area.x1=FLOOR<100 ? 178 : 10;
    if (!walked_out && cat.pile>=0) area.x2=FLOOR<100 ? 308 : 315;
    smudge(&area);
    return true;
}

static bool visit_on_pile(int x,int y)
{
    if (y<FLOOR-(FLOOR<100 ? 34 : 45) || y>=FLOOR+3) return false;
    int reach=FLOOR<100 ? 15 : 21;
    return (cat.guest_pile>=0 && abs(x-visit_pile_x(true))<=reach) ||
           (cat.pile>=0 && abs(x-visit_pile_x(false))<=reach);
}
static bool visit_hit(int x,int y)
{
    if(visits_away())return visit_scene_bell(x,y,FLOOR);
    if (visit_on_pile(x,y)) return true;
    return y>=FLOOR-68 && y<FLOOR &&
           (FLOOR<100 ? x>=178 && x<=305 : x>=43 && x<=277);
}

static void visit_tap(int x,int y)
{
    if(visits_away()) {
        visits_recall();
        visiting=false;
        settle();
        cat.x=HOME_X;
        cat.dir=1;
        start(A_STRETCH);
    } else {
        if (visit_on_pile(x,y)) {
            clean_pile(x<=(FLOOR<100?242:160));
            lv_obj_invalidate(cat.stage);
            return;
        }
        int middle=FLOOR<100?242:160;
        if(abs(x-middle)>(FLOOR<100?8:24))visits_select(x<middle);
        visits_cheer();
    }
    lv_obj_invalidate(cat.stage);
}
#endif

static void beat(lv_timer_t *timer)
{
    (void)timer;
    if (cat.testing) return;
#if DAYLIGHT_STAGE >= 4
    if(!showing()) { end_visit(); return; }
    if(visit_frame())return;
    if (cat.act==A_FRIEND && (!on_home || visit_panel!=PLAIN)) settle();
    friend_arrival();
    float last_x=cat.x;
    cat_pose_t last_pose=cat.pose;
#else
    if(!showing())return;
#endif
    tick();
#if DAYLIGHT_STAGE >= 4
    if(cat.y==FLOOR && cat.x!=last_x && last_pose!=cat.pose &&
       (cat.pose==CAT_WALK_A || cat.pose==CAT_WALK_B))paw_step();
#endif
    show();
}
static void hit_test(lv_event_t *event)
{
    lv_hit_test_info_t *info = lv_event_get_hit_test_info(event);
    lv_area_t page;
    lv_obj_get_coords(cat.stage, &page);
    int x = info->point->x - page.x1, y = info->point->y - page.y1;
#if DAYLIGHT_STAGE >= 4
    if(visits_active()) { info->res=!cat.rest && visit_hit(x,y); return; }
    if(on_friend(x,y)) { info->res=!cat.rest; return; }
#endif
    info->res = !cat.rest && (on_pile(x, y) || on_cat(x, y));
}
static void tapped(lv_event_t *event)
{
    lv_indev_t *pointer = lv_event_get_indev(event);
    if (!pointer || !cat.stage) return;
    lv_point_t at;
    lv_area_t page;
    lv_indev_get_point(pointer, &at);
    lv_obj_get_coords(cat.stage, &page);
#if DAYLIGHT_STAGE >= 4
    if(visits_active()) {
        if(visit_hit(at.x-page.x1,at.y-page.y1))visit_tap(at.x-page.x1,at.y-page.y1);
        return;
    }
#endif
    if (touched(at.x - page.x1, at.y - page.y1)) show();
}
#if DAYLIGHT_STAGE >= 4
static bool can_pet(void)
{
    return !visits_active() && cat.on && showing() && !cat.hidden && cat.wants < 0 && !cat.world.alarm;
}
bool cat_sky_target(int screen_x, int screen_y)
{
    // The scenic page is at the origin when the launcher is at rest.
    if (!cat.on || !cat.sky_r || !showing() || visits_active() ||
        visits_finding() || visits_asking() || visits_waiting()) return false;
    int dx = screen_x - cat.sky_x, dy = screen_y - cat.sky_y;
    int reach = cat.sky_r + 26; // same fingertip allowance as held_on_home
    return dx * dx + dy * dy <= reach * reach;
}
bool cat_pet_target(int screen_x, int screen_y)
{
    if (!can_pet()) return false;
    lv_area_t page;
    lv_obj_get_coords(cat.stage, &page);
    int x = screen_x - page.x1, y = screen_y - page.y1;
    if (on_pile(x, y) || on_friend(x,y) || !on_cat(x, y)) return false;
    lv_point_t point = {screen_x, screen_y};
    return !lv_indev_search_obj(lv_layer_sys(), &point) && !lv_indev_search_obj(lv_layer_top(), &point) &&
           lv_indev_search_obj(lv_screen_active(), &point) == cat.stage;
}
void cat_pet_gesture(bool rub)
{
    if (!can_pet()) return;
    pet(rub ? PET_CHIN : PET_STROKE);
    show();
}
#endif
bool cat_held(int x, int y)
{
    if (!cat.on || !cat.stage || cat.rest) return false;
#if DAYLIGHT_STAGE >= 4
    if (cat_pet_target(x, y)) {
        cat_pet_gesture(true);
        return true;
    }
#endif
    lv_area_t page;
    lv_obj_get_coords(cat.stage, &page);
    x -= page.x1;
    y -= page.y1;
#if DAYLIGHT_STAGE >= 4
    if(visits_active()) {
        if(!visit_hit(x,y))return false;
        visit_tap(x,y);
        return true;
    }
#endif
    if (y < 0 || y >= place.tall || !(on_pile(x, y) || on_cat(x, y))) return false;
    if (touched(x, y)) show();
    return true;
}
static void gone(lv_event_t *event)
{
    if (lv_event_get_target(event) != cat.stage) return;
    cat.stage=NULL;
#if DAYLIGHT_STAGE >= 4
    visit_progress=NULL; // child of the deleted stage
    end_visit();
#endif
    if (cat.timer) lv_timer_delete(cat.timer);
    cat.timer = NULL;
}
static void forget_drawn(void)
{
    cat.was_shown = false;
    for (int n = 0; n <= THINGS; ++n) cat.things[n].was_shown = false;
}
static void settle(void);
static void attach(lv_obj_t *page);
void cat_attach_at(lv_obj_t *page, const cat_place_t *where)
{
    load();
    if (!where) where = &on_the_clock_card;
    if (page && memcmp(where, &place, sizeof(place))) { /* another page: it is in its place there, with its pile */
        bool pile = cat.pile >= 0;
        place = *where;
        settle();
        if (pile) cat.things[cat.pile].x = (float)PILE_X, cat.things[cat.pile].y = (float)FLOOR;
        if (cat.guest_pile >= 0) {
            cat.things[cat.guest_pile].x = GUEST_PILE_X;
            cat.things[cat.guest_pile].y = FLOOR;
        }
        cat.x = (float)HOME_X;
        cat.sky_r = 0;
    }
    attach(page);
}
void cat_attach(lv_obj_t *page) { cat_attach_at(page, NULL); }
void cat_sky(int x, int y, int radius, bool (*lit)(int x, int y))
{
    cat.sky_x = x;
    cat.sky_y = y;
    cat.sky_r = radius;
    cat.sky_lit = lit;
}
static void attach(lv_obj_t *page)
{
    if (cat.stage) { /* the page it was on is going */
#if DAYLIGHT_STAGE >= 4
        end_visit();
#endif
        lv_obj_t *old = cat.stage;
        cat.stage = NULL;
        if (cat.timer) lv_timer_delete(cat.timer);
        cat.timer = NULL;
        lv_obj_remove_event_cb(old, gone);
    }
    forget_drawn();
    if (!page || !cat.on) return;
    lv_obj_t *stage = cat.stage = lv_obj_create(page);
    lv_obj_remove_style_all(stage);
    lv_obj_remove_flag(stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(stage, 0, 0);
    lv_obj_set_size(stage, 320, place.tall);
    /* Only a touch on the cat itself is the cat's. */
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(stage, hit_test, LV_EVENT_HIT_TEST, NULL);
    lv_obj_add_event_cb(stage, draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(stage, gone, LV_EVENT_DELETE, NULL);
    ui_bind_tap(stage, tapped, NULL);
    // The page can paint the resumed pose before its first animation tick.
    // Remember its bounds now so a moving cat clears that entire first pose.
    show();
    cat.timer = lv_timer_create(beat, TICK_MS, NULL);
    if (cat.rest) lv_timer_pause(cat.timer);
}
/* Stop the current activity but leave any piles on the ground. */
static void settle(void)
{
    int pile = cat.pile;
    for (int n = 0; n <= THINGS; ++n)
        if (n != pile && n != cat.guest_pile) cat.things[n].kind = T_NONE;
    cat.bowl = cat.ball = cat.mark = cat.queued = cat.wants = -1;
    cat.y = FLOOR;
    cat.x = card(cat.x);
    cat.dx = cat.dy = 0;
    cat.hidden = cat.asleep = cat.running = false;
    cat.act = A_IDLE;
    cat.line = 0;
    cat.pose = CAT_SIT_A;
}
#if DAYLIGHT_STAGE >= 4
void cat_arcade_reward(void)
{
    if (!cat.on || !cat.needs_on) return;
    given(NEED_PLAY);
    if (cat.wants == NEED_PLAY) cat.wants = -1;
}

void cat_care(cat_action_t action)
{
    static const act_t games[] = {A_BUTTERFLY, A_STAR, A_KNEAD, A_BOX, A_LEAF, A_YARN};
    if (!cat.on || !showing() || cat.world.alarm || (unsigned)action >= CAT_ACTIONS) return;
    if(visits_active()) {
        if(visits_away()) {
            toast_show(TOAST_NOTE,lang()==LANG_RUSSIAN?"Позвони, чтобы вернуть кота":"Ring the bell to call home");
            return;
        }
        visit_care_t before=visits_care_state();
        visits_care(action);
        if(!before.guest)visit_needs(1u<<action);
        rewarded=true;
        speak(action==CAT_FEED?CAT_SAYS_TRILL:action==CAT_PLAY?CAT_SAYS_MEOW:CAT_SAYS_PURR,true);
        lv_obj_invalidate(cat.stage);
        return;
    }
    // The dock can call the cat back from a hiding place or a climb.
    if (cat.hidden || cat.act == A_PEEK || cat.act == A_SKY || cat.y != FLOOR) {
        settle();
        cat.x = HOME_X;
    }
    switch (action) {
    case CAT_FEED:
        if (cat.act != A_EAT) start(A_EAT);
        speak(CAT_SAYS_TRILL, true);
        break;
    case CAT_PLAY:
        start(games[cat.next_game]);
        cat.next_game = (cat.next_game + 1) % (sizeof(games) / sizeof(*games));
        given(NEED_PLAY);
        speak(CAT_SAYS_MEOW, true);
        break;
    case CAT_PET:
        if (finish_activity()) settle();
        next_pet();
        show();
        return;
    case CAT_BRUSH:
        start(A_BRUSH);
        given(NEED_COMPANY);
        speak(CAT_SAYS_PURR, true);
        break;
    case CAT_NAP:
        start(cat.act == A_SLEEP ? A_WOKEN : A_SLEEP);
        if (cat.act == A_SLEEP) speak(CAT_SAYS_PURR, true);
        else speak(CAT_SAYS_TRILL, true);
        break;
    default: return;
    }
    // Draw the first frame on release, without waiting for the next 125 ms beat.
    tick();
    show();
}
#endif
void cat_rest(int level)
{
    load();
    if (level == cat.rest) return;
    bool was_lit = !cat.rest;
    cat.rest = level;
    if (!cat.on) return;
#if DAYLIGHT_STAGE >= 4
    if(level && was_lit && !cat.testing) {
        end_visit();
        ui_invite_dock(false);
    }
#endif
    if (level && was_lit) { /* the display dims: it lies down, and nothing more is drawn */
        settle();
        cat.x = HOME_X; /* in its place: a dimmed display is for reading the time */
        cat.dir = 1;
        cat.pose = CAT_SLEEP_A;
        cat.dozing = true;
        show();
        if (cat.timer) lv_timer_pause(cat.timer);
    } else if (!level) {
        if (cat.timer) lv_timer_resume(cat.timer);
        if (cat.dozing) start(A_STRETCH);
    }
}
void cat_world(const cat_world_t *world)
{
    load();
    uint32_t before = cat.world_known ? cat.world.uptime_s : world->uptime_s;
    bool minute = cat.world_known && world->minute != cat.world.minute;
    bool morning = cat.world_known && cat.world.clock_valid && world->clock_valid && cat.world.hour == NIGHT_TO - 1 && world->hour == NIGHT_TO;
    cat.world = *world;
    cat.world_known = true;
    if (!cat.on) return;
    uint32_t passed = world->uptime_s > before ? world->uptime_s - before : 0;
    if (passed > 3600) passed = 3600;
    if (cat.needs_on && passed) {
        for (int n = 0; n < NEEDS; ++n) {
            if (n == NEED_COMPANY && (night() || cat.asleep || cat.dozing)) continue; /* it does not miss you asleep */
            cat.need[n] = fmaxf(0, cat.need[n] - passed / need_lasts_s[n]);
        }
        keep();
    }
    if (minute) cat.minute_turned = true;
    /* The animation timer stops off Home, on dim and during a visit.
       Visits route the event to the host in visit_frame(). Otherwise let
       a game, climb or meal finish without losing the two-minute limit. */
    if (pile_due()
#if DAYLIGHT_STAGE >= 4
        && (cat.testing || !visits_active())
#endif
    ) {
        if (cat.pile >= 0) cat.owes_at_s = 0;
        else if (cat.rest || (!cat.testing && !showing()) || world->alarm ||
                 world->uptime_s - cat.owes_at_s >= PILE_GRACE_S) {
            if (cat.act == A_POOP) settle();
            cat.owes_at_s = 0;
            leave_pile();
        } else if (cat.act == A_IDLE || cat.act == A_SLEEP) start(A_POOP);
    }
    /* A pile left alone is gone by morning. */
    if (cat.guest_pile >= 0 && (morning || world->uptime_s - cat.guest_since_s > PILE_LASTS_S)) {
        thing_drop(&cat.guest_pile);
        keep();
        show();
    }
    if (cat.pile >= 0 && (morning || world->uptime_s - cat.pile_since_s > PILE_LASTS_S)) {
        thing_drop(&cat.pile);
        keep();
        show();
    }
}
void cat_set_voice(void (*play)(cat_says_t, cat_volume_t))
{
    cat.voice = play;
}

/* ---- Settings > Cat ---- */
bool cat_enabled(void)
{
    load();
    return cat.on;
}
void cat_set_enabled(bool on)
{
    load();
    if (on == cat.on) return;
    cat.on = on;
    settings_set_int("dl_cat", "on_v1", on);
    if (on) settle();
    else if (cat.stage) { /* off: nothing of it is left on the page, and nothing runs */
        lv_obj_t *stage = cat.stage;
        cat_attach(NULL);
        lv_obj_delete(stage);
    }
}
bool cat_needs_attention(void)
{
    load();
    return cat.needs_on;
}
void cat_set_needs_attention(bool on)
{
    load();
    cat.needs_on = on;
    settings_set_int("dl_cat", "needs_v1", on);
    if (!on && cat.act == A_ASK) settle();
}
cat_volume_t cat_volume(void)
{
    load();
    return (cat_volume_t)cat.sounds;
}
void cat_set_volume(cat_volume_t volume)
{
    load();
    cat.sounds = (uint8_t)(volume > CAT_NORMAL ? CAT_NORMAL : volume);
    settings_set_int("dl_cat", "sounds_v1", cat.sounds);
    /* What it sounds like now, whatever the hour. */
    if (cat.sounds && cat.voice && !cat.world.audio) cat.voice(CAT_SAYS_MEOW, (cat_volume_t)cat.sounds);
}
cat_coat_t cat_coat(void)
{
    load();
    return (cat_coat_t)cat.coat;
}
void cat_set_coat(cat_coat_t coat)
{
    load();
#if DAYLIGHT_STAGE >= 4
    cat_look_t look = cat.look;
    look.fur = (uint8_t)(coat % CAT_COATS);
    cat_look_commit(&look);
#else
    cat.coat = (uint8_t)(coat % CAT_COATS);
    settings_set_int("dl_cat", "coat_v1", cat.coat);
    show();
#endif
}
#if DAYLIGHT_STAGE >= 4
cat_look_t cat_look_current(void)
{
    load();
    return cat.look;
}

bool cat_look_commit(const cat_look_t *look)
{
    load();
    if (!cat_look_valid(look)) return false;
    if (!memcmp(&cat.look,look,sizeof(*look))) return true;
    if (!settings_write("dl_cat", "look_v1", look, sizeof(*look))) return false;
    cat.look = *look;
    cat.coat = cat.look.fur < CAT_COATS ? cat.look.fur : CAT_WHITE;
    if (cat.stage) lv_obj_invalidate(cat.stage);
    return true;
}
#endif
const char *cat_name(void)
{
    load();
    return cat.name;
}
void cat_set_name(const char *name)
{
    load();
    char clean[CAT_NAME_MOST + 1] = "";
    while (name && *name == ' ') ++name;
    if (name) {
        size_t length = strlen(name);
        /* Whole characters only: a name is cut at a character's first byte. */
        if (length > CAT_NAME_MOST)
            for (length = CAT_NAME_MOST; length && ((unsigned char)name[length] & 0xC0) == 0x80;) --length;
        while (length && name[length - 1] == ' ') --length;
        memcpy(clean, name, length);
    }
    memcpy(cat.name, clean, sizeof(cat.name));
    settings_write("dl_cat", "name_v1", cat.name, sizeof(cat.name));
}

/* ---- the console ---- */
bool cat_to_the_sky(void)
{
#if DAYLIGHT_STAGE >= 4
    if(visits_active())return false;
#endif
    load();
    if (!cat.on || !cat.stage || !cat.sky_r) return false;
    start(A_SKY); /* asleep or not */
    return true;
}
bool cat_do(const char *what)
{
    load();
    if (!cat.on || !what) return false;
    for (int n = 0; n < NEEDS; ++n)
        if (!strcmp(what, n == NEED_FOOD ? "hungry" : n == NEED_PLAY ? "bored" : "lonely")) {
            cat.need[n] = 0.1f;
            cat.asked_ever = false;
            if (cat.act == A_IDLE) cat.running = false;
            keep();
            return true;
        }
    for (int act = A_SWISH; act <= A_SKY; ++act)
        if (!strcmp(what, act_names[act])) {
            if (cat.dozing) return false;
            start((act_t)act);
            return true;
        }
    return false;
}
bool cat_say(const char *name)
{
    static const char *const names[CAT_SOUNDS] = {"meow", "trill", "purr", "sneeze", "crunch", "scratch"};
    load();
    for (int sound = 0; name && sound < CAT_SOUNDS; ++sound)
        if (!strcmp(name, names[sound])) {
            if (!cat.voice) return false;
            cat.voice((cat_says_t)sound, cat.sounds ? (cat_volume_t)cat.sounds : CAT_QUIET);
            return true;
        }
    return false;
}
void cat_report(char *out, size_t capacity)
{
    static const char *const volumes[] = {"off", "quiet", "normal"}, *const coats[] = {"white", "ginger", "blue"};
    load();
    const char *doing = cat.dozing ? "doze" : act_names[cat.act];
    const char *coat=coats[cat.coat];
#if DAYLIGHT_STAGE >= 4
    if (cat.act == A_PETTED) doing = pet_names[cat.pet];
    if (cat.look.fur>=CAT_COATS) coat="custom";
#endif
    snprintf(out, capacity, "on=%d shown=%d doing=%s x=%d y=%d food=%d play=%d company=%d asks=%s pile=%d needs=%d sounds=%s coat=%s rest=%d",
             cat.on, showing(), doing, (int)lroundf(cat.x), cat.y, (int)lroundf(cat.need[NEED_FOOD] * 100),
             (int)lroundf(cat.need[NEED_PLAY] * 100), (int)lroundf(cat.need[NEED_COMPANY] * 100), cat.wants >= 0 ? need_names[cat.wants] : "-",
             cat.pile >= 0, cat.needs_on, volumes[cat.sounds], coat, cat.rest);
#if DAYLIGHT_STAGE >= 4
    if (capacity) {
        size_t n=strlen(out);
        const cat_look_t *p=&cat.look;
        snprintf(out+n,capacity-n," look=%02x%02x%02x%02x%02x%02x%02x%02x steps=%u named=%d guest_pile=%d",
                 p->fur,p->pattern,p->ink,p->eyes,p->ears,p->bib,p->item,p->trim,(unsigned)paw_count,cat.name[0]!=0,cat.guest_pile>=0);
    }
#endif
}

/* ---- checks ---- */
static struct {
    char why[96];
    unsigned ticks;
} test;
static bool sound_state(void)
{
    return cat.pose < CAT_POSES && cat.x > -60 && cat.x < 380 && cat.y >= FLOOR && cat.y <= GROUND && !cat.overflow && cat.dy <= 2 &&
           (cat.dy >= -U(20) || cat.act == A_SKY);
}
/* Runs until the cat has finished what it is doing and whatever follows from it. */
static bool run_out(const char *what)
{
    for (unsigned n = 0; n < 4000; ++n) {
        tick();
        ++test.ticks;
        if (!sound_state()) {
            snprintf(test.why, sizeof(test.why), "%s left the cat in a bad state at tick %u", what, n);
            return false;
        }
        if (!cat.running) return true;
    }
    snprintf(test.why, sizeof(test.why), "%s did not end", what);
    return false;
}
static bool fail(const char *why)
{
    if (!test.why[0]) snprintf(test.why, sizeof(test.why), "%s", why);
    return false;
}
static void test_world(int hour, uint32_t uptime_s)
{
    cat_world_t world = cat.world;
    world.clock_valid = true;
    world.hour = hour;
    world.uptime_s = uptime_s;
    cat_world(&world);
}
static bool test_meals(void)
{
    at_home();
    cat.owes_at_s = 0;
    uint32_t now = cat.world.uptime_s;
    test_world(23, now);
    unsigned sounds = cat.said_count;
    start(A_EAT);
    tick(); /* Feed was served, then a different action interrupted the animation. */
    if (cat.owes_at_s != now + 90) return fail("No timer for a served meal");
    test_world(23, now + 30);
    given(NEED_FOOD);
    start(A_SLEEP);
    for (int i = 0; i < 30; ++i) tick();
    test_world(23, now + 89);
    if (!cat.asleep || cat.pile >= 0) return fail("Early pile");
    test_world(23, now + 90);
    unsigned before = test.ticks;
    if (cat.act != A_POOP || !run_out("night meal") || cat.pile < 0 || cat.owes_at_s ||
        (test.ticks - before) * TICK_MS > 30000 || cat.said_count != sounds) return fail("Night meal timing or sound");
    int pile = cat.pile;
    leave_pile();
    if (cat.pile != pile || !touched(PILE_X, FLOOR - 4) || cat.pile >= 0) return fail("Pile cleanup");

#if DAYLIGHT_STAGE >= 4
    visit_needs(1u << CAT_FEED);
#else
    given(NEED_FOOD);
#endif
    settle(); /* Back from a visit. The display dims before the timer expires. */
    cat_rest(1);
    test_world(23, now + 180);
    if (!cat.dozing || cat.pile < 0 || cat.owes_at_s || cat.said_count != sounds)
        return fail("Dimmed meal timer");
    cat_rest(0);
    if (!touched(PILE_X, FLOOR - 4) || !run_out("wake after meal")) return fail("Wake after meal");

    test_world(12, now + 200);
    given(NEED_FOOD);
    start(A_YARN);
    tick();
    test_world(12, now + 290);
    if (cat.act != A_YARN || cat.pile >= 0) return fail("Interrupted play");
    test_world(12, now + 319);
    if (cat.act != A_YARN || cat.pile < 0 || cat.owes_at_s) return fail("Meal exceeded two minutes");
    return true;
}
#if DAYLIGHT_STAGE >= 4
static bool test_playthings(void)
{
    for (unsigned i = 0; i < sizeof(toys)/sizeof(*toys); ++i)
        if (strlen(toys[i].rows) != (size_t)toys[i].w * toys[i].h) return fail("Invalid toy sprite");
    test_world(12, cat.world.uptime_s);
    unsigned sounds = cat.said_count;
    for (int act = A_BUTTERFLY; act <= A_BRUSH; ++act) {
        for (int pass = 0; pass < 2; ++pass) {
            at_home();
            cat.world.focus = pass == 0;
            cat.sounds = pass ? CAT_QUIET_OFF : CAT_QUIET;
            if (!cat_do(act_names[act]) || cat.act != (act_t)act) return fail("Unable to start toy activity");
            bool seen = false;
            for (int frame = 0; cat.running && frame < 80; ++frame) {
                tick();
                ++test.ticks;
                if (!sound_state() || cat.said_count != sounds) return fail("Toy activity state or sound");
                lv_area_t body = cat_box();
                if (body.x1 < LEFT || body.x2 >= RIGHT || body.y1 < 0 || body.y2 >= FLOOR)
                    return fail("Cat left its play area");
                if (cat.ball < 0) continue;
                const thing_t *t = &cat.things[cat.ball];
                if (t->kind != T_TOY || t->prop >= sizeof(toys)/sizeof(*toys)) return fail("Unexpected toy");
                lv_area_t box = thing_box(t);
                if (box.x1 < LEFT || box.x2 >= RIGHT || box.y1 < 0 || box.y2 >= FLOOR)
                    return fail("Toy left the play area");
                seen = true;
                if (pass && frame == 7) {
                    if (!touched((int)cat.x, cat.y + cat.dy - 12) || cat.act != A_PETTED ||
                        cat.ball >= 0 || t->kind == T_TOY) return fail("Tap did not put the toy away");
                }
            }
            if (cat.running || !seen || cat.ball >= 0 || cat.x != HOME_X || cat.y != FLOOR ||
                cat.dx || cat.dy || cat.hidden || cat.said_count != sounds) return fail("Toy activity did not settle");
        }
    }
    cat.sounds = CAT_QUIET;
    return true;
}
static bool test_replies(void)
{
    at_home();
    test_world(12, cat.world.uptime_s);
    cat.world.focus = true;
    cat.replied = false;
    unsigned before = cat.said_count;
    start(A_SNEEZE);
    tick();
    if (!touched(HOME_X, FLOOR - 12) || cat.act != A_SNEEZE || cat.said != CAT_SAYS_MEOW ||
        cat.said_count != before + 1) return fail("No immediate Focus reply during an activity");
    touched(HOME_X, FLOOR - 12);
    if (!run_out("a sneeze during Focus") || cat.said_count != before + 1) return fail("A second sound during Focus");
    start(A_IDLE);
    if (!touched(HOME_X, FLOOR - 12) || cat.act != A_PETTED || cat.said != CAT_SAYS_MEOW ||
        cat.said_count != before + 2) return fail("No reply to a new Focus tap");
    cat.world.focus = false;
    if (!run_out("petting at the end of Focus") || cat.said_count != before + 2) return fail("A delayed second reply");
    cat.world.focus = true;
    pet(PET_STROKE);
    if (cat.dy >= 0 || cat.said != CAT_SAYS_TRILL || !run_out("stroke")) return fail("A stroke did not bounce and trill");
    pet(PET_CHIN);
    if (cat.pose != CAT_RUB_A || cat.said != CAT_SAYS_PURR || !run_out("chin rub") || cat.said_count != before + 4)
        return fail("A chin rub did not lean in and purr");
    // Waking a sleeping cat is a deliberate reply. Once the tap throttle
    // expires, the rest of the night must still be quiet on its own.
    cat.world.focus = false;
    test_world(22, cat.world.uptime_s);
    start(A_SLEEP);
    for (int i = 0; i < 40 && !cat.asleep; ++i) tick();
    if (!cat.asleep || !touched(HOME_X, FLOOR - 12) || cat.act != A_WOKEN ||
        cat.said != CAT_SAYS_TRILL || cat.said_count != before + 5) return fail("No nighttime wake reply");
    if (!run_out("waking at night")) return false;
    say(CAT_SAYS_MEOW);
    test_world(6, cat.world.uptime_s);
    say(CAT_SAYS_CRUNCH);
    if (cat.said_count != before + 5) return fail("An automatic sound at night");
    cat.world.focus = true;
    pet(PET_CHIN);
    if (cat.said_count != before + 6 || cat.said != CAT_SAYS_PURR || !run_out("chin rub during nighttime Focus"))
        return fail("No chin rub reply during nighttime Focus");
    for (int quiet = 0; quiet < 4; ++quiet) {
        cat.sounds = quiet == 0 ? CAT_QUIET_OFF : CAT_QUIET;
        cat.world.audio = quiet == 1;
        cat.world.alarm = quiet == 2;
        cat.rest = quiet == 3;
        if (!touched(HOME_X, FLOOR - 12) || cat.said_count != before + 6) return fail("A muted tap made a sound");
    }
    return true;
}
#endif
static bool rules(void)
{
    /* Every activity runs to its end and leaves the cat on the card. */
    for (int act = A_SWISH; act <= A_SKY; ++act) {
        cat.queued = -1;
        start((act_t)act);
#if DAYLIGHT_STAGE >= 4
        if (act == A_EAT) {
            tick();
            pet(PET_STROKE);
            pet(PET_CHIN);
            if (cat.act != A_EAT) return fail("Petting interrupted the meal");
        }
#endif
        if (!run_out(act_names[act])) return false;
        if (cat.y != FLOOR || cat.bowl >= 0 || cat.ball >= 0 || cat.mark >= 0) return fail("An activity left something behind");
        if (act == A_EAT && (cat.need[NEED_FOOD] != 1 || !cat.owes_at_s)) return fail("Eating did not feed it");
        if (act == A_YARN && cat.need[NEED_PLAY] != 1) return fail("The yarn did not amuse it");
        if (act == A_POOP && cat.pile < 0) return fail("No pile");
    }
    /* It jumps at a sun, its claws mark it, and it comes down again. */
    settle();
    cat.x = HOME_X;
    cat_sky(150, 4, 18, NULL);
    start(A_SKY);
    bool jumped = false, marked = false;
    for (unsigned n = 0; n < 400 && cat.running; ++n) {
        tick();
        if (!sound_state()) return fail("The jump at the sun left the cat in a bad state");
        if (cat.dy < -U(8)) jumped = true;
        for (int t = 0; t < THINGS; ++t)
            if (cat.things[t].kind == T_SCRATCH && cat.things[t].prop && cat.things[t].until) marked = true;
    }
    cat_sky(0, 0, 0, NULL);
    if (cat.running || !jumped || !marked || cat.dy || cat.y != FLOOR) return fail("The jump at the sun");
    /* A tap on the pile cleans it up; a touch beside the cat is not the cat's. */
    if (!touched(PILE_X, FLOOR - 4) || cat.pile >= 0) return fail("The pile stayed");
    settle();
    cat.x = HOME_X;
    if (touched(60, 40) || touched(HOME_X + CAT_ART_W * CELL / 2 + 6, FLOOR - 10) || touched(HOME_X, FLOOR - CAT_ART_H * CELL - 6)) return fail("A touch beside the cat was taken");
    /* A tap pets it. A sleeping cat wakes up. */
    cat.need[NEED_COMPANY] = 0.5f;
#if DAYLIGHT_STAGE >= 4
    unsigned replies = cat.said_count;
#endif
    if (!touched(HOME_X, FLOOR - 12) || cat.act != A_PETTED || !run_out("petting") || cat.need[NEED_COMPANY] != 1) return fail("Petting");
#if DAYLIGHT_STAGE >= 4
    if (cat.said != CAT_SAYS_PURR || cat.said_count != replies + 1) return fail("Expected one purr");
    start(A_IDLE);
    for (int n = PET_POUNCE; n <= PET_STROKE; ++n) {
        int previous = cat.pose;
        if (!touched(HOME_X, FLOOR - 12) || cat.act != A_PETTED || (int)cat.pet != n % PET_STROKE || cat.pose == previous)
            return fail("Repeated tap reaction");
        tick();
    }
    if (cat.said_count != replies + 2 || !run_out("quick pets")) return fail("Quick taps repeated a sound");
#else
    settle();
    cat.tap_count = 0;
    for (int n = 0; n < 4; ++n) {
        tick();
        touched((int)cat.x, FLOOR - 12);
    }
    if (cat.act != A_ANNOYED || !run_out("annoyed")) return fail("Four quick taps");
#endif
    settle();
    cat.x = HOME_X;
    start(A_SLEEP);
    for (int n = 0; n < 40; ++n) tick();
#if DAYLIGHT_STAGE >= 4
    replies = cat.said_count;
#endif
    if (!cat.asleep || !touched(HOME_X, FLOOR - 8) || cat.act != A_WOKEN || !run_out("waking")) return fail("Waking");
#if DAYLIGHT_STAGE >= 4
    if (cat.said != CAT_SAYS_TRILL || cat.said_count != replies + 1) return fail("Expected one waking trill");
#endif
    /* Needs run down with the hours; a low one makes it ask, once, with a meow. */
    settle();
    cat.tap_count = 0;
    for (int n = 0; n < NEEDS; ++n) cat.need[n] = 1;
    cat.asked_ever = false;
    cat.owes_at_s = 0;
    test_world(12, cat.world.uptime_s);
    for (int hour = 0; hour < 5; ++hour) test_world(12, cat.world.uptime_s + 3600);
    if (cat.need[NEED_FOOD] > 0.2f || cat.need[NEED_FOOD] < 0.1f || cat.need[NEED_PLAY] != 0 || cat.need[NEED_COMPANY] != 0)
        return fail("Needs did not run down as they should");
    for (int n = 0; n < NEEDS; ++n) cat.need[n] = 1;
    cat.need[NEED_FOOD] = 0.2f;
    /* Not during Focus, an alarm, the night or a dimmed display. */
    for (int quiet = 0; quiet < 4; ++quiet) {
        cat.world.focus = quiet == 0;
        cat.world.alarm = quiet == 1;
        cat.world.hour = quiet == 2 ? 23 : 12;
        cat.rest = quiet == 3;
        choose();
        if (cat.act == A_ASK) return fail("It asked when it must not");
        settle();
    }
    cat.world.focus = cat.world.alarm = false;
    cat.rest = 0;
    cat.x = HOME_X;
    unsigned said = cat.said_count;
    choose();
    if (cat.act != A_ASK || cat.wants != NEED_FOOD) return fail("It did not ask for food");
    for (int n = 0; n < 12; ++n) tick();
    if (cat.mark < 0 || cat.said != CAT_SAYS_MEOW || cat.said_count != said + 1) return fail("Asking: the mark and one meow");
    /* A tap gives it what it wants. */
    if (!touched(HOME_X + U(12), FLOOR - U(40)) || cat.act != A_EAT || !run_out("the meal it asked for") || cat.need[NEED_FOOD] != 1)
        return fail("A tap did not feed it");
    /* Ignored, it asks again only after twenty minutes; after three asks the feeder fills the bowl. */
    cat.owes_at_s = 0;
    cat.need[NEED_FOOD] = 0.2f;
    for (int ask = 0; ask < 3; ++ask) {
        settle();
        choose();
        if (cat.act == A_ASK) return fail("It asked again too soon");
        test_world(12, cat.world.uptime_s + ASK_EVERY_S);
        cat.need[NEED_FOOD] = 0.2f;
        cat.need[NEED_PLAY] = cat.need[NEED_COMPANY] = 1;
        settle();
        cat.x = HOME_X;
        choose();
        if (cat.act != A_ASK) return fail("It did not ask again after twenty minutes");
        for (int n = 0; n < ASK_FOR_TICKS + 4 && cat.act == A_ASK; ++n) tick();
        if (ask < 2 && (cat.act == A_EAT || cat.need[NEED_FOOD] > 0.25f)) return fail("The feeder came too early");
    }
    if (cat.act != A_EAT || !run_out("the feeder's meal") || cat.need[NEED_FOOD] != 1) return fail("The feeder did not come");
    /* Automatic sounds are silent when sounds are off, during Focus and at night. */
    said = cat.said_count;
    cat.sounds = CAT_QUIET_OFF;
    say(CAT_SAYS_MEOW);
    cat.sounds = CAT_QUIET;
    cat.world.focus = true;
    say(CAT_SAYS_MEOW);
    cat.world.focus = false;
    cat.world.hour = 2;
    say(CAT_SAYS_MEOW);
    cat.world.hour = 12;
    cat.world.audio = true;
    say(CAT_SAYS_MEOW);
    cat.world.audio = false;
    if (cat.said_count != said) return fail("A sound when it must be silent");
    say(CAT_SAYS_MEOW);
    if (cat.said_count != said + 1) return fail("No sound when one is allowed");
    /* At night it sleeps until morning, and the pile is gone by then. */
    settle();
    cat.pile = thing_new(CAT_PILE, PILE_X, FLOOR);
    cat.pile_since_s = cat.world.uptime_s;
    test_world(23, cat.world.uptime_s + 60);
    choose();
    for (int n = 0; n < 600; ++n) tick();
    if (cat.act != A_SLEEP || !cat.asleep) return fail("It does not sleep at night");
    test_world(6, cat.world.uptime_s + 60);
    test_world(7, cat.world.uptime_s + 60);
    if (cat.pile >= 0) return fail("The pile was there in the morning");
    if (!run_out("the night's sleep") || cat.asleep) return fail("It did not wake in the morning");
    /* A dimmed display: it lies down and stays; the light returns and it stretches. */
    cat_rest(1);
    if (!cat.dozing || cat.pose != CAT_SLEEP_A) return fail("It did not lie down when the display dimmed");
    cat_rest(0);
    if (cat.act != A_STRETCH || !run_out("the stretch")) return fail("It did not get up when the light came back");
    /* Days of its own choosing, with touches now and then: it never gets stuck or lost. */
    for (unsigned n = 0, last_change = 0, last = cat.act; n < 60000; ++n) {
        tick();
        ++test.ticks;
        /* an hour of the clock every four minutes, so that a night and a morning pass */
        if (n % 8 == 0) test_world((int)(12 + n / 2000) % 24, cat.world.uptime_s + 10);
        if (rnd(700) == 0) touched((int)cat.x, cat.y - 10);
        if (rnd(900) == 0) touched(PILE_X, FLOOR - 4);
        if (!sound_state()) {
            snprintf(test.why, sizeof(test.why), "A bad state after %u ticks of %s", n, act_names[cat.act]);
            return false;
        }
        if (cat.act != last || cat.act == A_SLEEP) {
            last = cat.act;
            last_change = n;
        } else if (n - last_change > 3000) {
            snprintf(test.why, sizeof(test.why), "Stuck in %s", act_names[cat.act]);
            return false;
        }
    }
    return true;
}
static bool on_the_card_test(char *message, size_t capacity);
bool cat_selftest(char *message, size_t capacity)
{
    cat_place_t here = place; /* the rules are written for the clock card */
    place = on_the_clock_card;
    bool ok = on_the_card_test(message, capacity);
    place = here;
    return ok;
}
static bool on_the_card_test(char *message, size_t capacity)
{
    load();
    saved = cat;
    memset(&test, 0, sizeof(test));
    cat.stage = NULL; /* nothing is drawn, said aloud or written while the rules run */
    cat.timer = NULL;
    cat.testing = cat.on = cat.needs_on = true;
    cat.sounds = CAT_QUIET;
    cat.rest = 0;
    cat.seed = 20261207;
    cat.said_count = 0;
    cat.owes_at_s = 0;
#if DAYLIGHT_STAGE >= 4
    cat.replied = false;
#endif
    cat.overflow = false;
    memset(cat.ignored, 0, sizeof(cat.ignored));
    memset(&cat.world, 0, sizeof(cat.world));
    at_home();
    test_world(12, 1000);
    bool ok = rules();
    if (ok) ok = test_meals();
#if DAYLIGHT_STAGE >= 4
    if (ok) ok = test_playthings();
    if (ok) ok = test_replies();
    if (ok && !cat_look_selftest()) ok=fail("Cat studio artwork or preset invalid");
#endif
    cat = saved;
    if (ok) snprintf(message, capacity, "cat activities=%d ticks=%u", A_SKY - A_SWISH, test.ticks);
    else snprintf(message, capacity, "%s", test.why);
    return ok;
}
static lv_indev_t *installed_pointer(void)
{
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev))
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) return indev;
    return NULL;
}
bool cat_devicecheck(char *message, size_t capacity)
{
    load();
    if (!cat.on) {
        snprintf(message, capacity, "cat off: nothing to check on the screen");
        return true;
    }
    if (!cat.stage || !lv_obj_is_visible(cat.stage)) {
        snprintf(message, capacity, "The cat is not on the page: is the first Home page the clock?");
        return false;
    }
    saved = cat;
    lv_indev_t *pointer = installed_pointer();
    lv_area_t page;
    lv_obj_get_coords(cat.stage, &page);
    cat.testing = true; /* silent, and its needs are not written */
    cat.rest = 0;
    settle();
    cat.x = HOME_X;
    cat.tap_count = 0;
    memset(&cat.world, 0, sizeof(cat.world));
#if DAYLIGHT_STAGE >= 4
    cat.world.focus = true;
    cat.sounds = CAT_QUIET; /* Count the simulated reply even if the owner muted the cat. */
    cat.replied = false;
    cat.said_count = 0;
#endif
    show();
    lv_refr_now(NULL);
    /* The page gives a touch on the cat to the cat, and one beside it to the clock. */
    lv_point_t on = {page.x1 + HOME_X - 6, page.y1 + FLOOR - 14}, beside = {page.x1 + 80, page.y1 + 40};
    bool hit = lv_indev_search_obj(lv_screen_active(), &on) == cat.stage, miss = lv_indev_search_obj(lv_screen_active(), &beside) != cat.stage;
    bool petted = pointer && ui_check_pointer_idle(pointer) && ui_check_pointer_stroke(pointer, on, on) && cat.act == A_PETTED;
#if DAYLIGHT_STAGE >= 4
    petted = petted && cat.said_count == 1 && cat.said == CAT_SAYS_MEOW;
#endif
    /* The busiest activity, drawn frame by frame. */
    unsigned frames = 0, worst = 0;
    uint32_t began = lv_tick_get();
    settle();
    cat.x = HOME_X;
    start(A_YARN);
    while (cat.running && frames < 400) {
        uint32_t frame = lv_tick_get();
        tick();
        show();
        lv_refr_now(NULL);
        frame = lv_tick_elaps(frame);
        if (frame > worst) worst = frame;
        ++frames;
    }
    unsigned total = lv_tick_elaps(began);
    bool played = !cat.running && frames > 60 && sound_state();
    lv_obj_t *stage = cat.stage;
    lv_timer_t *timer = cat.timer;
    cat = saved;
    cat.stage = stage;
    cat.timer = timer;
    forget_drawn();
    lv_obj_invalidate(stage);
    snprintf(message, capacity, "cat shown=1 hit=%d beside=%d petted=%d yarn_frames=%u frame_ms=%u.%u worst_ms=%u", hit, miss, petted, frames,
             frames ? total / frames : 0, frames ? total * 10 / frames % 10 : 0, worst);
    return hit && miss && petted && played;
}
