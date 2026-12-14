#pragma once
#include "arcade_game.h"

void fidget_motion_open(void);
// True only for a meaningful tilt change, so a stationary screen can still dim.
bool fidget_motion_sample(game_t *g);
void fidget_motion_close(void);
