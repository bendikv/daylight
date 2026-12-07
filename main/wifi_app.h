#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Opening the page and reading diagnostics leave the radio in its current state. */
void wifi_app_open(lv_obj_t *parent);
void wifi_app_close(void);
bool wifi_app_back(void);
void wifi_app_open_return(lv_obj_t *parent, void (*done)(void));
void wifi_app_status(char *out, size_t capacity);
bool wifi_app_selftest(void);
/* Explicit hardware check: passive scan from Off, then power the radio off. */
bool wifi_app_probe_start(void);
#ifdef __cplusplus
}
#endif
