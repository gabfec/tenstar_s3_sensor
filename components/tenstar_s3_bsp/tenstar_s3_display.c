/*
 * Display part of the BSP: ST7789 1.14" 240x135 IPS TFT on SPI, plus LVGL.
 *
 * Panel settings (offset 40/53, colour inversion, 40 MHz, landscape orientation)
 * follow Adafruit's CircuitPython board file for the ESP32-S3 TFT Feather:
 * https://github.com/adafruit/circuitpython/blob/main/ports/espressif/boards/adafruit_feather_esp32s3_tft/board.c
 * (MADCTL 0x68 = row/column exchange + column mirror -> swap_xy + mirror_x below).
 */
#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lvgl_port.h"
#include "bsp/tenstar_s3.h"
#include "bsp_priv.h"

static const char *TAG = "bsp_display";

/* Visible area inside the ST7789's 240x320 memory (CircuitPython: column start 40, row start 53). */
#define LCD_X_GAP   40
#define LCD_Y_GAP   53

/* Landscape orientation (CircuitPython MADCTL 0x68). If the picture is upside down,
 * flip both mirror flags; if it is mirrored, flip one of them. */
#define LCD_SWAP_XY   true
#define LCD_MIRROR_X  true
#define LCD_MIRROR_Y  false

/* LVGL draws into this many lines at a time (x2 buffers, in DMA-capable RAM). */
#define LVGL_BUFFER_LINES 40

static bool s_backlight_ready;

esp_err_t bsp_display_backlight(bool on)
{
    if (!s_backlight_ready) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << BSP_LCD_BACKLIGHT,
            .mode = GPIO_MODE_OUTPUT,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "backlight pin config failed");
        s_backlight_ready = true;
    }
    return gpio_set_level(BSP_LCD_BACKLIGHT, on ? 1 : 0);   /* active high */
}

esp_err_t bsp_display_new(esp_lcd_panel_handle_t *panel_out, esp_lcd_panel_io_handle_t *io_out)
{
    ESP_RETURN_ON_FALSE(panel_out && io_out, ESP_ERR_INVALID_ARG, TAG, "bad argument");
    ESP_RETURN_ON_ERROR(bsp_power_on(), TAG, "power on failed");
    ESP_RETURN_ON_ERROR(bsp_display_backlight(false), TAG, "backlight init failed");

    /* 1. SPI bus: the display only receives data, so no MISO. */
    spi_bus_config_t bus_cfg = {
        .sclk_io_num = BSP_LCD_SCLK,
        .mosi_io_num = BSP_LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BSP_LCD_H_RES * BSP_LCD_V_RES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BSP_LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");

    /* 2. "Panel IO": how commands and pixels are sent (SPI + a D/C pin). */
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = BSP_LCD_CS,
        .dc_gpio_num = BSP_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = BSP_LCD_PIXEL_CLK,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_err_t ret = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BSP_LCD_SPI_HOST, &io_cfg, &io);
    ESP_GOTO_ON_ERROR(ret, err_bus, TAG, "panel IO init failed");

    /* 3. The ST7789 controller itself (driver built into ESP-IDF's esp_lcd). */
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BSP_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,   /* if red and blue are swapped: ..._BGR */
        .bits_per_pixel = 16,                         /* RGB565 */
    };
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_st7789(io, &panel_cfg, &panel), err_io, TAG, "ST7789 init failed");

    ESP_GOTO_ON_ERROR(esp_lcd_panel_reset(panel), err_panel, TAG, "panel reset failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_init(panel), err_panel, TAG, "panel init failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_invert_color(panel, true), err_panel, TAG, "invert failed");  /* IPS panel */
    ESP_GOTO_ON_ERROR(esp_lcd_panel_set_gap(panel, LCD_X_GAP, LCD_Y_GAP), err_panel, TAG, "gap failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_swap_xy(panel, LCD_SWAP_XY), err_panel, TAG, "swap failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_mirror(panel, LCD_MIRROR_X, LCD_MIRROR_Y), err_panel, TAG, "mirror failed");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_disp_on_off(panel, true), err_panel, TAG, "display on failed");

    *panel_out = panel;
    *io_out = io;
    return ESP_OK;

err_panel:
    esp_lcd_panel_del(panel);
err_io:
    esp_lcd_panel_io_del(io);
err_bus:
    spi_bus_free(BSP_LCD_SPI_HOST);
    return ret;
}

lv_display_t *bsp_display_start(void)
{
    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_io_handle_t io = NULL;
    if (bsp_display_new(&panel, &io) != ESP_OK) {
        return NULL;
    }

    /* LVGL gets its own task and tick timer from esp_lvgl_port. */
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    if (lvgl_port_init(&lvgl_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "LVGL port init failed");
        return NULL;
    }

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = BSP_LCD_H_RES * LVGL_BUFFER_LINES,
        .double_buffer = true,
        .hres = BSP_LCD_H_RES,
        .vres = BSP_LCD_V_RES,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = LCD_SWAP_XY,
            .mirror_x = LCD_MIRROR_X,
            .mirror_y = LCD_MIRROR_Y,
        },
        .flags = {
            .buff_dma = true,
            .swap_bytes = true,   /* SPI sends the high byte of each pixel first */
        },
    };
    lv_display_t *disp = lvgl_port_add_disp(&disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "adding display to LVGL failed");
        return NULL;
    }

    bsp_display_backlight(true);
    return disp;
}

bool bsp_display_lock(uint32_t timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void bsp_display_unlock(void)
{
    lvgl_port_unlock();
}
