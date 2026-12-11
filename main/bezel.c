#include "bezel.h"
#include "os_stage.h"

enum { WIDTH = 320, STRIP_TOP = 252, STRIP_BOTTOM = 280, SLOP = 18, HOLD_MS = 550, REPEAT_MS = 170, VOICE_HOLD_MS = 850 };

static bezel_action_t zone_at(int x, int y)
{
    // Leave a gap below the display so a gesture near its edge can't be a shortcut.
    if (x < 0 || x >= WIDTH || y < STRIP_TOP || y >= STRIP_BOTTOM) return BEZEL_NONE;
    return (bezel_action_t)(BEZEL_BACK + x * 3 / WIDTH);
}

bool bezel_begin(bezel_t *key, unsigned id, int x, int y, uint32_t now)
{
    bezel_action_t zone = zone_at(x, y);
    if (zone == BEZEL_NONE || id >= 15) return false;
    *key = (bezel_t){.last_repeat = now, .x = x, .y = y, .id = id, .zone = zone};
    return true;
}

bool bezel_matches(const bezel_t *key, unsigned id, int x, int y)
{
    if (!key->zone || key->id != id || key->zone != zone_at(x, y)) return false;
    int dx = x - key->x, dy = y - key->y;
    return dx * dx + dy * dy <= SLOP * SLOP;
}

bezel_action_t bezel_hold(bezel_t *key, uint32_t now)
{
#if DAYLIGHT_STAGE >= 4
    if (key->zone == BEZEL_HOME) {
        if (key->repeated || now - key->last_repeat < VOICE_HOLD_MS) return BEZEL_NONE;
        key->repeated = true;
        return BEZEL_VOICE;
    }
#endif
    if (key->zone != BEZEL_BACK && key->zone != BEZEL_SWITCH) return BEZEL_NONE;
    if (now - key->last_repeat < (key->repeated ? REPEAT_MS : HOLD_MS)) return BEZEL_NONE;
    key->last_repeat = now;
    key->repeated = true;
    return key->zone == BEZEL_BACK ? BEZEL_QUIETER : BEZEL_LOUDER;
}

bezel_action_t bezel_release(bezel_t *key)
{
    bezel_action_t action = key->zone;
    if (key->repeated)
        action = action == BEZEL_HOME ? BEZEL_VOICE_END : BEZEL_NONE;
    key->zone = BEZEL_NONE;
    return action;
}

bezel_action_t bezel_cancel(bezel_t *key)
{
    return bezel_release(key) == BEZEL_VOICE_END ? BEZEL_VOICE_CANCEL : BEZEL_NONE;
}
