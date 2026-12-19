#include "lcd.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "font8x16.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUF_PIXELS (LCD_W * 16)

static spi_device_handle_t s_dev;
static uint16_t *s_buf;

static void send(int is_data, const void *d, size_t n)
{
    if (!n) return;
    gpio_set_level(PIN_LCD_DC, is_data);
    spi_transaction_t t = {.length = n * 8, .tx_buffer = d};
    ESP_ERROR_CHECK(spi_device_transmit(s_dev, &t));
}

static void command(uint8_t c, const void *args, size_t n)
{
    send(0, &c, 1);
    send(1, args, n);
}

static void window(int x, int y, int w, int h)
{
    int x1 = x + w - 1, y1 = y + h - 1;
    uint8_t col[4] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t row[4] = {(uint8_t)(y >> 8), (uint8_t)y, (uint8_t)(y1 >> 8), (uint8_t)y1};
    command(0x2A, col, 4);
    command(0x2B, row, 4);
    command(0x2C, NULL, 0);
}

static uint16_t swap(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

void lcd_init(void)
{
    gpio_reset_pin(PIN_LCD_DC);
    gpio_set_direction(PIN_LCD_DC, GPIO_MODE_OUTPUT);
    gpio_reset_pin(PIN_LCD_BL);
    gpio_set_direction(PIN_LCD_BL, GPIO_MODE_OUTPUT);
    spi_device_interface_config_t dc = {.clock_speed_hz = 26 * 1000 * 1000, .mode = 0, .spics_io_num = PIN_LCD_CS,
                                        .queue_size = 1, .flags = SPI_DEVICE_NO_DUMMY};
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dc, &s_dev));
    s_buf = heap_caps_malloc(BUF_PIXELS * 2, MALLOC_CAP_DMA);
    configASSERT(s_buf);

    command(0x01, NULL, 0);                 /* software reset: the RESET wire just goes to the board's RST */
    vTaskDelay(pdMS_TO_TICKS(150));
    command(0x11, NULL, 0);                 /* sleep out */
    vTaskDelay(pdMS_TO_TICKS(150));
    command(0x3A, "\x55", 1);               /* 16 bits per pixel */
    command(0x36, "\x28", 1);               /* landscape, BGR panel. Use 0xE8 if upside down */
    command(0x29, NULL, 0);                 /* display on */
    lcd_fill(0, 0, LCD_W, LCD_H, 0);
    lcd_backlight(1);
}

void lcd_backlight(int on) { gpio_set_level(PIN_LCD_BL, on != 0); }

void lcd_fill(int x, int y, int w, int h, uint16_t colour)
{
    if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H) return;
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;
    int total = w * h, chunk = total < BUF_PIXELS ? total : BUF_PIXELS;
    for (int i = 0; i < chunk; i++) s_buf[i] = swap(colour);
    window(x, y, w, h);
    while (total > 0) {
        int n = total < chunk ? total : chunk;
        send(1, s_buf, (size_t)n * 2);
        total -= n;
    }
}

void lcd_printf(int x, int y, int cols, int scale, uint16_t fg, uint16_t bg, const char *fmt, ...)
{
    char text[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    int len = (int)strlen(text);
    if (cols <= 0) cols = len;
    int cw = 8 * scale, ch = 16 * scale;
    if (cols > (LCD_W - x) / cw) cols = (LCD_W - x) / cw;
    if (cols <= 0 || x < 0 || y < 0 || y + ch > LCD_H) return;

    for (int c = 0; c < cols; c++) {        /* one character cell at a time keeps the buffer small */
        char k = c < len ? text[c] : ' ';
        if (k < 32 || k > 126) k = '?';
        const uint8_t *g = font8x16[k - 32];
        for (int py = 0; py < ch; py++)
            for (int px = 0; px < cw; px++)
                s_buf[py * cw + px] = swap((g[py / scale] & (0x80 >> (px / scale))) ? fg : bg);
        window(x + c * cw, y, cw, ch);
        send(1, s_buf, (size_t)cw * ch * 2);
    }
}
