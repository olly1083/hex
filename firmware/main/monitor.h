#pragma once

#include <stdbool.h>

bool monitor_line(const char* line);  // the serial task: true if it was a "mon ..." line
bool monitor_values(int out[4]);      // latest CPU/RAM/DISK/GPU %, or false if none/stale
