/*
 * Detection rules from proposal Table 19 and Figure 17. Pure C: every function takes the time as an argument,
 * so recorded or made-up traces can be replayed on a PC (see tests/).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ starting values (calibrate in Phase 2) */
#define RFW_DWELL_MS             120
#define RFW_HOLD_MS              2000
#define RFW_WIFI_CHANNELS        11      /* 2.4 GHz only on the XIAO C6 */
#define RFW_DEAUTH_THRESHOLD     10
#define RFW_DEAUTH_WINDOW_MS     5000
#define RFW_NOISE_SPREADS        3.0f
#define RFW_NOISE_MIN_SPREAD_DB  2.0f
#define RFW_NOISE_HOLD_MS        5000
#define RFW_NOISE_WARMUP         20      /* samples before a level can raise anything */
#define RFW_NOISE_REBASE_MS      600000  /* a rise lasting this long becomes the new normal */
#define RFW_CORRELATE_MS         10000
#define RFW_MERGE_MS             60000
#define RFW_NEW_ALERTS_PER_MIN   10

/* ------------------------------------------------------------------ Wi-Fi channel schedule (Figure 3) */
typedef struct {
    uint16_t trusted_mask;      /* bit n = channel n */
    uint8_t  sweep_next;        /* 1..RFW_WIFI_CHANNELS */
    uint8_t  trusted_last;
    bool     trusted_turn;
    bool     holding;
    uint8_t  hold_channel;
    uint32_t hold_until;
    uint8_t  sweeps_needed;     /* sweep steps still owed before another hold is allowed */
} rfw_sched_t;

void    rfw_sched_init(rfw_sched_t *s);
uint8_t rfw_sched_next(rfw_sched_t *s, uint32_t now_ms);              /* call once per dwell */
void    rfw_sched_deauth(rfw_sched_t *s, uint8_t channel, uint32_t now_ms);

/* ------------------------------------------------------------------ rogue / evil-twin rule (Figure 17) */
#define RFW_MAX_TRUSTED 16

typedef struct {
    uint8_t  ssid_len;
    char     ssid[32];
    uint8_t  bssid[6];
    uint8_t  sec;
    uint16_t channel_mask;
} rfw_trusted_t;

typedef struct {
    uint8_t       count;
    rfw_trusted_t e[RFW_MAX_TRUSTED];
} rfw_trusted_list_t;

typedef enum {
    RFW_TWIN_NOT_TRUSTED_NAME = 0,
    RFW_TWIN_OK,
    RFW_TWIN_UNKNOWN_ADDRESS,     /* high */
    RFW_TWIN_WEAKER_SECURITY,     /* high */
    RFW_TWIN_UNEXPECTED_CHANNEL,  /* low */
} rfw_twin_t;

rfw_twin_t rfw_twin_check(const rfw_trusted_list_t *t, const char *ssid, uint8_t ssid_len,
                          const uint8_t bssid[6], uint8_t sec, uint8_t channel);
int      rfw_trusted_find(const rfw_trusted_list_t *t, const uint8_t bssid[6]);
bool     rfw_trusted_add(rfw_trusted_list_t *t, const char *ssid, uint8_t ssid_len,
                         const uint8_t bssid[6], uint8_t sec, uint8_t channel);
void     rfw_trusted_remove(rfw_trusted_list_t *t, int index);
uint16_t rfw_trusted_channels(const rfw_trusted_list_t *t);

/* ------------------------------------------------------------------ deauthentication flood */
#define RFW_DEAUTH_TARGETS 16

typedef struct {
    bool     used;
    uint8_t  bssid[6];
    uint64_t target;
    uint32_t t[RFW_DEAUTH_THRESHOLD];
    uint8_t  head, n;
    uint32_t last;
} rfw_deauth_slot_t;

typedef struct { rfw_deauth_slot_t s[RFW_DEAUTH_TARGETS]; } rfw_deauth_t;

/* True when this frame brings the target to the threshold inside the window. */
bool rfw_deauth_feed(rfw_deauth_t *d, const uint8_t bssid[6], uint64_t target, uint32_t now_ms);

/* ------------------------------------------------------------------ sub-GHz noise floor */
typedef struct {
    float    avg, spread;
    uint16_t samples;
    bool     above;
    uint32_t above_since, last_above;
} rfw_noise_t;

/* True while the level has stayed above the rolling average by the set number of spreads for long enough. */
bool  rfw_noise_feed(rfw_noise_t *n, float dbm, uint32_t now_ms);
float rfw_noise_threshold(const rfw_noise_t *n);

/* ------------------------------------------------------------------ alert manager with cross-band correlation */
typedef enum { RFW_BAND_WIFI = 1, RFW_BAND_433 = 2, RFW_BAND_915 = 4 } rfw_band_t;
typedef enum { RFW_SEV_LOW = 1, RFW_SEV_MEDIUM, RFW_SEV_HIGH, RFW_SEV_CRITICAL } rfw_severity_t;
typedef enum { RFW_AL_EVIL_TWIN = 1, RFW_AL_WEAK_SECURITY, RFW_AL_CHANNEL, RFW_AL_DEAUTH, RFW_AL_INTERFERENCE } rfw_alert_type_t;
typedef enum { RFW_STATE_NEW = 0, RFW_STATE_ACKED, RFW_STATE_CLOSED } rfw_alert_state_t;

#define RFW_MAX_ALERTS 32

typedef struct {
    uint8_t  type;          /* rfw_alert_type_t */
    uint8_t  severity;      /* rfw_severity_t */
    uint8_t  band;          /* rfw_band_t */
    uint8_t  channel;
    uint64_t key;           /* identifies the cause, so repeats merge */
    char     text[40];
} rfw_event_t;

typedef struct {
    bool     used;
    uint32_t id;
    uint8_t  type, severity, bands, channel, state;
    uint64_t key, key2;     /* key2 = the other band's cause after correlation */
    uint32_t first_ms, last_ms, count;
    char     text[40];
} rfw_alert_t;

typedef struct {
    rfw_alert_t a[RFW_MAX_ALERTS];
    uint32_t    next_id;
    uint32_t    window_start, window_new, suppressed;
} rfw_alerts_t;

typedef enum { RFW_REPORT_NEW, RFW_REPORT_ESCALATED, RFW_REPORT_MERGED, RFW_REPORT_SUPPRESSED } rfw_report_t;

rfw_report_t rfw_alert_report(rfw_alerts_t *m, const rfw_event_t *ev, uint32_t now_ms, int *index);
void         rfw_alert_ack(rfw_alerts_t *m, int index);
void         rfw_alert_tick(rfw_alerts_t *m, uint32_t now_ms);   /* closes acknowledged alerts that went quiet */
