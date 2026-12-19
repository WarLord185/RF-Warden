#include "app.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "radio.h"
#include "store.h"

static SemaphoreHandle_t  s_lock;
static app_ap_t           s_ap[APP_MAX_APS];
static rfw_alerts_t       s_alerts;
static rfw_trusted_list_t s_trusted;
static rfw_deauth_t       s_deauth;
static rfw_noise_t        s_noise[2][2];          /* [band][rest frequency, sweep] */
static bool               s_noisy[2][2];
static app_status_t       s_status;
static uint32_t           s_generation;

static const char *const TYPE_NAME[] = {"?", "EVIL_TWIN", "WEAK_SECURITY", "CHANNEL", "DEAUTH", "INTERFERENCE"};

uint32_t app_now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

#define LOCK()   xSemaphoreTake(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lock)

void app_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    store_load_trusted(&s_trusted);
    s_status.rf433.level = s_status.rf915.level = NAN;
    s_status.rf433.sweep = s_status.rf915.sweep = NAN;
}

static uint64_t fnv(const void *data, size_t n, uint64_t h)
{
    const uint8_t *p = data;
    while (n--) h = (h ^ *p++) * 1099511628211ULL;
    return h;
}

static uint64_t cause_key(uint8_t type, const void *a, size_t an, uint64_t b)
{
    uint64_t h = fnv(&type, 1, 1469598103934665603ULL);
    h = fnv(a, an, h);
    h = fnv(&b, sizeof(b), h);
    return h ? h : 1;
}

static void log_alert(const char *what, const rfw_alert_t *a)
{
    store_logf("%lu,%s,id=%lu,type=%s,sev=%u,bands=%u,ch=%u,count=%lu,%s", (unsigned long)app_now_ms(), what,
               (unsigned long)a->id, TYPE_NAME[a->type <= RFW_AL_INTERFERENCE ? a->type : 0], a->severity, a->bands,
               a->channel, (unsigned long)a->count, a->text);
}

/* lock held */
static void raise_locked(const rfw_event_t *ev)
{
    int i = -1;
    rfw_report_t r = rfw_alert_report(&s_alerts, ev, app_now_ms(), &i);
    if (r != RFW_REPORT_NEW && r != RFW_REPORT_ESCALATED) return;
    s_generation++;
    log_alert(r == RFW_REPORT_NEW ? "ALERT" : "ESCALATED", &s_alerts.a[i]);
    radio_send_alert(&s_alerts.a[i]);
}

/* lock held */
static void check_twin_locked(app_ap_t *a)
{
    const rfw_ap_msg_t *m = &a->msg;
    a->trusted = rfw_trusted_find(&s_trusted, m->bssid) >= 0;
    rfw_twin_t r = rfw_twin_check(&s_trusted, m->ssid, m->ssid_len, m->bssid, m->sec, m->channel);
    if (r == RFW_TWIN_OK || r == RFW_TWIN_NOT_TRUSTED_NAME) return;

    rfw_event_t ev = {.band = RFW_BAND_WIFI, .channel = m->channel};
    const char *what;
    if (r == RFW_TWIN_UNKNOWN_ADDRESS) {
        ev.type = RFW_AL_EVIL_TWIN; ev.severity = RFW_SEV_HIGH; what = "Copy of";
    } else if (r == RFW_TWIN_WEAKER_SECURITY) {
        ev.type = RFW_AL_WEAK_SECURITY; ev.severity = RFW_SEV_HIGH; what = "Weaker:";
    } else {
        ev.type = RFW_AL_CHANNEL; ev.severity = RFW_SEV_LOW; what = "Moved:";
    }
    ev.key = cause_key(ev.type, m->bssid, 6, 0);
    char name[33] = {0};
    for (int k = 0; k < m->ssid_len && k < 32; k++)
        name[k] = (m->ssid[k] >= 32 && m->ssid[k] <= 126) ? m->ssid[k] : '?';
    snprintf(ev.text, sizeof(ev.text), "%s %.18s %02X:%02X", what, name, m->bssid[4], m->bssid[5]);
    raise_locked(&ev);
}

