#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>

// One 60 ms footfall at 22.05 kHz. A soft pad followed by a much smaller
// toe tap. The two paws have different pitches and damping. No sample asset.
static size_t paw_block(int16_t *out,size_t capacity,bool first,int request)
{
    static unsigned pos;
    static float pitch,gain;
    static uint32_t grain;
    if(first) {
        pos=0;
        pitch=request&1?492.0f:413.0f;
        gain=(request&2?3500.0f:1050.0f)*(request&1?0.82f:1.0f);
        grain=17+(request&1);
    }
    size_t count=0;
    while(count<capacity && pos<1323) {
        float t=pos++/1323.0f;
        grain=grain*1664525u+1013904223u;
        float noise=(int)(grain>>16)/32768.0f-1;
        float pad=sinf(6.2831853f*0.06f*t*(pitch-155*t));
        float toe=t<0.29f?0.0f:sinf(6.2831853f*0.06f*(t-0.29f)*(pitch+550));
        float env=fminf(1,t*21)*(1-t)*(1-t);
        out[count++]=(int16_t)(gain*env*(pad*(1-t)+0.18f*toe+0.13f*noise));
    }
    return count;
}
