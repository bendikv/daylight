#pragma once
#include "arcade_game.h"
// Move the drawing origin between the full menu and the clipped game area.
void arcade_target(uint16_t *pixels, int width, int height);
int arcade_width(const char *text);
void arcade_fit(int cx, int y, int width, int scale, int color, const char *text);
