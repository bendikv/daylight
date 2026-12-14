#pragma once
#include "cat_look.h"

#ifdef __cplusplus
extern "C" {
#endif

// Index 0 is the guest on the left, 1 the host on the right.
typedef struct {
    bool guest;       // selected cat
    bool pile[2];     // reserve each outside corner independently
    bool squat[2];
    int action[2];    // cat_action_t, or -1 while idle
    uint32_t age[2];  // milliseconds since each action started
} visit_care_t;

// Coordinates are local to the Home page. cheer_ms is the age of the
// latest cheer, or UINT32_MAX if nobody has petted the pair yet.
void visit_scene_draw(lv_layer_t *layer, const lv_area_t *page, int floor,
                      bool away, const cat_look_t *peer, uint32_t elapsed, uint32_t cheer_ms,
                      const visit_care_t *care);
void visit_portrait(lv_event_t *event);
bool visit_scene_bell(int x, int y, int floor);

#ifdef __cplusplus
}
#endif
