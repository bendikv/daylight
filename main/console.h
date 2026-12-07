#pragma once
#include <stdbool.h>
void console_start(void (*request)(int hour, int minute)); // hour == -1 requests status
