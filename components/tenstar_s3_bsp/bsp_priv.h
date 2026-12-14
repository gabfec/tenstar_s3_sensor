/* Internal helpers shared by the BSP source files. Not part of the public API. */
#pragma once
#include "esp_err.h"

/** Switch on GPIO21 (display + sensor power). Safe to call more than once. */
esp_err_t bsp_power_on(void);
