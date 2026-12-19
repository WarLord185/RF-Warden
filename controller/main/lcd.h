/* ILI9341, 320x240 landscape. Only the UI task may draw. */
#pragma once
#include <stdint.h>

#define LCD_W 320
#define LCD_H 240
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

void lcd_init(void);                      /* bus 1 (SPI2) must already be initialised */
void lcd_backlight(int on);
void lcd_fill(int x, int y, int w, int h, uint16_t colour);
/* 8x16 text times `scale`. Pads or cuts to `cols` characters, so redrawing needs no clearing. */
void lcd_printf(int x, int y, int cols, int scale, uint16_t fg, uint16_t bg, const char *fmt, ...)
    __attribute__((format(printf, 7, 8)));
