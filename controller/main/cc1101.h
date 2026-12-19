/* Receive-only CC1101 driver. There is deliberately no transmit function (NFR-1). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/spi_master.h"

typedef struct { spi_device_handle_t dev; bool present; } cc1101_t;

bool  cc1101_init(cc1101_t *c, spi_host_device_t host, int cs_pin);
void  cc1101_listen(cc1101_t *c, uint32_t freq_hz);   /* retune and enter receive */
float cc1101_rssi_dbm(cc1101_t *c);
