/*
 * Board support package for the TENSTAR TS-ESP32-S3 (1.14" TFT, BMP280, QMI8658C).
 *
 * The board is a copy of the Adafruit ESP32-S3 TFT Feather; its silkscreen matches the
 * Adafruit pin numbers (SDA/SCL = 42/41, A0..A5 = 18,17,16,15,14,8, SCK/MO/MI = 36/35/37).
 * Pins that are not broken out (display control, power switch) come from Adafruit's own
 * board definitions:
 *   https://learn.adafruit.com/adafruit-esp32-s3-tft-feather/pinouts
 *   https://github.com/espressif/arduino-esp32/blob/master/variants/adafruit_feather_esp32s3_tft/pins_arduino.h
 *   https://github.com/adafruit/circuitpython/blob/main/ports/espressif/boards/adafruit_feather_esp32s3_tft/board.c
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "driver/i2c_master.h"
#include "esp_lcd_types.h"
#include "lvgl.h"
#include "qmi8658.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Power switch: GPIO21 ("TFT_I2C_POWER") powers the display, the I2C sensors and STEMMA QT. */
#define BSP_POWER_EN       21

/* BOOT button (also selects download mode while RST is pressed); reads low when pressed */
#define BSP_BUTTON_BOOT    0

/* I2C (sensors) */
#define BSP_I2C_SDA        42
#define BSP_I2C_SCL        41
#define BSP_I2C_PORT       I2C_NUM_0

/* Display: 1.14" IPS TFT, ST7789 controller, 240 x 135, SPI */
#define BSP_LCD_SPI_HOST   SPI2_HOST
#define BSP_LCD_MOSI       35
#define BSP_LCD_SCLK       36
#define BSP_LCD_CS         7
#define BSP_LCD_DC         39
#define BSP_LCD_RST        40
#define BSP_LCD_BACKLIGHT  45
#define BSP_LCD_H_RES      240   /* landscape */
#define BSP_LCD_V_RES      135
#define BSP_LCD_PIXEL_CLK  (40 * 1000 * 1000)

/* ---------------------------------------------------------------- sensors */

/** Power the board, start the I2C bus and find the BMP280, QMI8658C and the chip's own sensor. Call once. */
esp_err_t bsp_init(void);

/** Air temperature from the on-board BMP280, in °C. */
esp_err_t bsp_get_air_temperature(float *celsius);

/** Air pressure from the on-board BMP280, in hPa. */
esp_err_t bsp_get_pressure(float *hpa);

/** Temperature of the ESP32-S3 die itself, in °C (reads higher than the air). */
esp_err_t bsp_get_chip_temperature(float *celsius);

/** Acceleration from the on-board QMI8658C, in g (±4 g range). At rest one axis reads about 1 g. */
esp_err_t bsp_get_acceleration(float *x_g, float *y_g, float *z_g);

/** Rotation rate from the on-board QMI8658C, in degrees per second (±512 dps range). */
esp_err_t bsp_get_rotation(float *x_dps, float *y_dps, float *z_dps);

/** Everything the QMI8658C measures (acceleration, rotation, its own temperature) in one read. */
esp_err_t bsp_get_imu(qmi8658_data_t *data);

/** The shared I2C bus, for adding other devices. Valid after bsp_init(). */
i2c_master_bus_handle_t bsp_i2c_get_bus(void);

/* ---------------------------------------------------------------- button */

/** true while the BOOT button is held down. */
bool bsp_button_pressed(void);

/* ---------------------------------------------------------------- display */

/**
 * Start the display with LVGL (graphics library: labels, buttons, charts...).
 * Returns the LVGL display, or NULL on error. Backlight is switched on.
 * LVGL runs in its own task: wrap every lv_... call in bsp_display_lock()/bsp_display_unlock().
 */
lv_display_t *bsp_display_start(void);

/** Take the LVGL lock before calling any lv_... function. timeout_ms = 0 waits forever. */
bool bsp_display_lock(uint32_t timeout_ms);

/** Release the LVGL lock. */
void bsp_display_unlock(void);

/** Switch the backlight on or off. */
esp_err_t bsp_display_backlight(bool on);

/**
 * Low-level alternative to bsp_display_start(), without LVGL: create the ST7789 panel and
 * draw pixels yourself with esp_lcd_panel_draw_bitmap() (RGB565, byte-swapped).
 * Do not use together with bsp_display_start().
 */
esp_err_t bsp_display_new(esp_lcd_panel_handle_t *panel, esp_lcd_panel_io_handle_t *io);

#ifdef __cplusplus
}
#endif
