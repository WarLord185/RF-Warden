#include "touch.h"
#include <stdlib.h>
#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd.h"

static spi_device_handle_t s_dev;

void touch_init(void)
{
    gpio_reset_pin(PIN_TOUCH_IRQ);
    gpio_set_direction(PIN_TOUCH_IRQ, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_TOUCH_IRQ, GPIO_PULLUP_ONLY);
    spi_device_interface_config_t dc = {.clock_speed_hz = 2000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS,
                                        .queue_size = 1};
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dc, &s_dev));
}

static int sample(uint8_t cmd)
{
    spi_transaction_t t = {.length = 24, .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
                           .tx_data = {cmd, 0, 0}};
    ESP_ERROR_CHECK(spi_device_transmit(s_dev, &t));
    return ((t.rx_data[1] << 8) | t.rx_data[2]) >> 3;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

bool touch_raw(int *rx, int *ry)
{
    if (gpio_get_level(PIN_TOUCH_IRQ)) return false;
    int xs[5], ys[5];
    for (int i = 0; i < 5; i++) {
        xs[i] = sample(0xD0);
        ys[i] = sample(0x90);
    }
    if (gpio_get_level(PIN_TOUCH_IRQ)) return false;     /* lifted while reading */
    qsort(xs, 5, sizeof(int), cmp_int);
    qsort(ys, 5, sizeof(int), cmp_int);
    *rx = xs[2];
    *ry = ys[2];
    return true;
}

bool touch_point(const touch_cal_t *cal, int *x, int *y)
{
    int rx, ry;
    if (!touch_raw(&rx, &ry) || cal->u2 == cal->u1 || cal->v3 == cal->v1) return false;
    int u = cal->swap ? ry : rx, v = cal->swap ? rx : ry;
    *x = 20 + (u - cal->u1) * 280 / (cal->u2 - cal->u1);
    *y = 20 + (v - cal->v1) * 200 / (cal->v3 - cal->v1);
    return true;
}

static bool wait_tap(int sx, int sy, int *rx, int *ry)
{
    lcd_fill(sx - 8, sy, 17, 1, RGB(255, 255, 255));
    lcd_fill(sx, sy - 8, 1, 17, RGB(255, 255, 255));
    bool got = false;
    for (int i = 0; i < 1000 && !got; i++) {              /* 20 s */
        vTaskDelay(pdMS_TO_TICKS(20));
        got = touch_raw(rx, ry);
    }
    int a, b;
    while (got && touch_raw(&a, &b)) vTaskDelay(pdMS_TO_TICKS(20));
    vTaskDelay(pdMS_TO_TICKS(200));
    lcd_fill(sx - 8, sy - 8, 17, 17, 0);
    return got;
}

bool touch_calibrate(touch_cal_t *cal)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        lcd_fill(0, 0, LCD_W, LCD_H, 0);
        lcd_printf(68, 112, 0, 1, RGB(255, 255, 255), 0, "Press each cross firmly");
        int x1, y1, x2, y2, x3, y3;
        if (!wait_tap(20, 20, &x1, &y1) || !wait_tap(300, 20, &x2, &y2) || !wait_tap(20, 220, &x3, &y3)) return false;
        cal->swap = abs(x2 - x1) < abs(y2 - y1);
        cal->u1 = (int16_t)(cal->swap ? y1 : x1);
        cal->u2 = (int16_t)(cal->swap ? y2 : x2);
        cal->v1 = (int16_t)(cal->swap ? x1 : y1);
        cal->v3 = (int16_t)(cal->swap ? x3 : y3);
        if (abs(cal->u2 - cal->u1) > 800 && abs(cal->v3 - cal->v1) > 800) return true;
    }
    return false;
}
