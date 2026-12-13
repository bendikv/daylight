#pragma once
#include "cat.h"
#include "cat_art.h"

#ifdef CONFIG_DAYLIGHT_EMODOT
#ifdef __cplusplus
extern "C" {
#endif

/* This is also the complete peer payload. No name or other settings travel.
   ears stores the inner ear and nose tint in its low 3 bits and cheeks above. */
typedef struct { uint8_t fur, pattern, ink, eyes, ears, bib, item, trim; } cat_look_t;
typedef struct { uint8_t cells[CAT_ART_H][CAT_ART_W]; int palette[18]; } cat_sprite_t;

cat_look_t cat_look_current(void);
bool cat_look_valid(const cat_look_t *look);
bool cat_look_selftest(void);
bool cat_look_commit(const cat_look_t *look);
const char *cat_look_label(void);
void cat_look_editor(lv_obj_t *parent, void (*done)(void));
bool cat_look_back(void);
int cat_look_fur(const cat_look_t *look);
void cat_look_sprite(cat_sprite_t *sprite, cat_pose_t pose, const cat_look_t *look);
void g_cat_look(int cx, int cy, int scale, cat_pose_t pose, bool mirror, const cat_look_t *look);

#ifdef __cplusplus
}
#endif
#endif
