# TENSTAR TS-ESP32-S3 sensors (ESP-IDF)

Board support package (BSP) and example app for the **TENSTAR TS-ESP32-S3** development
board, written for **ESP-IDF v6.1**. It reads every on-board sensor and shows the values
on the built-in 1.14" display, over a slowly scrolling SCION logo background.

```
        TS-ESP32-S3 sensors

Air Temperature               36.4 °C
Pressure                    972.5 hPa
Chip Temperature              38.5 °C
Acceleration      +0.58 +0.03 -0.97 g
Gyroscope                +4 -2 -1 dps
```

Tested on real hardware.

## The board

The TENSTAR TS-ESP32-S3 is a copy of the
[Adafruit ESP32-S3 TFT Feather](https://learn.adafruit.com/adafruit-esp32-s3-tft-feather).
It even ships with Adafruit's USB ID and firmware. Its pin numbers match Adafruit's.

| Part | Details |
|---|---|
| MCU | ESP32-S3, 4 MB embedded flash, 2 MB PSRAM |
| Display | 1.14" IPS TFT, ST7789, 240 × 135, SPI |
| BMP280 | Temperature + air pressure, I²C address **0x77** |
| QMI8658C | 6-axis IMU (accelerometer + gyroscope + temperature), I²C address **0x6B** |
| Internal | ESP32-S3 die temperature sensor |

There is **no humidity sensor**. For humidity, plug a sensor such as an SHT40 into the
STEMMA QT / Qwiic connector. It is on the same I²C bus, available via `bsp_i2c_get_bus()`.

### Pins

| Function | GPIO |
|---|---|
| Power for display, sensors and STEMMA QT (must be high) | 21 |
| I²C SDA / SCL | 42 / 41 |
| Display SPI MOSI / SCK | 35 / 36 |
| Display CS / DC / RST | 7 / 39 / 40 |
| Display backlight | 45 |

## Project layout

```
main/main.c                    Example app: sensors -> display + serial log
main/scion_logo.c              Background logo as an LVGL image (generated, see below)
assets/scion_logo.png          Original logo
tools/png_to_lvgl.py           PNG -> LVGL image converter
components/
  tenstar_s3_bsp/              Board support: pins, power, I²C bus, display, LVGL
    include/bsp/tenstar_s3.h   Public API
  bmp280/                      BMP280 driver (temperature, pressure)
  qmi8658/                     QMI8658C driver (acceleration, rotation, temperature)
sdkconfig.defaults             ESP32-S3 target, 4 MB flash, LVGL 12 px font, 240 MHz, -O2
```

The layers are kept separate on purpose:

- **App** (`main.c`) only calls `bsp_...` functions.
- **BSP** knows this board's wiring.
- **Chip drivers** know only their chip, and get the I²C bus from the BSP. They work on any board.

## BSP API

```c
#include "bsp/tenstar_s3.h"

ESP_ERROR_CHECK(bsp_init());                 // power, I²C, BMP280, QMI8658C, internal sensor

float t, p, chip;
bsp_get_air_temperature(&t);                 // °C   (BMP280)
bsp_get_pressure(&p);                        // hPa  (BMP280)
bsp_get_chip_temperature(&chip);             // °C   (ESP32-S3 die)

float ax, ay, az, gx, gy, gz;
bsp_get_acceleration(&ax, &ay, &az);         // g    (QMI8658C, ±4 g)
bsp_get_rotation(&gx, &gy, &gz);             // °/s  (QMI8658C, ±512 dps)

lv_display_t *disp = bsp_display_start();    // ST7789 + LVGL + backlight
bsp_display_lock(0);                         // LVGL runs in its own task:
lv_obj_t *label = lv_label_create(lv_screen_active());
lv_label_set_text(label, "Hello!");
bsp_display_unlock();                        // lock around every lv_... call
```

`bsp_display_new()` gives the raw `esp_lcd` panel instead, for drawing pixels without LVGL.

## Background logo

The logo is a 432 × 135 image, as tall as the screen and wider than it. It scrolls
continuously from right to left and wraps around, like a news ticker. Two copies sit
side by side with a 48 px gap. One LVGL animation moves both by one logo plus the gap
(480 px) in 20 s, then restarts. At that point the second copy is exactly where the
first one started, so the restart doesn't show. Change `LOGO_SCROLL_MS` and `LOGO_GAP`
in `main.c` to adjust it.

The image is stored in flash as RGB565 C data (117 KB). It is already darkened to 40 %
brightness so the text stays readable, which makes drawing it a plain copy rather than
a blend. To use another image, or a different brightness, regenerate it (needs Pillow):

```bash
python3 tools/png_to_lvgl.py assets/scion_logo.png main/scion_logo.c --name scion_logo --height 135 --brightness 40
```

Measured on the board, one frame takes about 30 ms, so the display runs at up to about
30 fps. Most of that time is spent sending 65 KB over the 40 MHz SPI bus. At 24 px/s the
logo moves less than one pixel per frame.

## Build and flash

Requires [ESP-IDF v6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/get-started/index.html).
The first build downloads LVGL and esp_lvgl_port from the
[ESP Component Registry](https://components.espressif.com), at the versions pinned in
`dependencies.lock`.

```bash
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

**After `idf.py flash` this board stays in download mode.** Press **RST** to start the
program, or flash with a watchdog reset instead:

```bash
cd build && esptool --chip esp32s3 -p /dev/ttyACM0 --after watchdog-reset write-flash @flash_args
```

The first time, the board runs Adafruit's firmware. To put it in download mode:
hold **BOOT**, press **RST**, release **BOOT**.

On Linux, the serial port is often only accessible to the `dialout` group. Either add
yourself to that group, or allow ESP32 boards with a udev rule:

```bash
echo 'SUBSYSTEM=="tty", ATTRS{idVendor}=="303a", MODE="0666"' | sudo tee /etc/udev/rules.d/99-esp32.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
```

The port name can change between `/dev/ttyACM0` and `/dev/ttyACM1` after a reset.

## Notes on the readings

- **Air Temperature reads high (about 35–39 °C).** The BMP280 sits next to the warm
  ESP32-S3, so it measures the board rather than the room. With the animated background
  the chip works harder and runs a few degrees warmer. Sensor placement matters as much
  as the sensor.
- **Pressure** is station pressure, not sea-level pressure. About 972 hPa is normal at
  around 400 m altitude.
- **Acceleration**: at rest, the total is about 1 g (gravity). The datasheet allows
  ±100 mg offset and ±6 % sensitivity error.
- **Gyroscope**: a few °/s at rest is the normal zero-rate offset. To remove it, average
  readings at startup while the board is still, then subtract.

## References

- [Bosch BMP280 datasheet](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmp280-ds001.pdf):
  §3.11 compensation formulas, §4 register map
- [QST QMI8658C datasheet, Rev 0.9](https://www.qstcorp.com/upload/pdf/202202/QMI8658C%20datasheet%20rev%200.9.pdf):
  tables 7, 8, 21, 22, 26 and §12.2. Every register used in the code cites its table.
- [ESP-IDF I²C master driver](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/api-reference/peripherals/i2c.html)
- [ESP-IDF temperature sensor](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/api-reference/peripherals/temp_sensor.html)
- [ESP-IDF LCD (esp_lcd)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/api-reference/peripherals/lcd/index.html)
- [LVGL documentation](https://docs.lvgl.io/9.5/)
- Adafruit ESP32-S3 TFT Feather: [pinouts](https://learn.adafruit.com/adafruit-esp32-s3-tft-feather/pinouts),
  [Arduino pin definitions](https://github.com/espressif/arduino-esp32/blob/master/variants/adafruit_feather_esp32s3_tft/pins_arduino.h),
  [CircuitPython display setup](https://github.com/adafruit/circuitpython/blob/main/ports/espressif/boards/adafruit_feather_esp32s3_tft/board.c)

## License

Code: [MIT](LICENSE). The SCION logo (`assets/scion_logo.png`, `main/scion_logo.c`) is a
trademark of its owner and is not covered by the MIT license.
