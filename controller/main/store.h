/* Keys and settings in NVS, encrypted event log on the microSD card. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rfw_detect.h"

typedef struct { int16_t swap, u1, u2, v1, v3; } touch_cal_t;

void store_init(void);                      /* NVS, keys, boot counter */
bool store_sd_start(void);                  /* mount the card and start the log writer (bus 1 must be up) */
void store_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void store_load_trusted(rfw_trusted_list_t *t);
void store_save_trusted(const rfw_trusted_list_t *t);
bool store_load_touch(touch_cal_t *c);
void store_save_touch(const touch_cal_t *c);
const uint8_t *store_id_key(void);          /* sent to the Wi-Fi sensor */
const uint8_t *store_lora_key(void);
uint32_t store_boot_count(void);
bool store_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                const uint8_t *in, size_t len, uint8_t *out, uint8_t tag[16]);
void store_factory_reset(void);             /* erases logs, keys and settings, then restarts */
