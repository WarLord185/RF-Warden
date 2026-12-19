#include "rfw_detect.h"
#include <string.h>

/* ------------------------------------------------------------------ channel schedule */
void rfw_sched_init(rfw_sched_t *s)
{
    memset(s, 0, sizeof(*s));
    s->sweep_next = 1;
    s->trusted_turn = true;
}

static uint8_t next_trusted(rfw_sched_t *s)
{
    for (int k = 1; k <= 14; k++) {
        uint8_t ch = (uint8_t)((s->trusted_last + k - 1) % 14 + 1);
        if (s->trusted_mask & (1u << ch)) {
            s->trusted_last = ch;
            return ch;
        }
    }
    return 0;
}

uint8_t rfw_sched_next(rfw_sched_t *s, uint32_t now_ms)
{
    if (s->holding) {
        if ((int32_t)(s->hold_until - now_ms) > 0) return s->hold_channel;
        s->holding = false;
        s->sweeps_needed = RFW_WIFI_CHANNELS;
    }
    if (s->trusted_turn && s->trusted_mask) {
        s->trusted_turn = false;
        uint8_t ch = next_trusted(s);
        if (ch) return ch;
    }
    s->trusted_turn = true;
    uint8_t ch = s->sweep_next;
    s->sweep_next = (uint8_t)(ch % RFW_WIFI_CHANNELS + 1);
    if (s->sweeps_needed) s->sweeps_needed--;
    return ch;
}

void rfw_sched_deauth(rfw_sched_t *s, uint8_t channel, uint32_t now_ms)
{
    if (s->holding || s->sweeps_needed) return;   /* a continuous flood cannot pin the sensor */
    s->holding = true;
    s->hold_channel = channel;
    s->hold_until = now_ms + RFW_HOLD_MS;
}

/* ------------------------------------------------------------------ trusted list and evil twin */
static bool same_name(const rfw_trusted_t *e, const char *ssid, uint8_t len)
{
    return e->ssid_len == len && memcmp(e->ssid, ssid, len) == 0;
}

rfw_twin_t rfw_twin_check(const rfw_trusted_list_t *t, const char *ssid, uint8_t ssid_len,
                          const uint8_t bssid[6], uint8_t sec, uint8_t channel)
{
    if (ssid_len == 0) return RFW_TWIN_NOT_TRUSTED_NAME;
    bool name = false;
    const rfw_trusted_t *match = NULL;
    for (int i = 0; i < t->count; i++) {
        if (!same_name(&t->e[i], ssid, ssid_len)) continue;
        name = true;
        if (memcmp(t->e[i].bssid, bssid, 6) == 0) { match = &t->e[i]; break; }
    }
    if (!name) return RFW_TWIN_NOT_TRUSTED_NAME;
    if (!match) return RFW_TWIN_UNKNOWN_ADDRESS;
    if (sec < match->sec) return RFW_TWIN_WEAKER_SECURITY;
    if (channel > 15 || !(match->channel_mask & (1u << channel))) return RFW_TWIN_UNEXPECTED_CHANNEL;
    return RFW_TWIN_OK;
}

int rfw_trusted_find(const rfw_trusted_list_t *t, const uint8_t bssid[6])
{
    for (int i = 0; i < t->count; i++)
        if (memcmp(t->e[i].bssid, bssid, 6) == 0) return i;
    return -1;
}

bool rfw_trusted_add(rfw_trusted_list_t *t, const char *ssid, uint8_t ssid_len,
                     const uint8_t bssid[6], uint8_t sec, uint8_t channel)
{
    if (ssid_len == 0 || ssid_len > 32 || channel == 0 || channel > 15) return false;
    int i = rfw_trusted_find(t, bssid);
    if (i >= 0 && same_name(&t->e[i], ssid, ssid_len)) {
        t->e[i].channel_mask |= (uint16_t)(1u << channel);
        t->e[i].sec = sec;
        return true;
    }
    if (t->count >= RFW_MAX_TRUSTED) return false;
    rfw_trusted_t *e = &t->e[t->count++];
    memset(e, 0, sizeof(*e));
    e->ssid_len = ssid_len;
    memcpy(e->ssid, ssid, ssid_len);
    memcpy(e->bssid, bssid, 6);
    e->sec = sec;
    e->channel_mask = (uint16_t)(1u << channel);
    return true;
}

void rfw_trusted_remove(rfw_trusted_list_t *t, int index)
{
    if (index < 0 || index >= t->count) return;
    memmove(&t->e[index], &t->e[index + 1], (size_t)(t->count - index - 1) * sizeof(t->e[0]));
    t->count--;
}

uint16_t rfw_trusted_channels(const rfw_trusted_list_t *t)
{
    uint16_t m = 0;
    for (int i = 0; i < t->count; i++) m |= t->e[i].channel_mask;
    return m;
}

/* ------------------------------------------------------------------ deauthentication flood */
bool rfw_deauth_feed(rfw_deauth_t *d, const uint8_t bssid[6], uint64_t target, uint32_t now_ms)
{
    rfw_deauth_slot_t *slot = NULL, *victim = &d->s[0];
    for (int i = 0; i < RFW_DEAUTH_TARGETS; i++) {
        rfw_deauth_slot_t *s = &d->s[i];
        if (s->used && s->target == target && memcmp(s->bssid, bssid, 6) == 0) { slot = s; break; }
        if (!s->used) { if (victim->used) victim = s; }
        else if (victim->used && now_ms - s->last > now_ms - victim->last) victim = s;
    }
    if (!slot) {
        slot = victim;
        memset(slot, 0, sizeof(*slot));
        slot->used = true;
        slot->target = target;
        memcpy(slot->bssid, bssid, 6);
    }
    slot->last = now_ms;
    slot->t[slot->head] = now_ms;
    slot->head = (uint8_t)((slot->head + 1) % RFW_DEAUTH_THRESHOLD);
    if (slot->n < RFW_DEAUTH_THRESHOLD) slot->n++;
    /* once full, head points at the oldest of the last THRESHOLD frames */
    return slot->n == RFW_DEAUTH_THRESHOLD && now_ms - slot->t[slot->head] <= RFW_DEAUTH_WINDOW_MS;
}

