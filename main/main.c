/*
 * Example: read the TENSTAR TS-ESP32-S3 board sensors through the BSP
 * and show them on the 1.14" display (and in the serial log).
 * All pin numbers, I2C/SPI setup and register details are hidden in components/.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "bsp/tenstar_s3.h"

static const char *TAG = "app";

#define MARGIN 6   /* pixels from the screen edges */

/* Background logo: 432 x 135 RGB565 image in main/scion_logo.c, generated from
 * assets/scion_logo.png by tools/png_to_lvgl.py. It is already darkened to 40 %
 * brightness so the text stays readable; to change that, re-run the script with
 * another --brightness value (see the comment at the top of the script). */
LV_IMAGE_DECLARE(scion_logo);

#define LOGO_GAP        48         /* empty pixels between one logo and the next */
#define LOGO_SCROLL_MS  20000      /* time to scroll by one logo + gap (480 px -> 24 px/s) */

/* Scroll the logo continuously from right to left, with wrap-around.
 *
 * Two copies sit side by side, one "period" (logo width + gap) apart:
 *
 *     x = 0                       x = period
 *     [ SCION logo ]  gap         [ SCION logo ]  gap
 *
 * The animation moves both from x = 0 to x = -period. At the end, copy 2 is exactly
 * where copy 1 started, so the animation can restart from 0 without a visible jump.
 * The screen (240 px) is narrower than one period (480 px), so two copies are enough.
 *
 * Measured on the board: one frame takes about 30 ms (mostly sending 65 KB over
 * 40 MHz SPI), so the display updates at up to ~30 fps, i.e. under 1 px per frame here. */
static lv_obj_t *s_logo[2];

static void logo_scroll_cb(void *var, int32_t x)
{
    int32_t period = scion_logo.header.w + LOGO_GAP;
    lv_obj_set_x(s_logo[0], x);
    lv_obj_set_x(s_logo[1], x + period);
}

static void start_logo_background(lv_obj_t *screen)
{
    /* The logos reach past the screen edges: stop the screen from becoming scrollable. */
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 2; i++) {
        s_logo[i] = lv_image_create(screen);   /* created first = drawn at the back */
        lv_image_set_src(s_logo[i], &scion_logo);
        lv_obj_set_y(s_logo[i], (BSP_LCD_V_RES - scion_logo.header.h) / 2);
    }

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_logo[0]);                    /* animation is removed if this object is deleted */
    lv_anim_set_exec_cb(&a, logo_scroll_cb);
    lv_anim_set_values(&a, 0, -(int32_t)(scion_logo.header.w + LOGO_GAP));
    lv_anim_set_duration(&a, LOGO_SCROLL_MS);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);      /* constant speed, no slowing down */
    lv_anim_start(&a);
}

void app_main(void)
{
    ESP_ERROR_CHECK(bsp_init());

    lv_display_t *disp = bsp_display_start();
    if (disp == NULL) {
        ESP_LOGE(TAG, "display failed to start");
        return;
    }

    /* Layout: the moving logo at the back, a title, then a two-column table.
     * Left column: sensor names. Right column: values, right-aligned.
     * Both columns use the same font, so their lines stay level with each other. */
    bsp_display_lock(0);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    start_logo_background(screen);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "TS-ESP32-S3 sensors");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFD000), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);

    lv_obj_t *names = lv_label_create(screen);
    lv_obj_set_style_text_font(names, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(names, lv_color_hex(0x9AA4B0), 0);
    lv_obj_set_style_text_line_space(names, 6, 0);
    lv_label_set_text(names,
                      "Air Temperature\n"
                      "Pressure\n"
                      "Chip Temperature\n"
                      "Acceleration\n"
                      "Gyroscope");
    lv_obj_align(names, LV_ALIGN_TOP_LEFT, MARGIN, 30);

    lv_obj_t *values = lv_label_create(screen);
    lv_obj_set_style_text_font(values, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(values, lv_color_white(), 0);
    lv_obj_set_style_text_line_space(values, 6, 0);
    lv_obj_set_style_text_align(values, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(values, "-\n-\n-\n-\n-");
    lv_obj_align(values, LV_ALIGN_TOP_RIGHT, -MARGIN, 30);
    /* Measured on the board: each column is at most 109 px wide and 99 px tall,
     * so the table fits the 240 x 135 screen with a 10 px gap between the columns. */
    bsp_display_unlock();

    while (1) {
        float air_c, pressure_hpa, chip_c;
        float ax, ay, az, gx, gy, gz;
        ESP_ERROR_CHECK(bsp_get_air_temperature(&air_c));
        ESP_ERROR_CHECK(bsp_get_pressure(&pressure_hpa));
        ESP_ERROR_CHECK(bsp_get_chip_temperature(&chip_c));
        ESP_ERROR_CHECK(bsp_get_acceleration(&ax, &ay, &az));
        ESP_ERROR_CHECK(bsp_get_rotation(&gx, &gy, &gz));

        ESP_LOGI(TAG, "Air: %.2f °C   Pressure: %.1f hPa   ESP32-S3 chip: %.1f °C",
                 air_c, pressure_hpa, chip_c);
        ESP_LOGI(TAG, "Accel [g]: x=%+.2f y=%+.2f z=%+.2f   Gyro [dps]: x=%+.1f y=%+.1f z=%+.1f",
                 ax, ay, az, gx, gy, gz);

        /* Format with the C library (LVGL's own printf has no float support by default).
         * One line per sensor, in the same order as the names column. */
        char text[160];
        snprintf(text, sizeof(text),
                 "%.1f °C\n"
                 "%.1f hPa\n"
                 "%.1f °C\n"
                 "%+.2f %+.2f %+.2f g\n"
                 "%+.0f %+.0f %+.0f dps",
                 air_c, pressure_hpa, chip_c, ax, ay, az, gx, gy, gz);

        bsp_display_lock(0);
        lv_label_set_text(values, text);
        bsp_display_unlock();

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
