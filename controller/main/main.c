/*
 * rf-warden controller: ESP32-S3-DevKitC-1 N16R8.
 * Runs the detection rules on what the Wi-Fi sensor and sub-GHz receivers report, shows alerts on the touch
 * screen, keeps an encrypted log on microSD and relays alerts over LoRa. It never transmits on a sensed network.
 */
#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "lcd.h"
#include "link.h"
#include "radio.h"
#include "store.h"
#include "touch.h"
#include "ui.h"

void app_main(void)
{
    /* Deselect everything on bus 1 before any traffic. */
    const int cs[] = {PIN_LCD_CS, PIN_TOUCH_CS, PIN_SD_CS};
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(cs[i]);
        gpio_set_direction(cs[i], GPIO_MODE_OUTPUT);
        gpio_set_level(cs[i], 1);
    }
    store_init();
    spi_bus_config_t bus = {.sclk_io_num = PIN_LCD_SCK, .mosi_io_num = PIN_LCD_MOSI, .miso_io_num = PIN_LCD_MISO,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * 16 * 2};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    bool sd = store_sd_start();      /* the card first: it must see the bus before other devices talk */
    lcd_init();
    touch_init();

    app_init();
    bool lora = false, cc433 = false, cc915 = false;
    radio_start(&lora, &cc433, &cc915);
    app_set_presence(sd, lora, cc433, cc915);
    ESP_LOGI("main", "self-test: sd=%d lora=%d cc433=%d cc915=%d", sd, lora, cc433, cc915);
    store_logf("%lu,BOOT,n=%lu,sd=%d,lora=%d,cc433=%d,cc915=%d", (unsigned long)app_now_ms(),
               (unsigned long)store_boot_count(), sd, lora, cc433, cc915);
    radio_run();
    link_start();
    ui_run();
}
