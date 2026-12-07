#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    int32_t number, action;
    char button[49], error[96];
} guest_view_t;
/* The caller serializes all VM operations and owns bytes until guest_vm_close. */
bool guest_vm_open(uint8_t *bytes, size_t len, unsigned max_pages, guest_view_t *out);
bool guest_vm_press(guest_view_t *out);
void guest_vm_close(void);
bool guest_vm_budget_check(unsigned *elapsed_ms);