void app_on_ap(const rfw_ap_msg_t *m)
{
    if (m->ssid_len > 32) return;
    uint32_t now = app_now_ms();
    LOCK();
    int idx = -1, spare = 0;
    for (int i = 0; i < APP_MAX_APS; i++) {
        if (s_ap[i].used && memcmp(s_ap[i].msg.bssid, m->bssid, 6) == 0) { idx = i; break; }
        if (!s_ap[i].used) { if (s_ap[spare].used) spare = i; }
        else if (s_ap[spare].used && now - s_ap[i].last_seen > now - s_ap[spare].last_seen) spare = i;
    }
    app_ap_t *a = &s_ap[idx >= 0 ? idx : spare];
    a->used = true;
    a->msg = *m;
    a->last_seen = now;
    check_twin_locked(a);
    UNLOCK();
}

void app_on_deauth(const rfw_deauth_msg_t *m)
{
    LOCK();
    if (rfw_deauth_feed(&s_deauth, m->bssid, m->target_id, app_now_ms())) {
        rfw_event_t ev = {.type = RFW_AL_DEAUTH, .severity = RFW_SEV_MEDIUM, .band = RFW_BAND_WIFI,
                          .channel = m->channel};
        ev.key = cause_key(ev.type, m->bssid, 6, m->target_id);
        snprintf(ev.text, sizeof(ev.text), "Deauth %s %02X:%02X:%02X ch%u",
                 (m->flags & RFW_DEAUTH_TO_BROADCAST) ? "all," : "flood,",
                 m->bssid[3], m->bssid[4], m->bssid[5], m->channel);
        raise_locked(&ev);
    }
    UNLOCK();
}

void app_on_probe(const rfw_probe_msg_t *m)
{
    LOCK();
    s_status.probes++;
    UNLOCK();
    store_logf("%lu,PROBE,client=%016llx,name=%016llx,ch=%u,rssi=%d,random=%u", (unsigned long)app_now_ms(),
               (unsigned long long)m->client_id, (unsigned long long)m->name_id, m->channel, m->rssi, m->randomised);
}

void app_on_sensor_stats(const rfw_stats_t *s)
{
    LOCK();
    s_status.sensor_channel = s->channel;
    s_status.sensor_dropped = s->dropped;
    s_status.mgmt_frames = s->mgmt_frames;
    UNLOCK();
}

void app_on_rf(int band, float dbm, bool is_sweep)
{
    int k = is_sweep ? 1 : 0;
    LOCK();
    app_rf_t *rf = band == APP_BAND_433 ? &s_status.rf433 : &s_status.rf915;
    s_noisy[band][k] = rfw_noise_feed(&s_noise[band][k], dbm, app_now_ms());
    if (is_sweep) {
        rf->sweep = dbm;
    } else {
        rf->level = dbm;
        rf->baseline = s_noise[band][0].avg;
        rf->threshold = rfw_noise_threshold(&s_noise[band][0]);
    }
    rf->interference = s_noisy[band][0] || s_noisy[band][1];
    if (s_noisy[band][k]) {
        rfw_event_t ev = {.type = RFW_AL_INTERFERENCE, .severity = RFW_SEV_MEDIUM,
                          .band = band == APP_BAND_433 ? RFW_BAND_433 : RFW_BAND_915};
        ev.key = cause_key(ev.type, &band, sizeof(band), 0);
        snprintf(ev.text, sizeof(ev.text), "Noise on %s MHz, %d dBm", band == APP_BAND_433 ? "433" : "902-928",
                 (int)dbm);
        raise_locked(&ev);
    }
    UNLOCK();
}

void app_set_presence(bool sd, bool lora, bool cc433, bool cc915)
{
    LOCK();
    s_status.sd_ok = sd;
    s_status.lora_ok = lora;
    s_status.rf433.present = cc433;
    s_status.rf915.present = cc915;
    UNLOCK();
}

void app_set_link(bool up)
{
    LOCK();
    s_status.link_up = up;
    UNLOCK();
}

void app_tick(void)
{
    uint32_t now = app_now_ms();
    LOCK();
    uint8_t before[RFW_MAX_ALERTS];
    for (int i = 0; i < RFW_MAX_ALERTS; i++) before[i] = s_alerts.a[i].state;
    rfw_alert_tick(&s_alerts, now);
    for (int i = 0; i < RFW_MAX_ALERTS; i++)
        if (s_alerts.a[i].used && before[i] != s_alerts.a[i].state) log_alert("CLOSED", &s_alerts.a[i]);
    for (int i = 0; i < APP_MAX_APS; i++)
        if (s_ap[i].used && now - s_ap[i].last_seen > 30000) s_ap[i].used = false;
    UNLOCK();
}

