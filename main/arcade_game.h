#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stdint.h>
#include <stdbool.h>
#include "cat_art.h"

// Four arena games and the circular toys use 360x360 world coordinates.
// CoreS3 uses native 320x240 for the other toys. Six games use 320x204.
// The shell handles clock, HUD (score, stage, lives), pause, end screens,
// replay and record persistence. All input, animation and drawing are local.
typedef enum { G_DOWN, G_MOVE, G_UP, G_CANCEL, G_TICK } g_event_t;
typedef struct {
    unsigned score;      // higher is better
    int level;           // one-based stage or wave
    int lives;           // 0 to hide, 1..5 for hearts
    int finish;          // 0 playing, 1 lost, 2 cleared
    unsigned ms;         // active time, advances only while playing
    uint32_t rng;        // nonzero, via g_rand
    bool freeplay;       // full round games also support an endless sandbox
    bool dirty;          // set on visible state changes during G_TICK
    bool tilt; // Live EMO-Dot gravity projected onto the glass, in milli-g.
    int16_t tilt_x, tilt_y; // positive right and down
    bool versus, left;
    uint32_t out[8], peer[8]; // latest local and remote game snapshots
    unsigned peer_score, peer_ms;
    int peer_finish;
    union { uint64_t align; unsigned char data[4096]; } state; // zero at start
} game_t;

typedef struct {
    const char *title, *ru_title;  // short name <= 14 letters
    const char *help, *ru_help;    // two or three lines (\n), <= 32 characters each
    int accent;  // 0xRRGGBB
    void (*icon)(int cx,int cy); // centered in 48x42, no text
    void (*start)(game_t *g);
    void (*event)(game_t *g,g_event_t e,int x,int y,int dt); // dt in ms on tick only, <=50
    void (*draw)(const game_t *g);
} game_def_t;

enum { G_INK=0x060810, G_NAVY=0x101933, G_TILE=0x22335c, G_BLUE=0x2848f5, G_SKY=0x94b0ff,
       G_MINT=0x46fbc4, G_GOLD=0xffeb58, G_PINK=0xff659c, G_WHITE=0xfcffff, G_AQUA=0x56eaff };
void g_chime(int tone);
void g_rect(int x,int y,int w,int h,int color);
void g_box(int x,int y,int w,int h,int color); // filled, clipped pixel corners
void g_line(int x,int y,int x2,int y2,int thickness,int color);
void g_disc(int x,int y,int radius,int color); // filled
void g_text(int cx,int y,int scale,int color,const char *text); // centered 6x8 font, y top
void g_num(int cx,int y,int scale,int color,int number);
void g_cat(int cx,int cy,int scale,cat_pose_t pose,bool mirror);
void g_opponent_cat(int cx,int cy,int scale,cat_pose_t pose,bool mirror);
void g_prop(int cx,int cy,int scale,cat_prop_t prop);
bool g_ru(void);
static inline int g_rand(game_t *g,int n) {
    uint32_t x=g->rng; x^=x<<13; x^=x>>17; x^=x<<5; g->rng=x;
    return (int)(((uint64_t)x*(unsigned)n)>>32);
}
extern const game_def_t fidget_strings, fidget_planet, fidget_zip,
                        fidget_ball, fidget_wrap, fidget_maze,
                        fidget_spin, fidget_cradle, fidget_pool,
                        fidget_glass, fidget_spark, fidget_flip, fidget_hatch, fidget_wink;
bool fidget_flip_running(const game_t *g);
void fidget_glass_close(game_t *g);
extern const game_def_t game_circuit, game_parcel, game_glide, game_paws,
                        game_echo, game_fold, game_bubbles, game_face, game_bounce, game_magnet;
