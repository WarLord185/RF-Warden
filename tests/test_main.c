/* Host tests for the parts with no hardware: link framing, 802.11 parsing and the detection rules. */
#include <stdio.h>
#include <string.h>
#include "rfw_80211.h"
#include "rfw_detect.h"
#include "rfw_link.h"

static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)

static void test_link(void)
{
    uint8_t msg[64], payload[10] = {1, 2, 3, 0xA5, 0x5A, 6, 7, 8, 9, 10};
    size_t n = rfw_link_build(msg, RFW_MSG_AP, payload, sizeof(payload));
    rfw_parser_t p = {0};
    int got = 0;
    const uint8_t noise[] = {0x00, 0xA5, 0x11, 0xA5};     /* line noise, ending in a stray sync byte */
    for (size_t i = 0; i < sizeof(noise); i++) got += rfw_link_feed(&p, noise[i]);
    for (size_t i = 0; i < n; i++) got += rfw_link_feed(&p, msg[i]);
    CHECK(got == 1 && p.type == RFW_MSG_AP && p.len == 10 && memcmp(p.buf, payload, 10) == 0);
    msg[7] ^= 1;
    got = 0;
    for (size_t i = 0; i < n; i++) got += rfw_link_feed(&p, msg[i]);
    CHECK(got == 0 && p.crc_errors == 1);
    CHECK(sizeof(rfw_ap_msg_t) <= RFW_LINK_MAX_PAYLOAD && sizeof(rfw_config_msg_t) <= RFW_LINK_MAX_PAYLOAD);
    /* CRC-16/XMODEM published check value */
    uint16_t c = 0;
    for (const char *s = "123456789"; *s; s++) c = rfw_crc_update(c, (uint8_t)*s);
    CHECK(c == 0x31C3);
}

static size_t beacon(uint8_t *f, const char *ssid, uint8_t channel, int rsn_akm)
{
    memset(f, 0, 128);
    f[0] = 0x80;
    memset(f + 4, 0xFF, 6);
    memcpy(f + 10, "\x02\x11\x22\x33\x44\x55", 6);
    memcpy(f + 16, "\x02\x11\x22\x33\x44\x55", 6);
    size_t i = 36, l = strlen(ssid);
    f[i++] = 0; f[i++] = (uint8_t)l; memcpy(f + i, ssid, l); i += l;
    f[i++] = 3; f[i++] = 1; f[i++] = channel;
    if (rsn_akm) {
        const uint8_t rsn[] = {48, 20, 1, 0, 0, 0x0F, 0xAC, 4, 1, 0, 0, 0x0F, 0xAC, 4,
                               1, 0, 0, 0x0F, 0xAC, (uint8_t)rsn_akm, 0x80, 0};
        memcpy(f + i, rsn, sizeof(rsn));
        i += sizeof(rsn);
    }
    return i;
}

static void test_parse(void)
{
    uint8_t f[128];
    rfw_frame_t out;
    size_t n = beacon(f, "TTWiFi", 6, 0);
    CHECK(rfw_parse_mgmt(f, n, &out) && out.kind == RFW_FRAME_BEACON);
    CHECK(out.ssid_len == 6 && memcmp(out.ssid, "TTWiFi", 6) == 0 && out.ds_channel == 6 && out.sec == RFW_SEC_OPEN);
    n = beacon(f, "Campus", 1, 2);
    CHECK(rfw_parse_mgmt(f, n, &out) && out.sec == RFW_SEC_WPA2 && out.cipher == RFW_CIPH_CCMP && out.pmf == 1);
    n = beacon(f, "Campus", 1, 8);
    CHECK(rfw_parse_mgmt(f, n, &out) && out.sec == RFW_SEC_WPA3);

    /* truncated and random input must be rejected or read safely */
    for (size_t cut = 0; cut <= n; cut++) rfw_parse_mgmt(f, cut, &out);
    uint32_t x = 1;
    for (int k = 0; k < 20000; k++) {
        uint8_t r[96];
        for (size_t i = 0; i < sizeof(r); i++) { x = x * 1103515245u + 12345u; r[i] = (uint8_t)(x >> 16); }
        r[0] &= 0xF0;
        rfw_parse_mgmt(r, x % sizeof(r), &out);
    }

    memset(f, 0, 26);
    f[0] = 0xC0; f[24] = 7;
    CHECK(rfw_parse_mgmt(f, 26, &out) && out.kind == RFW_FRAME_DEAUTH && out.reason == 7);
    f[0] = 0x08;   /* a data frame is never decoded */
    CHECK(!rfw_parse_mgmt(f, 26, &out));
}

static void test_twin(void)
{
    rfw_trusted_list_t t = {0};
    const uint8_t a[6] = {2, 0, 0, 0, 0, 1}, b[6] = {2, 0, 0, 0, 0, 2};
    CHECK(rfw_trusted_add(&t, "Campus", 6, a, RFW_SEC_WPA2, 6));
    CHECK(rfw_twin_check(&t, "Other", 5, b, RFW_SEC_OPEN, 6) == RFW_TWIN_NOT_TRUSTED_NAME);
    CHECK(rfw_twin_check(&t, "Campus", 6, b, RFW_SEC_WPA2, 6) == RFW_TWIN_UNKNOWN_ADDRESS);
    CHECK(rfw_twin_check(&t, "Campus", 6, a, RFW_SEC_OPEN, 6) == RFW_TWIN_WEAKER_SECURITY);
    CHECK(rfw_twin_check(&t, "Campus", 6, a, RFW_SEC_WPA2, 11) == RFW_TWIN_UNEXPECTED_CHANNEL);
    CHECK(rfw_twin_check(&t, "Campus", 6, a, RFW_SEC_WPA2, 6) == RFW_TWIN_OK);
    CHECK(rfw_trusted_add(&t, "Campus", 6, a, RFW_SEC_WPA2, 11) && t.count == 1);
    CHECK(rfw_trusted_channels(&t) == ((1u << 6) | (1u << 11)));
    rfw_trusted_remove(&t, 0);
    CHECK(t.count == 0);
}

