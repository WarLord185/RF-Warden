/* XPT2046 resistive touch on bus 1. */
#pragma once
#include <stdbool.h>
#include "store.h"

void touch_init(void);
bool touch_raw(int *rx, int *ry);                                  /* true while pressed */
bool touch_point(const touch_cal_t *cal, int *x, int *y);          /* screen coordinates */
bool touch_calibrate(touch_cal_t *cal);                            /* on screen; false if nobody touched */
