/* SX1262 (Core1262-HF), send only: relays encrypted alerts to the base station. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/spi_master.h"

bool sx1262_init(spi_host_device_t host);                  /* true if the chip answers */
bool sx1262_send(const uint8_t *data, uint8_t len);        /* blocks until sent or 3 s */
