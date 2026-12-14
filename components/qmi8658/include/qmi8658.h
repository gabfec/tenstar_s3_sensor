/*
 * Minimal QMI8658C 6-axis IMU driver (accelerometer + gyroscope + temperature)
 * for the ESP-IDF i2c_master API.
 *
 * Reference: QST QMI8658C Datasheet, Rev 0.9, 10 January 2022
 * https://www.qstcorp.com/upload/pdf/202202/QMI8658C%20datasheet%20rev%200.9.pdf
 *   Table 7  - accelerometer sensitivity (LSB/g), turn-on time
 *   Table 8  - gyroscope sensitivity (LSB/dps)
 *   Table 21 - temperature sensor (256 LSB/°C)
 *   Table 22 - register map overview
 *   Table 26 - CTRL1..CTRL7 bit fields
 *   Table 31 - soft reset register
 *   Section 12.2 (I2C interface) - slave address 0x6A / 0x6B
 */
#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QMI8658_I2C_ADDR_SA0_HIGH 0x6A   /* SA0 high or floating (internal pull-up) */
#define QMI8658_I2C_ADDR_SA0_LOW  0x6B   /* SA0 pulled low */

/* Accelerometer full scale, CTRL2 aFS<2:0> (Table 26) */
typedef enum {
    QMI8658_ACC_2G  = 0,
    QMI8658_ACC_4G  = 1,
    QMI8658_ACC_8G  = 2,
    QMI8658_ACC_16G = 3,
} qmi8658_acc_range_t;

/* Gyroscope full scale, CTRL3 gFS<2:0> (Table 26) */
typedef enum {
    QMI8658_GYR_16DPS   = 0,
    QMI8658_GYR_32DPS   = 1,
    QMI8658_GYR_64DPS   = 2,
    QMI8658_GYR_128DPS  = 3,
    QMI8658_GYR_256DPS  = 4,
    QMI8658_GYR_512DPS  = 5,
    QMI8658_GYR_1024DPS = 6,
    QMI8658_GYR_2048DPS = 7,
} qmi8658_gyr_range_t;

typedef struct {
    float acc_x, acc_y, acc_z;   /* g */
    float gyr_x, gyr_y, gyr_z;   /* degrees per second */
    float temperature;           /* °C, die temperature of the IMU */
} qmi8658_data_t;

typedef struct qmi8658_t *qmi8658_handle_t;

/**
 * Attach a QMI8658C at `addr`, reset it, check WHO_AM_I and start the accelerometer
 * and gyroscope at ~117 Hz with the given ranges.
 */
esp_err_t qmi8658_create(i2c_master_bus_handle_t bus, uint16_t addr,
                         qmi8658_acc_range_t acc_range, qmi8658_gyr_range_t gyr_range,
                         qmi8658_handle_t *out);

/** Read temperature, acceleration and angular rate in one I2C transfer. */
esp_err_t qmi8658_read(qmi8658_handle_t dev, qmi8658_data_t *data);

/** Detach from the bus and free memory. */
esp_err_t qmi8658_delete(qmi8658_handle_t dev);

#ifdef __cplusplus
}
#endif
