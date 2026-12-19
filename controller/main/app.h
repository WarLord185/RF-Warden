/* Shared state and the detection engine. Every function here is safe to call from any task. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "rfw_detect.h"
#include "rfw_link.h"

#define APP_MAX_APS 64

typedef struct {
    bool         used, trusted;
    uint32_t     last_seen;
    rfw_ap_msg_t msg;
} app_ap_t;

typedef struct {
    bool  present;
    float level, sweep, baseline, threshold;
    bool  interference;
} app_rf_t;

typedef struct {
    bool     link_up, sd_ok, lora_ok;
    uint8_t  sensor_channel;
    uint32_t sensor_dropped, mgmt_frames, probes;
    uint32_t suppressed;
    int      trusted_count, ap_count, open_alerts, new_alerts;
    app_rf_t rf433, rf915;
} app_status_t;

enum { APP_BAND_433 = 0, APP_BAND_915 = 1 };

uint32_t app_now_ms(void);
void app_init(void);

/* inputs */
void app_on_ap(const rfw_ap_msg_t *m);
void app_on_deauth(const rfw_deauth_msg_t *m);
void app_on_probe(const rfw_probe_msg_t *m);
void app_on_sensor_stats(const rfw_stats_t *s);
void app_on_rf(int band, float dbm, bool is_sweep);
void app_set_presence(bool sd, bool lora, bool cc433, bool cc915);
void app_set_link(bool up);
void app_tick(void);

/* UI */
void     app_get_status(app_status_t *out);
int      app_get_aps(app_ap_t *out, int max);                  /* strongest first */
int      app_get_alerts(rfw_alert_t *out, uint32_t *ids, int max);  /* open and new first */
void     app_ack_alert(uint32_t id);
bool     app_trust(const uint8_t bssid[6]);
void     app_untrust(const uint8_t bssid[6]);
uint32_t app_alert_generation(void);                           /* changes when an alert is raised or escalated */
uint16_t app_trusted_channels(void);
