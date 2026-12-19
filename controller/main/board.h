/*
 * ESP32-S3-DevKitC-1 (N16R8) pin map. docs/WIRING.md lists the same numbers from the module side.
 * Left free on purpose: 0 (BOOT, used as the reset button), 3/45/46 (strapping), 19/20 (USB),
 * 35-37 (octal PSRAM), 44 (driven by the USB-serial chip).
 */
#pragma once

/* Bus 1: display, touch, microSD */
#define PIN_LCD_SCK      12
#define PIN_LCD_MOSI     11
#define PIN_LCD_MISO     13      /* touch T_DO and SD MISO only. Leave the display's SDO unconnected */
#define PIN_LCD_CS       10
#define PIN_LCD_DC       9
#define PIN_LCD_BL       14
#define PIN_TOUCH_CS     8
#define PIN_TOUCH_IRQ    18
#define PIN_SD_CS        17

/* Bus 2: radios */
#define PIN_RF_SCK       4
#define PIN_RF_MOSI      5
#define PIN_RF_MISO      6
#define PIN_CC433_CS     7
#define PIN_CC433_GDO0   15      /* wired now, used when fixed-code decoding is added */
#define PIN_CC915_CS     16
#define PIN_CC915_GDO0   1
#define PIN_LORA_CS      2
#define PIN_LORA_RST     42
#define PIN_LORA_BUSY    41
#define PIN_LORA_DIO1    40
#define PIN_LORA_RXEN    39
#define PIN_LORA_TXEN    43

/* Wi-Fi sensor link */
#define PIN_LINK_TX      21      /* -> XIAO D4 / GPIO22 */
#define PIN_LINK_RX      47      /* <- XIAO D5 / GPIO23 */

/* Reserved, not used yet: I2C for the DS3231 clock, fuel gauge and PCF8574 expander */
#define PIN_I2C_SDA      48
#define PIN_I2C_SCL      38

#define PIN_RESET_BUTTON 0       /* the on-board BOOT button, read only after start-up */

/* ------------------------------------------------------------------ build options */
#define LORA_TX_ENABLED  0       /* set to 1 ONLY with an antenna fitted to the Core1262 */
#define LORA_FREQ_HZ     915000000UL
#define LORA_POWER_DBM   14      /* proposal limit is 20 dBm */
#define LORA_RXEN_ON_TX  0       /* antenna switch: RXEN level while sending, TXEN gets the opposite. See WIRING.md */
#define PRINT_LOG_KEY    0       /* bench only: print the SD log key so tools/decrypt_log.py can read a log */
#define SCREEN_OFF_MS    60000
