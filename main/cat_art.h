/* Written by tools/cat_art.py from the drawings kept there. Do not edit. */
#pragma once
#include <stdint.h>

enum { CAT_ART_W = 20, CAT_ART_H = 16 };
/* A cell is four bits: 0 clear, 1 ink, 2 coat, 3 shade, 4 yellow, 5 sky, 6 deep, 7 nose, 8 tongue, 9 inner ear. */
typedef enum { CAT_SIT, CAT_SIT_A, CAT_SIT_B, CAT_SIT_C, CAT_SIT_D, CAT_SIT_BLINK, CAT_SIT_HAPPY, CAT_SIT_SHUT, CAT_SIT_WIDE, CAT_SIT_MEOW, CAT_STAND, CAT_WALK_A, CAT_WALK_B, CAT_RUB_A, CAT_RUB_B, CAT_EAT_A, CAT_EAT_B, CAT_SQUAT, CAT_SQUAT_B, CAT_CLAWS_A, CAT_CLAWS_B, CAT_TUMMY_A, CAT_TUMMY_B, CAT_WASH_A, CAT_WASH_B, CAT_WASH_C, CAT_SLEEP_A, CAT_SLEEP_B, CAT_BOW, CAT_BOW_B, CAT_LEAP, CAT_PAT_A, CAT_PAT_B, CAT_CAUGHT, CAT_SNEEZE_A, CAT_SNEEZE_B, CAT_FLAT, CAT_BACK_JUMP, CAT_BACK_HANG, CAT_BACK_HANG_A, CAT_BACK_HANG_B, CAT_BACK_SLIDE, CAT_POSES } cat_pose_t;
typedef enum { CAT_YARN_A, CAT_YARN_B, CAT_YARN_C, CAT_YARN_D, CAT_BOWL_FULL, CAT_BOWL_HALF, CAT_BOWL_EMPTY, CAT_PILE, CAT_HEART, CAT_ZED, CAT_BANG, CAT_BURST, CAT_PROPS } cat_prop_t;
typedef struct { uint8_t w, h; const uint8_t *cells; } cat_prop_art_t;
extern const uint8_t cat_poses[CAT_POSES][CAT_ART_W * CAT_ART_H / 2];
extern const cat_prop_art_t cat_props[CAT_PROPS];
extern const int cat_pile_ink[5];
