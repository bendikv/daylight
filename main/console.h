#pragma once
#include <stdbool.h>
void console_start(void (*request)(int hour, int minute)); // hour == -1 requests status
/* True while a command is being carried out: a check may hold the display for a minute. */
bool console_busy(void);
