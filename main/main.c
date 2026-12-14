/*
 * SCION Packet Run on the TENSTAR TS-ESP32-S3 - see packet_run.c for the game.
 */
#include "esp_log.h"
#include "bsp/tenstar_s3.h"
#include "packet_run.h"

static const char *TAG = "app";

void app_main(void)
{
    ESP_ERROR_CHECK(bsp_init());       /* power, I2C, sensors, BOOT button */
    bsp_display_start();               /* LCD + LVGL */

    bsp_display_lock(0);
    packet_run_start();
    bsp_display_unlock();

    ESP_LOGI(TAG, "SCION Packet Run started - press BOOT to play");
    /* app_main may return: LVGL and the game keep running in the LVGL task */
}