/* ------------------------------------------------------------------ noise floor */
static float absf(float v) { return v < 0 ? -v : v; }

float rfw_noise_threshold(const rfw_noise_t *n)
{
    float s = n->spread > RFW_NOISE_MIN_SPREAD_DB ? n->spread : RFW_NOISE_MIN_SPREAD_DB;
    return n->avg + RFW_NOISE_SPREADS * s;
}

bool rfw_noise_feed(rfw_noise_t *n, float dbm, uint32_t now_ms)
{
    bool warm = n->samples >= RFW_NOISE_WARMUP;
    if (warm && dbm > rfw_noise_threshold(n)) {
        if (!n->above) { n->above = true; n->above_since = now_ms; }
        n->last_above = now_ms;
        if (now_ms - n->above_since >= RFW_NOISE_REBASE_MS) {
            n->avg = dbm;
            n->above = false;
            return false;
        }
        return now_ms - n->above_since >= RFW_NOISE_HOLD_MS;   /* baseline stays frozen while above */
    }
    if (n->above && now_ms - n->last_above > 1000) n->above = false;
    if (n->samples < UINT16_MAX) n->samples++;
    float a = warm ? 0.02f : 1.0f / (float)n->samples;
    if (n->samples == 1) n->avg = dbm;
    n->spread += a * (absf(dbm - n->avg) - n->spread);
    n->avg += a * (dbm - n->avg);
    return false;
}

/* ------------------------------------------------------------------ alerts */
static bool matches(const rfw_alert_t *a, const rfw_event_t *ev)
{
    return a->used && a->state != RFW_STATE_CLOSED && (a->key == ev->key || (a->key2 && a->key2 == ev->key));
}

static int free_slot(rfw_alerts_t *m)
{
    int best = -1, best_rank = -1;
    uint32_t best_last = 0;
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        const rfw_alert_t *a = &m->a[i];
        if (!a->used) return i;
        int rank = a->state;    /* closed > acknowledged > new */
        if (rank > best_rank || (rank == best_rank && a->last_ms < best_last)) {
            best = i;
            best_rank = rank;
            best_last = a->last_ms;
        }
    }
    return best;
}

rfw_report_t rfw_alert_report(rfw_alerts_t *m, const rfw_event_t *ev, uint32_t now_ms, int *index)
{
    /* 1. repeat of a cause that is still open */
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        if (!matches(&m->a[i], ev)) continue;
        m->a[i].last_ms = now_ms;
        m->a[i].count++;
        if (index) *index = i;
        return RFW_REPORT_MERGED;
    }
    /* 2. another band reported something moments ago: one alert, one level higher (FR-12) */
    if (ev->severity > RFW_SEV_LOW) {
        for (int i = 0; i < RFW_MAX_ALERTS; i++) {
            rfw_alert_t *a = &m->a[i];
            if (!a->used || a->state == RFW_STATE_CLOSED || a->key2 || a->severity <= RFW_SEV_LOW) continue;
            if ((a->bands & ev->band) || now_ms - a->last_ms > RFW_CORRELATE_MS) continue;
            uint8_t top = a->severity > ev->severity ? a->severity : ev->severity;
            a->severity = (uint8_t)(top < RFW_SEV_CRITICAL ? top + 1 : RFW_SEV_CRITICAL);
            a->bands |= ev->band;
            a->key2 = ev->key;
            a->state = RFW_STATE_NEW;     /* it got worse, so it needs looking at again */
            a->last_ms = now_ms;
            a->count++;
            if (index) *index = i;
            return RFW_REPORT_ESCALATED;
        }
    }
    /* 3. a new alert, unless they are arriving too fast */
    if (now_ms - m->window_start >= 60000) { m->window_start = now_ms; m->window_new = 0; }
    if (m->window_new >= RFW_NEW_ALERTS_PER_MIN) {
        m->suppressed++;
        if (index) *index = -1;
        return RFW_REPORT_SUPPRESSED;
    }
    m->window_new++;
    int i = free_slot(m);
    rfw_alert_t *a = &m->a[i];
    memset(a, 0, sizeof(*a));
    a->used = true;
    a->id = ++m->next_id;
    a->type = ev->type;
    a->severity = ev->severity;
    a->bands = ev->band;
    a->channel = ev->channel;
    a->key = ev->key;
    a->first_ms = a->last_ms = now_ms;
    a->count = 1;
    memcpy(a->text, ev->text, sizeof(a->text));
    a->text[sizeof(a->text) - 1] = 0;
    if (index) *index = i;
    return RFW_REPORT_NEW;
}

void rfw_alert_ack(rfw_alerts_t *m, int index)
{
    if (index < 0 || index >= RFW_MAX_ALERTS) return;
    if (m->a[index].used && m->a[index].state == RFW_STATE_NEW) m->a[index].state = RFW_STATE_ACKED;
}

void rfw_alert_tick(rfw_alerts_t *m, uint32_t now_ms)
{
    for (int i = 0; i < RFW_MAX_ALERTS; i++) {
        rfw_alert_t *a = &m->a[i];
        if (a->used && a->state == RFW_STATE_ACKED && now_ms - a->last_ms >= RFW_MERGE_MS) a->state = RFW_STATE_CLOSED;
    }
}
