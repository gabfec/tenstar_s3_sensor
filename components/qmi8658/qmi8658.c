#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "qmi8658.h"

static const char *TAG = "qmi8658";

/* Registers (datasheet Table 22) */
#define REG_WHO_AM_I  0x00   /* reads 0x05 (Table 25) */
#define REG_CTRL1     0x02   /* serial interface */
#define REG_CTRL2     0x03   /* accelerometer range + ODR */
#define REG_CTRL3     0x04   /* gyroscope range + ODR */
#define REG_CTRL7     0x08   /* sensor enable */
#define REG_STATUS0   0x2E   /* data-ready bits */
#define REG_TEMP_L    0x33   /* TEMP_L, TEMP_H, AX_L ... GZ_H: 14 bytes */
#define REG_RESET     0x60   /* write 0xB0 to reset (Table 31) */

#define WHO_AM_I_VALUE 0x05

/* CTRL1 (Table 26): bit6 ADDR_AI = auto-increment, bit5 BE = big endian (default 1!).
 * We want auto-increment for burst reads and little endian so *_L comes first. */
#define CTRL1_ADDR_AI  (1 << 6)

/* ODR code 0110 = 117.5 Hz in 6DOF mode (Table 26, CTRL2/CTRL3) */
#define ODR_117HZ      0x6

/* CTRL7 (Table 26): bit0 aEN, bit1 gEN */
#define CTRL7_AEN      (1 << 0)
#define CTRL7_GEN      (1 << 1)

#define TIMEOUT_MS     100

struct qmi8658_t {
    i2c_master_dev_handle_t i2c;
    float acc_lsb_per_g;
    float gyr_lsb_per_dps;
};

static esp_err_t read_regs(qmi8658_handle_t d, uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(d->i2c, &reg, 1, buf, len, TIMEOUT_MS);
}

static esp_err_t write_reg(qmi8658_handle_t d, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(d->i2c, buf, sizeof(buf), TIMEOUT_MS);
}

esp_err_t qmi8658_create(i2c_master_bus_handle_t bus, uint16_t addr,
                         qmi8658_acc_range_t acc_range, qmi8658_gyr_range_t gyr_range,
                         qmi8658_handle_t *out)
{
    ESP_RETURN_ON_FALSE(bus && out, ESP_ERR_INVALID_ARG, TAG, "bad argument");
    ESP_RETURN_ON_FALSE(acc_range <= QMI8658_ACC_16G, ESP_ERR_INVALID_ARG, TAG, "bad accel range");
    ESP_RETURN_ON_FALSE(gyr_range <= QMI8658_GYR_2048DPS, ESP_ERR_INVALID_ARG, TAG, "bad gyro range");

    qmi8658_handle_t d = calloc(1, sizeof(*d));
    ESP_RETURN_ON_FALSE(d, ESP_ERR_NO_MEM, TAG, "no memory");

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &cfg, &d->i2c);
    if (ret != ESP_OK) { free(d); return ret; }

    uint8_t id = 0;
    ESP_GOTO_ON_ERROR(read_regs(d, REG_WHO_AM_I, &id, 1), fail, TAG, "no answer at 0x%02X", addr);
    ESP_GOTO_ON_FALSE(id == WHO_AM_I_VALUE, ESP_ERR_NOT_FOUND, fail, TAG,
                      "unexpected WHO_AM_I 0x%02X (expected 0x05)", id);

    /* Soft reset, then wait the "System Turn On Time" of 150 ms (Table 7).
     * The chip may not acknowledge the reset write itself, so its result is ignored. */
    write_reg(d, REG_RESET, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(150));
    ESP_GOTO_ON_ERROR(read_regs(d, REG_WHO_AM_I, &id, 1), fail, TAG, "no answer after reset");
    ESP_GOTO_ON_FALSE(id == WHO_AM_I_VALUE, ESP_ERR_INVALID_RESPONSE, fail, TAG, "bad ID after reset");

    ESP_GOTO_ON_ERROR(write_reg(d, REG_CTRL1, CTRL1_ADDR_AI), fail, TAG, "CTRL1 write failed");
    ESP_GOTO_ON_ERROR(write_reg(d, REG_CTRL2, (uint8_t)(acc_range << 4 | ODR_117HZ)), fail, TAG, "CTRL2 write failed");
    ESP_GOTO_ON_ERROR(write_reg(d, REG_CTRL3, (uint8_t)(gyr_range << 4 | ODR_117HZ)), fail, TAG, "CTRL3 write failed");
    ESP_GOTO_ON_ERROR(write_reg(d, REG_CTRL7, CTRL7_AEN | CTRL7_GEN), fail, TAG, "CTRL7 write failed");

    /* Sensitivity: ±2 g = 16384 LSB/g, halving per range step (Table 7);
     *              ±16 dps = 2048 LSB/dps, halving per range step (Table 8). */
    d->acc_lsb_per_g   = 16384.0f / (float)(1 << acc_range);
    d->gyr_lsb_per_dps = 2048.0f  / (float)(1 << gyr_range);

    /* Wait for the first sample: accel turn-on is 3 ms + 3/ODR (Table 7); gyro takes longer. */
    uint8_t status = 0;
    for (int i = 0; i < 50 && (status & 0x03) != 0x03; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_GOTO_ON_ERROR(read_regs(d, REG_STATUS0, &status, 1), fail, TAG, "STATUS0 read failed");
    }
    if ((status & 0x03) != 0x03) {
        ESP_LOGW(TAG, "data not ready yet (STATUS0=0x%02X), continuing anyway", status);
    }

    ESP_LOGI(TAG, "QMI8658C found at 0x%02X", addr);
    *out = d;
    return ESP_OK;

fail:
    i2c_master_bus_rm_device(d->i2c);
    free(d);
    return ret;
}

esp_err_t qmi8658_read(qmi8658_handle_t d, qmi8658_data_t *data)
{
    ESP_RETURN_ON_FALSE(d && data, ESP_ERR_INVALID_ARG, TAG, "bad argument");

    /* TEMP_L/H, AX_L/H, AY_L/H, AZ_L/H, GX_L/H, GY_L/H, GZ_L/H: 16-bit two's complement,
     * low byte first (Table 29, little endian set in CTRL1). */
    uint8_t r[14];
    ESP_RETURN_ON_ERROR(read_regs(d, REG_TEMP_L, r, sizeof(r)), TAG, "data read failed");

    int16_t raw[7];
    for (int i = 0; i < 7; i++) {
        raw[i] = (int16_t)(r[2 * i + 1] << 8 | r[2 * i]);
    }

    data->temperature = raw[0] / 256.0f;                 /* 256 LSB/°C (Table 21) */
    data->acc_x = raw[1] / d->acc_lsb_per_g;
    data->acc_y = raw[2] / d->acc_lsb_per_g;
    data->acc_z = raw[3] / d->acc_lsb_per_g;
    data->gyr_x = raw[4] / d->gyr_lsb_per_dps;
    data->gyr_y = raw[5] / d->gyr_lsb_per_dps;
    data->gyr_z = raw[6] / d->gyr_lsb_per_dps;
    return ESP_OK;
}

esp_err_t qmi8658_delete(qmi8658_handle_t d)
{
    ESP_RETURN_ON_FALSE(d, ESP_ERR_INVALID_ARG, TAG, "bad handle");
    esp_err_t err = i2c_master_bus_rm_device(d->i2c);
    free(d);
    return err;
}
