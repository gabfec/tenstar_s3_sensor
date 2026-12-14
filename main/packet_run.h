#pragma once

/**
 * Start the SCION Packet Run tilt game on the active LVGL screen.
 * Call once, after bsp_init() and bsp_display_start(), with the display locked.
 * The game then runs by itself from an LVGL timer.
 */
void packet_run_start(void);
