#pragma once
#include "arcade_game.h"

// Trace just the two narrow spans of each row. Filling and hollowing whole
// discs here would cost an extra full frame of writes for each layer.
static inline void fidget_rail(int radius, int edge, int stripe)
{
    for (int pass=0;pass<2;++pass) {
        int outer=radius+2-pass, inner=radius-2+pass;
        int a=outer, b=inner, color=pass ? stripe : edge;
        for (int y=0;y<=outer;++y) {
            while (a*a+y*y>outer*outer+outer) --a;
            while (b>0 && b*b+y*y>inner*inner+inner) --b;
            for (int sign=y ? -1 : 1;sign<=1;sign+=2) {
                int row=180+sign*y;
                if (y>inner) g_rect(180-a,row,2*a+1,1,color);
                else {
                    g_rect(180-a,row,a-b,1,color);
                    g_rect(181+b,row,a-b,1,color);
                }
            }
        }
    }
}

static inline void fidget_rim(void)
{
    fidget_rail(150,0x112941,0x679ac3);
}
