/* Owns the radio bus: sub-GHz sampling and the LoRa alert relay. */
#pragma once
#include <stdbool.h>
#include "rfw_detect.h"

void radio_start(bool *lora_ok, bool *cc433_ok, bool *cc915_ok);
void radio_run(void);                               /* start sampling once the app is ready */
void radio_send_alert(const rfw_alert_t *a);        /* queues; never blocks */
