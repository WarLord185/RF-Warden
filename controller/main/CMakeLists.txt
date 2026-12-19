idf_component_register(SRCS "main.c" "app.c" "store.c" "link.c" "lcd.c" "touch.c" "cc1101.c" "sx1262.c" "radio.c" "ui.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES rfw_common esp_driver_spi esp_driver_gpio esp_driver_uart esp_driver_sdspi
                                     fatfs sdmmc nvs_flash esp_timer mbedtls bootloader_support esp_psram)
