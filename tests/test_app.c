/* Runs the controller's real engine (controller/main/app.c) on a PC: sensor messages in, alerts out. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "radio.h"
#include "rfw_80211.h"
#include "store.h"

int stub_locked;
static int64_t s_us;
static int relayed, closed_logs;
static rfw_trusted_list_t saved;

int64_t esp_timer_get_time(void) { return s_us; }
void store_load_trusted(rfw_trusted_list_t *t) { *t = saved; }
void store_save_trusted(const rfw_trusted_list_t *t) { saved = *t; }
void store_logf(const char *fmt, ...) { if (strstr(fmt, "%lu,%s,id=")) { va_list a; va_start(a, fmt); va_arg(a, unsigned long); closed_logs += !strcmp(va_arg(a, char *), "CLOSED"); va_end(a); } }
void radio_send_alert(const rfw_alert_t *a) { (void)a; relayed++; }

static int failures;
#define CHECK(x) do { if (!(x)) { failures++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)

static rfw_ap_msg_t ap(uint8_t last, const char *ssid, uint8_t sec, int8_t rssi)
{
    rfw_ap_msg_t m = {.bssid = {2, 0, 0, 0, 0, last}, .ssid_len = (uint8_t)strlen(ssid), .channel = 6,
                      .rssi = rssi, .sec = sec};
    memcpy(m.ssid, ssid, strlen(ssid));
    return m;
}

int main(void)
{
    app_status_t st;
    app_init();
    app_set_link(true);
    rfw_ap_msg_t real = ap(1, "Campus", RFW_SEC_WPA2, -50), copy = ap(2, "Campus", RFW_SEC_OPEN, -40);

    app_on_ap(&real);
    app_on_ap(&copy);
    app_get_status(&st);
    CHECK(st.ap_count == 2 && st.open_alerts == 0);          /* nothing trusted yet */

    static app_ap_t list[4];
    CHECK(app_get_aps(list, 4) == 2 && list[0].msg.rssi == -40);
    CHECK(app_get_aps(list, 1) == 1 && list[0].msg.rssi == -40);

    CHECK(app_trust(real.bssid));                             /* trusting checks what is already on the air */
    app_get_status(&st);
    CHECK(st.trusted_count == 1 && st.new_alerts == 1 && relayed == 1);
    CHECK(app_trusted_channels() == (1u << 6));

    static rfw_alert_t al[5];
    uint32_t ids[5];
    CHECK(app_get_alerts(al, ids, 5) == 1 && al[0].type == RFW_AL_EVIL_TWIN && al[0].severity == RFW_SEV_HIGH);

    /* a deauthentication flood becomes a second alert */
    rfw_deauth_msg_t d = {.bssid = {2, 0, 0, 0, 0, 1}, .target_id = 7, .channel = 6};
    for (int i = 0; i < 25; i++, s_us += 100000) app_on_deauth(&d);
    CHECK(app_get_alerts(al, ids, 5) == 2);

    app_ack_alert(ids[0]);
    app_ack_alert(ids[1]);
    s_us += 120000000;                                        /* both causes quiet for two minutes */
    app_tick();
    app_get_status(&st);
    CHECK(st.open_alerts == 0 && closed_logs == 2);

    app_untrust(real.bssid);
    app_on_ap(&copy);
    app_get_status(&st);
    CHECK(st.trusted_count == 0 && st.open_alerts == 0);

    /* interference: quiet baseline, then a sustained rise */
    app_set_presence(true, true, true, true);
    for (int i = 0; i < 100; i++, s_us += 50000) app_on_rf(APP_BAND_915, -102, false);
    for (int i = 0; i < 160; i++, s_us += 50000) app_on_rf(APP_BAND_915, -55, false);
    app_get_status(&st);
    CHECK(st.open_alerts == 1 && st.rf915.interference && !st.rf433.interference);

    printf("engine: %d failures\n", failures);
    return failures != 0;
}
