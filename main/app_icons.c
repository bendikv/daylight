#include "app_icons.h"
#include "kit.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

typedef struct {
    uint8_t id;
    LV_ATTRIBUTE_MEM_ALIGN uint8_t pixels[64 + 16 * 8];
} icon_asset_t;
#include "app_icons_data.inc"

enum { COUNT = sizeof(icons) / sizeof(icons[0]), PALETTE = 64, LARGEST = 4 };

static const lv_image_dsc_t *native(unsigned index)
{
    static lv_image_dsc_t images[COUNT];
    if (!images[index].data) {
        images[index] = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I4,
                       .w = 16, .h = 16, .stride = 8},
            .data = icons[index].pixels, .data_size = sizeof(icons[index].pixels)
        };
    }
    return &images[index];
}
/* LVGL decodes these indexed sprites a line at a time and cannot scale them
   that way: a zoomed icon comes out half height above stray sprite data. A
   larger icon is therefore its own sprite, enlarged pixel for pixel the first
   time it is wanted and kept in PSRAM, about 0.6 KB at twice the size. */
static const lv_image_dsc_t *enlarged(unsigned index, int scale)
{
    static lv_image_dsc_t *made[COUNT][LARGEST - 1];
    lv_image_dsc_t **slot = &made[index][scale - 2];
    if (*slot) return *slot;
    int side = 16 * scale, stride = side / 2;
    size_t bytes = PALETTE + (size_t)stride * (size_t)side;
    lv_image_dsc_t *image = NULL;
#ifdef ESP_PLATFORM
    image = heap_caps_malloc(sizeof(*image) + bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (!image) image = malloc(sizeof(*image) + bytes);
    if (!image) return NULL;
    uint8_t *data = (uint8_t *)(image + 1);
    const uint8_t *from = icons[index].pixels;
    memcpy(data, from, PALETTE);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            int sx = x / scale;
            uint8_t pair = from[PALETTE + y / scale * 8 + sx / 2];
            uint8_t color = sx & 1 ? pair & 15 : pair >> 4;
            uint8_t *to = &data[PALETTE + y * stride + x / 2];
            *to = x & 1 ? (uint8_t)((*to & 0xF0) | color) : (uint8_t)(color << 4);
        }
    }
    *image = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I4,
                   .w = (uint32_t)side, .h = (uint32_t)side, .stride = (uint32_t)stride},
        .data = data, .data_size = (uint32_t)bytes
    };
    *slot = image;
    return image;
}
const lv_image_dsc_t *app_icon_sprite(unsigned id, int scale)
{
    if (scale > LARGEST) scale = LARGEST;
    for (unsigned i = 0; i < COUNT; ++i) {
        if (icons[i].id != id) continue;
        const lv_image_dsc_t *large = scale > 1 ? enlarged(i, scale) : NULL;
        // Without memory for the larger sprite the small one still names the app.
        return large ? large : native(i);
    }
    return NULL;
}
const lv_image_dsc_t *app_icon_source(unsigned id) { return app_icon_sprite(id, 1); }

bool app_icon_doubles(unsigned id)
{
    const lv_image_dsc_t *small = app_icon_sprite(id, 1), *large = app_icon_sprite(id, 2);
    if (!small || !large || large->header.w != 32 || large->header.h != 32 || large->header.stride != 16) return false;
    if (memcmp(small->data, large->data, PALETTE)) return false;
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            uint8_t from = small->data[PALETTE + y / 2 * 8 + x / 4], to = large->data[PALETTE + y * 16 + x / 2];
            if ((x / 2 & 1 ? from & 15 : from >> 4) != (x & 1 ? to & 15 : to >> 4)) return false;
        }
    }
    return true;
}

lv_obj_t *app_icon_create(lv_obj_t *parent, unsigned id, int x, int y, int scale)
{
    const lv_image_dsc_t *source = app_icon_sprite(id, scale);
    if (!source) return NULL;
    return kit_image(parent, x, y, source);
}

/* A cartridge silhouette distinguishes a card app, even at 1x. The label
   pattern and paper color depend only on the installed package identifier. */
