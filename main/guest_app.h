#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
void guest_service_init(void);
void guest_app_open(lv_obj_t *parent);
bool guest_app_back(void);
void guest_app_close(void);
bool guest_app_selftest(char *message, size_t cap);
bool guest_install_example(char *message, size_t cap);
// Background search returns up to five validated manifest titles and package IDs.
size_t guest_search(const char *query, char titles[][49], char ids[][64], size_t limit);
void guest_select_on_open(const char *id);
void guest_select_pinned(const char *id,const char *hash);
/* Read-only qualification against a named package on the mounted card. */
bool guest_check_pinned(const char *id,char *message,size_t capacity);
