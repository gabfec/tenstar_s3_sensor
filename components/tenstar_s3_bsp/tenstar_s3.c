#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/temperature_sensor.h"
#include "esp_check.h"
#include "esp_log.h"
#include "bmp280.h"
#include "qmi8658.h"
#include "bsp/tenstar_s3.h"
#include "bsp_priv.h"

static const char *TAG = "bsp";

static i2c_master_bus_handle_t s_bus;
static bmp280_handle_t s_bmp280;
static qmi8658_handle_t s_imu;
static temperature_sensor_handle_t s_tsens;

esp_err_t bsp_power_on(void)
{
    static bool powered;
    if (powered) {
        return ESP_OK;
    }
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BSP_POWER_EN,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "power pin config failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(BSP_POWER_EN, 1), TAG, "power pin set failed");
    vTaskDelay(pdMS_TO_TICKS(20));   /* let the regulator and sensors start */
    powered = true;
    return ESP_OK;
}

esp_err_t bsp_init(void)
{
    ESP_RETURN_ON_FALSE(s_bus == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialized");

    /* 1. Switch on power to the I2C sensors (and the display). */
    ESP_RETURN_ON_ERROR(bsp_power_on(), TAG, "power on failed");

    /* 2. Start the I2C bus on the board's SDA/SCL pins. */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = BSP_I2C_PORT,
        .sda_io_num = BSP_I2C_SDA,
        .scl_io_num = BSP_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_bus), TAG, "I2C bus init failed");

    /* 3. List what is on the bus (handy when bringing up a new board). */
    for (uint16_t a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) {
            ESP_LOGI(TAG, "I2C device at 0x%02X", a);
        }
    }

    /* 4. The BMP280 can be at either address depending on how SDO is wired
     *    (on the TENSTAR board it answers at 0x77). */
    uint16_t addr = (i2c_master_probe(s_bus, BMP280_I2C_ADDR_HIGH, 50) == ESP_OK)
                    ? BMP280_I2C_ADDR_HIGH : BMP280_I2C_ADDR_LOW;
    ESP_RETURN_ON_ERROR(bmp280_create(s_bus, addr, &s_bmp280), TAG, "BMP280 not found at 0x76 or 0x77");

    /* 5. The QMI8658C IMU: 0x6A if its SA0 pin is high/floating, 0x6B if pulled low
     *    (on the TENSTAR board it answers at 0x6B). */
    addr = (i2c_master_probe(s_bus, QMI8658_I2C_ADDR_SA0_LOW, 50) == ESP_OK)
           ? QMI8658_I2C_ADDR_SA0_LOW : QMI8658_I2C_ADDR_SA0_HIGH;
    ESP_RETURN_ON_ERROR(qmi8658_create(s_bus, addr, QMI8658_ACC_4G, QMI8658_GYR_512DPS, &s_imu),
                        TAG, "QMI8658C not found at 0x6A or 0x6B");

    /* 6. The BOOT button: input with pull-up, pressing it connects GPIO0 to ground. */
    gpio_config_t btn_cfg = {
        .pin_bit_mask = 1ULL << BSP_BUTTON_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&btn_cfg), TAG, "button config failed");

    /* 7. The ESP32-S3's built-in temperature sensor. */
    temperature_sensor_config_t ts_cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(10, 80);
    ESP_RETURN_ON_ERROR(temperature_sensor_install(&ts_cfg, &s_tsens), TAG, "tsens install failed");
    ESP_RETURN_ON_ERROR(temperature_sensor_enable(s_tsens), TAG, "tsens enable failed");

    return ESP_OK;
}

esp_err_t bsp_get_air_temperature(float *celsius)
{
    ESP_RETURN_ON_FALSE(s_bmp280, ESP_ERR_INVALID_STATE, TAG, "call bsp_init() first");
    return bmp280_read(s_bmp280, celsius, NULL);
}

esp_err_t bsp_get_pressure(float *hpa)
{
    ESP_RETURN_ON_FALSE(s_bmp280, ESP_ERR_INVALID_STATE, TAG, "call bsp_init() first");
    return bmp280_read(s_bmp280, NULL, hpa);
}

esp_err_t bsp_get_chip_temperature(float *celsius)
{
    ESP_RETURN_ON_FALSE(s_tsens, ESP_ERR_INVALID_STATE, TAG, "call bsp_init() first");
    return temperature_sensor_get_celsius(s_tsens, celsius);
}

esp_err_t bsp_get_imu(qmi8658_data_t *data)
{
    ESP_RETURN_ON_FALSE(s_imu, ESP_ERR_INVALID_STATE, TAG, "call bsp_init() first");
    return qmi8658_read(s_imu, data);
}

esp_err_t bsp_get_acceleration(float *x_g, float *y_g, float *z_g)
{
    qmi8658_data_t d;
    ESP_RETURN_ON_ERROR(bsp_get_imu(&d), TAG, "IMU read failed");
    if (x_g) *x_g = d.acc_x;
    if (y_g) *y_g = d.acc_y;
    if (z_g) *z_g = d.acc_z;
    return ESP_OK;
}

esp_err_t bsp_get_rotation(float *x_dps, float *y_dps, float *z_dps)
{
    qmi8658_data_t d;
    ESP_RETURN_ON_ERROR(bsp_get_imu(&d), TAG, "IMU read failed");
    if (x_dps) *x_dps = d.gyr_x;
    if (y_dps) *y_dps = d.gyr_y;
    if (z_dps) *z_dps = d.gyr_z;
    return ESP_OK;
}

bool bsp_button_pressed(void)
{
    return gpio_get_level(BSP_BUTTON_BOOT) == 0;
}

i2c_master_bus_handle_t bsp_i2c_get_bus(void)
{
    return s_bus;
}