static void cartridge_pixel(lv_layer_t *layer, const lv_area_t *a, int scale,
                            int x, int y, int w, int h, uint32_t rgb)
{
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color=lv_color_hex(rgb);
    lv_area_t area={a->x1+x*scale,a->y1+y*scale,
                    a->x1+(x+w)*scale-1,a->y1+(y+h)*scale-1};
    lv_draw_rect(layer,&rect,&area);
}
static void draw_guest_icon(lv_event_t *event)
{
    lv_obj_t *icon=lv_event_get_target(event);
    int scale=lv_obj_get_width(icon)/16;
    uint32_t id=(uint32_t)(uintptr_t)lv_event_get_user_data(event);
    lv_layer_t *layer=lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(icon,&area);
    static const uint32_t papers[]={0x62D9FF,0xFFD954,0xFF799C,0x4DE6CA,0xB998FF,0xFF8655};
    uint32_t paper=papers[id%6];
    cartridge_pixel(layer,&area,scale,2,1,11,13,0xFCFFFF);
    cartridge_pixel(layer,&area,scale,3,2,9,11,0x172952);
    cartridge_pixel(layer,&area,scale,5,2,5,3,paper);
    cartridge_pixel(layer,&area,scale,4,6,7,6,paper);
    for (int y=0;y<4;y++) {
        for (int x=0;x<3;x++) {
            if (id & (1u<<(y*3+x+8))) {
                cartridge_pixel(layer,&area,scale,5+x,7+y,1,1,0x172952);
                if (x<2) cartridge_pixel(layer,&area,scale,9-x,7+y,1,1,0x172952);
            }
        }
    }
}

lv_obj_t *app_icon_guest(lv_obj_t *parent, const char *package_id, int x, int y, int scale)
{
    if(!package_id || scale<1)return NULL;
    uint32_t id=2166136261u;
    for(const unsigned char *s=(const unsigned char *)package_id; *s; ++s)
        id=(id^*s)*16777619u;
    lv_obj_t *icon=lv_obj_create(parent);
    lv_obj_remove_style_all(icon);
    lv_obj_set_pos(icon,x,y);
    lv_obj_set_size(icon,16*scale,16*scale);
    lv_obj_remove_flag(icon,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(icon,draw_guest_icon,LV_EVENT_DRAW_MAIN,(void *)(uintptr_t)id);
    return icon;
}

/* The physical qualification checks the rectangles LVGL actually laid out,
   including image zoom. A tile must retain at least two native pixels between
   its title, illustration and readings, including at the panel edges. */
bool app_tile_spaced(lv_obj_t *tile)
{
    lv_area_t frame, pieces[8];
    unsigned count=0;
    lv_obj_get_coords(tile,&frame);
    for(uint32_t i=0;i<lv_obj_get_child_count(tile);i++) {
        lv_obj_t *child=lv_obj_get_child(tile,(int32_t)i);
        if(lv_obj_has_flag(child,LV_OBJ_FLAG_HIDDEN))continue;
        if(lv_obj_check_type(child,&lv_label_class) && !lv_label_get_text(child)[0])continue;
        if(count==sizeof(pieces)/sizeof(*pieces))return false;
        lv_area_t a;
        lv_obj_get_coords(child,&a);
        if(lv_obj_check_type(child,&lv_image_class)) {
            a.x2=a.x1+(lv_area_get_width(&a)*lv_image_get_scale_x(child)+255)/256-1;
            a.y2=a.y1+(lv_area_get_height(&a)*lv_image_get_scale_y(child)+255)/256-1;
        }
        if(a.x1<frame.x1+2 || a.x2>frame.x2-2 || a.y1<frame.y1+2 || a.y2>frame.y2-2)return false;
        for(unsigned j=0;j<count;j++) {
            const lv_area_t *b=&pieces[j];
            if(a.x2+2>=b->x1 && b->x2+2>=a.x1 && a.y2+2>=b->y1 && b->y2+2>=a.y1)return false;
        }
        pieces[count++]=a;
    }
    return count>=2;
}
