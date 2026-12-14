#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "bmp280.h"

static const char *TAG = "bmp280";

/* Registers (datasheet section 4.2) */
#define REG_CALIB     0x88   /* 24 bytes: dig_T1..dig_P9 */
#define REG_ID        0xD0   /* reads 0x58 on a BMP280 */
#define REG_RESET     0xE0   /* write 0xB6 to reset */
#define REG_STATUS    0xF3
#define REG_CTRL_MEAS 0xF4
#define REG_CONFIG    0xF5
#define REG_DATA      0xF7   /* 6 bytes: press[3], temp[3] */

#define CHIP_ID_BMP280 0x58
#define CHIP_ID_BME280 0x60  /* same registers for temp/pressure */
#define TIMEOUT_MS     100

struct bmp280_t {
    i2c_master_dev_handle_t i2c;
    uint16_t T1; int16_t T2, T3;
    uint16_t P1; int16_t P2, P3, P4, P5, P6, P7, P8, P9;
};

static esp_err_t read_regs(bmp280_handle_t d, uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(d->i2c, &reg, 1, buf, len, TIMEOUT_MS);
}

static esp_err_t write_reg(bmp280_handle_t d, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(d->i2c, buf, sizeof(buf), TIMEOUT_MS);
}

esp_err_t bmp280_create(i2c_master_bus_handle_t bus, uint16_t addr, bmp280_handle_t *out)
{
    ESP_RETURN_ON_FALSE(bus && out, ESP_ERR_INVALID_ARG, TAG, "bad argument");

    bmp280_handle_t d = calloc(1, sizeof(*d));
    ESP_RETURN_ON_FALSE(d, ESP_ERR_NO_MEM, TAG, "no memory");

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &cfg, &d->i2c);
    if (ret != ESP_OK) { free(d); return ret; }

    uint8_t id = 0;
    ESP_GOTO_ON_ERROR(read_regs(d, REG_ID, &id, 1), fail, TAG, "no answer at 0x%02X", addr);
    ESP_GOTO_ON_FALSE(id == CHIP_ID_BMP280 || id == CHIP_ID_BME280, ESP_ERR_NOT_FOUND, fail,
                      TAG, "unexpected chip ID 0x%02X", id);

    /* Soft reset, then wait until the chip has copied its calibration from NVM. */
    ESP_GOTO_ON_ERROR(write_reg(d, REG_RESET, 0xB6), fail, TAG, "reset failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t status = 0x01;
    for (int i = 0; i < 10 && (status & 0x01); i++) {
        ESP_GOTO_ON_ERROR(read_regs(d, REG_STATUS, &status, 1), fail, TAG, "status read failed");
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    ESP_GOTO_ON_FALSE(!(status & 0x01), ESP_ERR_TIMEOUT, fail, TAG, "NVM copy did not finish");

    /* Calibration constants, little-endian (datasheet table 17). */
    uint8_t c[24];
    ESP_GOTO_ON_ERROR(read_regs(d, REG_CALIB, c, sizeof(c)), fail, TAG, "calibration read failed");
    d->T1 = (uint16_t)(c[1] << 8 | c[0]);
    d->T2 = (int16_t)(c[3] << 8 | c[2]);
    d->T3 = (int16_t)(c[5] << 8 | c[4]);
    d->P1 = (uint16_t)(c[7] << 8 | c[6]);
    d->P2 = (int16_t)(c[9] << 8 | c[8]);
    d->P3 = (int16_t)(c[11] << 8 | c[10]);
    d->P4 = (int16_t)(c[13] << 8 | c[12]);
    d->P5 = (int16_t)(c[15] << 8 | c[14]);
    d->P6 = (int16_t)(c[17] << 8 | c[16]);
    d->P7 = (int16_t)(c[19] << 8 | c[18]);
    d->P8 = (int16_t)(c[21] << 8 | c[20]);
    d->P9 = (int16_t)(c[23] << 8 | c[22]);

    /* config: standby 0.5 ms, IIR filter x16.  ctrl_meas: temp x2, pressure x16, normal mode.
     * ("Indoor navigation" preset, datasheet table 7.) */
    ESP_GOTO_ON_ERROR(write_reg(d, REG_CONFIG, 0x10), fail, TAG, "config write failed");
    ESP_GOTO_ON_ERROR(write_reg(d, REG_CTRL_MEAS, 0x57), fail, TAG, "ctrl_meas write failed");
    vTaskDelay(pdMS_TO_TICKS(50));   /* let the first conversion finish */

    ESP_LOGI(TAG, "%s found at 0x%02X", id == CHIP_ID_BMP280 ? "BMP280" : "BME280", addr);
    *out = d;
    return ESP_OK;

fail:
    i2c_master_bus_rm_device(d->i2c);
    free(d);
    return ret;
}

esp_err_t bmp280_read(bmp280_handle_t d, float *temperature_c, float *pressure_hpa)
{
    ESP_RETURN_ON_FALSE(d, ESP_ERR_INVALID_ARG, TAG, "bad handle");

    uint8_t r[6];
    ESP_RETURN_ON_ERROR(read_regs(d, REG_DATA, r, sizeof(r)), TAG, "data read failed");
    int32_t adc_P = (int32_t)r[0] << 12 | r[1] << 4 | r[2] >> 4;
    int32_t adc_T = (int32_t)r[3] << 12 | r[4] << 4 | r[5] >> 4;

    /* Temperature compensation (datasheet section 3.11.3). */
    int32_t v1 = ((((adc_T >> 3) - ((int32_t)d->T1 << 1))) * d->T2) >> 11;
    int32_t dt = (adc_T >> 4) - (int32_t)d->T1;
    int32_t v2 = (((dt * dt) >> 12) * d->T3) >> 14;
    int32_t t_fine = v1 + v2;

    if (temperature_c) {
        *temperature_c = ((t_fine * 5 + 128) >> 8) / 100.0f;
    }

    /* Pressure compensation, 64-bit version (datasheet section 3.11.3). */
    if (pressure_hpa) {
        int64_t p1 = (int64_t)t_fine - 128000;
        int64_t p2 = p1 * p1 * d->P6;
        p2 += (p1 * d->P5) << 17;
        p2 += (int64_t)d->P4 << 35;
        p1 = ((p1 * p1 * d->P3) >> 8) + ((p1 * d->P2) << 12);
        p1 = ((((int64_t)1) << 47) + p1) * d->P1 >> 33;
        if (p1 == 0) {
            return ESP_ERR_INVALID_STATE;   /* avoid division by zero */
        }
        int64_t p = 1048576 - adc_P;
        p = (((p << 31) - p2) * 3125) / p1;
        p1 = ((int64_t)d->P9 * (p >> 13) * (p >> 13)) >> 25;
        p2 = ((int64_t)d->P8 * p) >> 19;
        p = ((p + p1 + p2) >> 8) + ((int64_t)d->P7 << 4);   /* Pa in Q24.8 */
        *pressure_hpa = (float)p / 256.0f / 100.0f;
    }
    return ESP_OK;
}

esp_err_t bmp280_delete(bmp280_handle_t d)
{
    ESP_RETURN_ON_FALSE(d, ESP_ERR_INVALID_ARG, TAG, "bad handle");
    esp_err_t err = i2c_master_bus_rm_device(d->i2c);
    free(d);
    return err;
}
