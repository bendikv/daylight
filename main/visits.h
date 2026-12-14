#pragma once
#include "cat_look.h"
#include "visit_scene.h"
#ifdef __cplusplus
extern "C" {
#endif
// Only the foreground Home page services the radio, from the LVGL thread.
bool visits_linked(void);
bool visits_enabled(void);
bool visits_available(void);
void visits_resume(void);
void visits_enable(bool enabled);
void visits_forget(void);
void visits_start(bool invite);
bool visits_asking(void);
bool visits_waiting(void);
void visits_answer(bool allow);
uint32_t visits_prompt_ms(void);
void visits_stop(void);
void visits_tick(void);
bool visits_active(void);
bool visits_away(void);
bool visits_finding(void);
uint32_t visits_elapsed(void);
uint32_t visits_cheer_age(void);
const cat_look_t *visits_peer(void);
void visits_cheer(void);
void visits_select(bool guest);
void visits_care(cat_action_t action);
visit_care_t visits_care_state(void);
unsigned visits_received_care(void);
bool visits_leave_pile(void);
bool visits_take_pile(void);
void visits_recall(void);
void visits_report(char *out, size_t capacity);
#ifndef ESP_PLATFORM
void visits_simulate(bool on, bool away);
void visits_simulate_pile(void);
void visits_simulate_prompt(bool outgoing);
void visits_simulate_ready(void);
bool visits_schedule_check(void);
#endif
#ifdef __cplusplus
}
#endif
