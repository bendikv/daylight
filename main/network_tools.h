#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef CONFIG_DAYLIGHT_EMODOT
int network_saved_zone(void);
#endif
#include "lvgl.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
bool network_tools_available(unsigned id);
void network_tools_open(unsigned id, lv_obj_t *parent);
void network_tools_close(void);
bool network_tools_back(void);
bool network_tools_selftest(char *out, size_t capacity);
typedef enum { PHONE_IDLE, PHONE_STARTING, PHONE_DOWNLOAD, PHONE_UPLOAD, PHONE_CLEANUP, PHONE_PASSED, PHONE_FAILED } phone_phase_t;
typedef struct { phone_phase_t phase; unsigned serial; bool joined, page_opened; char detail[128]; } phone_view_t;
bool net_phone_begin(char *out,size_t cap);
void net_phone_status(char *out,size_t cap);
void net_phone_end(void);
void net_phone_read(phone_view_t *view);
/* Synchronous, local AP loopback check. Call from a worker, outside the LVGL lock. */
bool network_tools_devicecheck(char *out, size_t capacity);
#ifdef __cplusplus
}
#endif
