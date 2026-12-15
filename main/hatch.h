#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
/* The clock model supplies local days since 1970, or -1 if unset. */
void hatch_set_day(int32_t local_day);
unsigned hatch_friends(void);
/* Volatile greeting for the next idle moment on Scenic Home. */
int hatch_take_new_friend(void);
typedef void (*hatch_paint_t)(void *context, int x, int y, int size, int rgb);
void hatch_portrait(int species, int scale, bool blink, bool locked, hatch_paint_t paint, void *context);

#ifdef __cplusplus
}
#endif
