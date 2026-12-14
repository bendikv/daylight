#pragma once
#include "arcade_game.h"
// Logical arena coordinates are shared by both boards, including Versus.
// The CoreS3 renders them into the middle of the 320x240 framebuffer.
enum { ARC_ARENA = 360, ARC_FIELD = 240, ARC_RAIL = (320-ARC_FIELD)/2 };
// Move the drawing origin between the full menu and the clipped game area.
void arcade_target(uint16_t *pixels, int width, int height);
int arcade_width(const char *text);
void arcade_fit(int cx, int y, int width, int scale, int color, const char *text);
