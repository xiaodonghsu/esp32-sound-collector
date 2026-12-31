#pragma once
#include "esp_err.h"

esp_err_t diagnostics_init(void);
// Only pass fixed firmware strings, never user input or URLs.
void diagnostics_event(const char *name, int value);
