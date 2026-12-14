idf_component_register(SRCS "tenstar_s3.c" "tenstar_s3_display.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c esp_driver_gpio esp_driver_tsens esp_driver_spi
                                esp_lcd bmp280 qmi8658)