static void test_deauth(void)
{
    rfw_deauth_t d = {0};
    const uint8_t ap[6] = {2, 0, 0, 0, 0, 1};
    int hits = 0;
    for (int i = 0; i < 9; i++) hits += rfw_deauth_feed(&d, ap, 42, 1000 + i * 100);
    CHECK(hits == 0);
    CHECK(rfw_deauth_feed(&d, ap, 42, 1900));                /* the 10th */
    for (int i = 0; i < 30; i++) CHECK(!rfw_deauth_feed(&d, ap, 43, 100000 + i * 600));  /* too slow */
    /* frames spread over many targets do not add up */
    for (int i = 0; i < 40; i++) CHECK(!rfw_deauth_feed(&d, ap, 100 + i, 200000 + i));
}

static void test_noise(void)
{
    rfw_noise_t n = {0};
    uint32_t t = 0;
    for (int i = 0; i < 200; i++, t += 50) CHECK(!rfw_noise_feed(&n, -100.0f + (i % 3), t));
    for (int i = 0; i < 20; i++, t += 50) CHECK(!rfw_noise_feed(&n, -60.0f, t));      /* 1 s remote press */
    for (int i = 0; i < 100; i++, t += 50) CHECK(!rfw_noise_feed(&n, -99.0f, t));
    uint32_t start = t, alerted = 0;
    for (int i = 0; i < 200; i++, t += 50)
        if (rfw_noise_feed(&n, -60.0f, t) && !alerted) alerted = t;
    CHECK(alerted && alerted - start >= RFW_NOISE_HOLD_MS && alerted - start <= 10000);   /* FR-3 */
}

static void test_sched(void)
{
    rfw_sched_t s;
    rfw_sched_init(&s);
    s.trusted_mask = 1u << 6;
    int on6 = 0, seen = 0;
    for (int i = 0; i < 22; i++) {
        uint8_t ch = rfw_sched_next(&s, i * RFW_DWELL_MS);
        if (i % 2 == 0) on6 += ch == 6; else seen |= 1 << ch;
    }
    CHECK(on6 == 11);                     /* trusted channel every other dwell */
    CHECK(seen == 0x0FFE);                /* all of 1..11 in 22 dwells */

    rfw_sched_deauth(&s, 3, 10000);
    CHECK(rfw_sched_next(&s, 10500) == 3 && rfw_sched_next(&s, 11900) == 3);
    int held = 0;
    uint32_t t = 12001;
    for (int i = 0; i < 20; i++, t += RFW_DWELL_MS) {   /* flood continues after the hold */
        rfw_sched_deauth(&s, 3, t);
        rfw_sched_next(&s, t);
        held += s.holding;
    }
    CHECK(held == 0);
    for (int i = 0; i < 4; i++, t += RFW_DWELL_MS) rfw_sched_next(&s, t);
    rfw_sched_deauth(&s, 3, t);
    CHECK(s.holding);                     /* allowed again after a full sweep */
}

static rfw_event_t ev(uint8_t type, uint8_t sev, uint8_t band, uint64_t key)
{
    rfw_event_t e = {.type = type, .severity = sev, .band = band, .key = key};
    strcpy(e.text, "x");
    return e;
}

static void test_alerts(void)
{
    static rfw_alerts_t m;
    int i = -1;
    rfw_event_t d = ev(RFW_AL_DEAUTH, RFW_SEV_MEDIUM, RFW_BAND_WIFI, 1);
    rfw_event_t n = ev(RFW_AL_INTERFERENCE, RFW_SEV_MEDIUM, RFW_BAND_915, 2);
    CHECK(rfw_alert_report(&m, &d, 1000, &i) == RFW_REPORT_NEW);
    CHECK(rfw_alert_report(&m, &d, 2000, &i) == RFW_REPORT_MERGED && m.a[i].count == 2);
    CHECK(rfw_alert_report(&m, &n, 9000, &i) == RFW_REPORT_ESCALATED);
    CHECK(m.a[i].severity == RFW_SEV_HIGH && m.a[i].bands == (RFW_BAND_WIFI | RFW_BAND_915));
    CHECK(rfw_alert_report(&m, &n, 9500, &i) == RFW_REPORT_MERGED);
    rfw_alert_ack(&m, i);
    rfw_alert_tick(&m, 30000);
    CHECK(m.a[i].state == RFW_STATE_ACKED);          /* cause seen too recently to close */
    rfw_alert_tick(&m, 9500 + RFW_MERGE_MS);
    CHECK(m.a[i].state == RFW_STATE_CLOSED);
    CHECK(rfw_alert_report(&m, &d, 100000, &i) == RFW_REPORT_NEW);

    static rfw_alerts_t r;
    int suppressed = 0;
    for (int k = 0; k < 50; k++) {
        rfw_event_t e = ev(RFW_AL_EVIL_TWIN, RFW_SEV_HIGH, RFW_BAND_WIFI, 1000 + k);
        suppressed += rfw_alert_report(&r, &e, 500 + k, &i) == RFW_REPORT_SUPPRESSED;
    }
    CHECK(suppressed == 50 - RFW_NEW_ALERTS_PER_MIN);
}

int main(void)
{
    test_link();
    test_parse();
    test_twin();
    test_deauth();
    test_noise();
    test_sched();
    test_alerts();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
