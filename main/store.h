#pragma once
#include "model.h"

void store_init(void);
void store_load(model_t *m, uint64_t now_ms, int64_t rtc);
bool store_save(const model_t *m, uint64_t now_ms, int64_t rtc);
