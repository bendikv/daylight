#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "kit.h"
#include <stdint.h>

/* The dock uses Daylight's indexed icon palette, in LVGL's BGRA order.
   Double each cell in both directions at compile time. Each sprite is a
   single 32 x 28 image in flash, with two clear pixels above and below. */
#define CAT_DOCK_PALETTE \
    0x00,0x00,0x00,0x00, 0xff,0xff,0xfc,0xff, 0x52,0x29,0x17,0xff, 0xff,0xaa,0x87,0xff, \
    0x54,0xd9,0xff,0xff, 0x55,0x86,0xff,0xff, 0xca,0xe6,0x4d,0xff, 0x9c,0x79,0xff,0xff, \
    0xff,0x64,0x41,0xff, 0xff,0x98,0xb9,0xff, 0xff,0xd9,0x62,0xff, 0x79,0x4c,0x38,0xff, \
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0
#define CAT_DOCK_ROW(...) __VA_ARGS__, __VA_ARGS__
#define CAT_DOCK_IMAGE(index) { \
    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I4, .w = 32, .h = 28, .stride = 16}, \
    .data = pixels[index], .data_size = sizeof(pixels[index]) }

static lv_obj_t *cat_dock_icon(lv_obj_t *tile, unsigned slot, int width)
{
    /* Transparent, white, navy, blue, yellow, orange, mint, pink, royal, lilac, cyan. */
    enum { z = 0, w = 0x11, n = 0x22, b = 0x33, y = 0x44, o = 0x55,
           g = 0x66, p = 0x77, r = 0x88, l = 0x99, c = 0xaa };
    static const LV_ATTRIBUTE_MEM_ALIGN uint8_t pixels[][64 + 28 * 16] = {
        {CAT_DOCK_PALETTE, /* Feed */
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,y,y,y,y,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,y,y,y,y,y,y,y,o,z,z,y,y,z),
         CAT_DOCK_ROW(z,z,y,y,n,y,o,o,o,o,o,y,y,y,z,z),
         CAT_DOCK_ROW(z,z,y,y,y,y,y,o,o,o,o,o,o,y,z,z),
         CAT_DOCK_ROW(z,z,z,o,o,o,o,o,o,o,z,z,o,o,o,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,w,w,w,w,w,w,w,w,w,w,w,w,w,w,z),
         CAT_DOCK_ROW(z,c,c,c,c,c,c,c,c,c,c,c,c,c,c,z),
         CAT_DOCK_ROW(z,z,c,b,c,c,b,b,b,b,b,b,b,r,z,z),
         CAT_DOCK_ROW(z,z,b,b,b,b,b,b,b,b,b,b,b,r,z,z),
         CAT_DOCK_ROW(z,z,z,b,b,b,b,b,b,b,b,b,r,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,r,r,r,r,r,r,r,r,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
        },
        {CAT_DOCK_PALETTE, /* Play */
         CAT_DOCK_ROW(z,z,z,z,o,o,o,o,o,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,o,y,y,y,y,y,o,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,o,y,n,o,n,n,y,y,o,z,z,z,z,z),
         CAT_DOCK_ROW(z,o,y,y,y,n,n,o,y,n,y,o,z,z,z,z),
         CAT_DOCK_ROW(z,o,n,y,y,y,y,n,n,y,y,o,z,z,z,z),
         CAT_DOCK_ROW(z,o,y,n,n,y,y,y,y,n,n,o,z,z,z,z),
         CAT_DOCK_ROW(z,o,n,o,y,n,n,y,y,y,y,o,z,z,z,z),
         CAT_DOCK_ROW(z,o,y,n,o,y,n,n,y,y,y,o,z,z,z,z),
         CAT_DOCK_ROW(z,o,n,o,y,n,o,y,n,n,y,o,z,z,z,z),
         CAT_DOCK_ROW(z,z,o,y,n,o,y,n,o,y,o,z,z,z,y,z),
         CAT_DOCK_ROW(z,z,z,o,o,n,o,y,y,o,z,z,z,z,y,z),
         CAT_DOCK_ROW(z,z,z,z,o,o,o,o,o,z,z,z,z,y,y,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,y,y,y,y,y,y,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
        },
        {CAT_DOCK_PALETTE, /* Pet */
         CAT_DOCK_ROW(z,z,z,z,p,p,z,z,z,z,p,p,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,p,w,p,p,z,z,p,w,p,p,z,z,z),
         CAT_DOCK_ROW(z,z,z,p,p,p,p,z,z,p,p,p,p,z,z,z),
         CAT_DOCK_ROW(z,z,z,p,p,p,p,z,z,p,p,p,p,z,z,z),
         CAT_DOCK_ROW(z,p,z,z,l,l,z,z,z,z,l,l,z,z,p,z),
         CAT_DOCK_ROW(p,w,p,z,z,z,z,z,z,z,z,z,z,p,w,p),
         CAT_DOCK_ROW(p,p,p,z,z,z,p,p,p,p,z,z,z,p,p,p),
         CAT_DOCK_ROW(p,p,p,z,z,p,p,p,p,p,p,z,z,p,p,p),
         CAT_DOCK_ROW(z,l,z,z,p,w,p,p,p,p,p,p,z,z,l,z),
         CAT_DOCK_ROW(z,z,z,p,p,p,p,p,p,p,p,p,p,z,z,z),
         CAT_DOCK_ROW(z,z,p,p,p,p,p,p,p,p,p,p,p,p,z,z),
         CAT_DOCK_ROW(z,z,p,p,p,p,p,l,l,p,p,p,p,p,z,z),
         CAT_DOCK_ROW(z,z,z,l,l,l,z,z,z,z,l,l,l,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
        },
        {CAT_DOCK_PALETTE, /* Brush */
         CAT_DOCK_ROW(z,z,z,z,z,g,g,g,g,g,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,w,w,g,g,c,c,c,g,g,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,g,c,g,g,g,g,z,z,y,z,z),
         CAT_DOCK_ROW(z,z,w,w,g,g,c,g,g,g,g,z,y,w,y,z),
         CAT_DOCK_ROW(z,z,z,z,z,g,c,g,g,g,g,z,z,y,z,z),
         CAT_DOCK_ROW(z,z,w,w,g,g,c,g,g,g,g,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,g,c,g,g,g,g,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,w,w,g,g,g,g,g,g,g,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,g,g,g,g,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,c,z,z,z,z,o,o,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,c,w,c,z,z,o,y,y,o,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,c,z,z,z,o,y,w,o,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,o,y,y,o,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,o,o,z,z,z,z,z,z,z),
        },
        {CAT_DOCK_PALETTE, /* Nap */
         CAT_DOCK_ROW(z,z,z,z,z,y,y,y,z,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,y,y,y,y,z,z,z,z,c,z,z,z,z),
         CAT_DOCK_ROW(z,z,y,y,y,y,z,z,z,z,c,w,c,z,z,z),
         CAT_DOCK_ROW(z,y,y,y,y,z,z,z,z,z,z,c,z,z,z,z),
         CAT_DOCK_ROW(z,y,y,y,y,z,z,z,z,z,z,z,z,z,w,z),
         CAT_DOCK_ROW(z,o,y,y,y,y,z,z,w,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,o,y,y,y,y,z,z,z,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,o,y,n,y,y,n,z,z,z,z,z,z,y,y,z),
         CAT_DOCK_ROW(z,o,y,y,n,n,y,y,z,z,z,z,y,y,y,z),
         CAT_DOCK_ROW(z,z,o,y,y,y,y,y,y,y,y,y,y,y,z,z),
         CAT_DOCK_ROW(z,z,o,o,y,y,y,y,y,y,y,y,y,o,z,z),
         CAT_DOCK_ROW(z,z,z,o,o,y,y,y,y,y,y,y,o,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,o,o,o,o,o,o,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
        },
        {CAT_DOCK_PALETTE, /* Invite */
         CAT_DOCK_ROW(z,z,z,z,z,p,p,z,z,p,p,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,p,w,p,p,p,p,p,p,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,p,p,p,p,p,p,p,p,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,p,p,p,p,p,p,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,p,p,p,p,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,p,p,z,z,z,z,z,z,z),
         CAT_DOCK_ROW(z,w,w,w,w,w,w,w,w,w,w,w,w,w,w,z),
         CAT_DOCK_ROW(z,w,b,b,w,w,w,w,w,w,w,w,b,b,w,z),
         CAT_DOCK_ROW(z,w,w,c,b,b,w,w,w,w,b,b,c,w,w,z),
         CAT_DOCK_ROW(z,w,w,w,c,c,b,b,b,b,c,c,w,w,w,z),
         CAT_DOCK_ROW(z,w,w,b,b,w,w,c,c,w,w,b,b,w,w,z),
         CAT_DOCK_ROW(z,b,b,w,w,w,w,w,w,w,w,w,w,b,b,z),
         CAT_DOCK_ROW(z,c,c,c,c,c,c,c,c,c,c,c,c,c,c,z),
         CAT_DOCK_ROW(z,z,z,z,z,z,z,z,z,z,z,z,z,z,z,z),
        },
    };
    static const lv_image_dsc_t images[] = {
        CAT_DOCK_IMAGE(0), CAT_DOCK_IMAGE(1), CAT_DOCK_IMAGE(2), CAT_DOCK_IMAGE(3), CAT_DOCK_IMAGE(4), CAT_DOCK_IMAGE(5)
    };
    return kit_image(tile, (width-32)/2, 2, &images[slot]);
}

#undef CAT_DOCK_IMAGE
#undef CAT_DOCK_ROW
#undef CAT_DOCK_PALETTE
#endif
