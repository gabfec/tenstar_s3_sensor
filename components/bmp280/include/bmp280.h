/*
 * Minimal BMP280 driver (temperature + pressure) for the ESP-IDF i2c_master API.
 * Register addresses and formulas: Bosch BMP280 datasheet (BST-BMP280-DS001),
 * sections 3.11 (compensation), 4.2 (memory map), 5.2 (I2C address).
 */
#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BMP280_I2C_ADDR_LOW   0x76   /* SDO pin tied to GND */
#define BMP280_I2C_ADDR_HIGH  0x77   /* SDO pin tied to VDDIO */

typedef struct bmp280_t *bmp280_handle_t;

/** Attach a BMP280 at `addr` on an existing I2C bus, check its chip ID and start measuring. */
esp_err_t bmp280_create(i2c_master_bus_handle_t bus, uint16_t addr, bmp280_handle_t *out);

/** Read one temperature (°C) and pressure (hPa) sample. Either pointer may be NULL. */
esp_err_t bmp280_read(bmp280_handle_t dev, float *temperature_c, float *pressure_hpa);

/** Detach from the bus and free memory. */
esp_err_t bmp280_delete(bmp280_handle_t dev);

#ifdef __cplusplus
}
#endif
