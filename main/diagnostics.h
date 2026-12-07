#pragma once
#include <stdbool.h>

/* What the panel really shows, and how long drawing it takes, over USB.

   "screen" sends the pixels handed to the display driver, so a check can
   compare the device with the simulator. "perf" reports the frames drawn
   since the last report; "perf bench" redraws the whole screen eight times;
   "perf open N" times building and painting app N. */

/* Call once, holding the display lock, after the display exists. */
void diagnostics_init(void);
/* True when the line was one of the commands above. */
bool diagnostics_command(const char *line);