void app_get_status(app_status_t *out)
{
    LOCK();
    *out = s_status;
    out->suppressed = s_alerts.suppressed;
    out->trusted_count = s_trusted.count;
    out->ap_count = out->open_alerts = out->new_alerts = 0;
    for (int i = 0; i < APP_MAX_APS; i++) out->ap_count += s_ap[i].used;
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        if (!s_alerts.a[i].used || s_alerts.a[i].state == RFW_STATE_CLOSED) continue;
        out->open_alerts++;
        out->new_alerts += s_alerts.a[i].state == RFW_STATE_NEW;
    }
    UNLOCK();
}

int app_get_aps(app_ap_t *out, int max)
{
    int n = 0;
    LOCK();
    for (int i = 0; i < APP_MAX_APS; i++) {
        if (!s_ap[i].used) continue;
        int j = n < max ? n : max;                      /* insertion sort, keeping the strongest `max` */
        while (j > 0 && out[j - 1].msg.rssi < s_ap[i].msg.rssi) {
            if (j < max) out[j] = out[j - 1];
            j--;
        }
        if (j < max) out[j] = s_ap[i];
        if (n < max) n++;
    }
    UNLOCK();
    return n;
}

static bool alert_before(const rfw_alert_t *a, const rfw_alert_t *b)
{
    if (a->state != b->state) return a->state < b->state;
    if (a->severity != b->severity) return a->severity > b->severity;
    return a->last_ms > b->last_ms;
}

int app_get_alerts(rfw_alert_t *out, uint32_t *ids, int max)
{
    int n = 0;
    LOCK();
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        if (!s_alerts.a[i].used) continue;
        int j = n < max ? n : max;
        while (j > 0 && alert_before(&s_alerts.a[i], &out[j - 1])) {
            if (j < max) out[j] = out[j - 1];
            j--;
        }
        if (j < max) out[j] = s_alerts.a[i];
        if (n < max) n++;
    }
    UNLOCK();
    for (int i = 0; i < n; i++) ids[i] = out[i].id;
    return n;
}

void app_ack_alert(uint32_t id)
{
    LOCK();
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        if (s_alerts.a[i].used && s_alerts.a[i].id == id && s_alerts.a[i].state == RFW_STATE_NEW) {
            rfw_alert_ack(&s_alerts, i);
            log_alert("ACK", &s_alerts.a[i]);
        }
    }
    UNLOCK();
}

bool app_trust(const uint8_t bssid[6])
{
    bool ok = false;
    LOCK();
    for (int i = 0; i < APP_MAX_APS; i++) {
        const rfw_ap_msg_t *m = &s_ap[i].msg;
        if (!s_ap[i].used || memcmp(m->bssid, bssid, 6) != 0) continue;
        ok = rfw_trusted_add(&s_trusted, m->ssid, m->ssid_len, m->bssid, m->sec, m->channel);
        break;
    }
    if (ok) {
        store_save_trusted(&s_trusted);
        for (int i = 0; i < APP_MAX_APS; i++)           /* check everything already on the air */
            if (s_ap[i].used) check_twin_locked(&s_ap[i]);
    }
    UNLOCK();
    return ok;
}

void app_untrust(const uint8_t bssid[6])
{
    LOCK();
    int i;
    while ((i = rfw_trusted_find(&s_trusted, bssid)) >= 0) rfw_trusted_remove(&s_trusted, i);
    store_save_trusted(&s_trusted);
    for (int k = 0; k < APP_MAX_APS; k++)
        if (s_ap[k].used && memcmp(s_ap[k].msg.bssid, bssid, 6) == 0) s_ap[k].trusted = false;
    UNLOCK();
}

uint32_t app_alert_generation(void) { return s_generation; }

uint16_t app_trusted_channels(void)
{
    LOCK();
    uint16_t m = rfw_trusted_channels(&s_trusted);
    UNLOCK();
    return m;
}
