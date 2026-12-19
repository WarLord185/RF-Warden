/*
 * Touch screen. Large targets and no gestures, because resistive touch (proposal section 4.6).
 * There are no accounts yet: anyone holding the device can acknowledge and trust. Login comes with the dashboard.
 */
#include "ui.h"
#include <math.h>
#include <string.h>
#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd.h"
#include "link.h"
#include "store.h"
#include "touch.h"

#define WHITE  RGB(255, 255, 255)
#define BLACK  RGB(0, 0, 0)
#define GREY   RGB(150, 150, 150)
#define DARK   RGB(40, 40, 48)
#define BLUE   RGB(20, 70, 160)
#define GREEN  RGB(60, 200, 90)
#define YELLOW RGB(240, 200, 40)
#define RED    RGB(230, 60, 50)

#define ROWS      5
#define LIST_APS  40
#define RESET_MS  10000

enum { TAB_STATUS, TAB_ALERTS, TAB_WIFI, TAB_RF, TABS };
static const char *const TAB_NAME[TABS] = {"STATUS", "ALERTS", "WIFI", "RF"};

static int      s_tab, s_page;
static bool     s_detail;                 /* WIFI tab: one access point open */
static uint8_t  s_bssid[6];
static uint32_t s_row_alert[ROWS];
static int      s_alert_rows;
static uint8_t  s_row_bssid[ROWS][6];
static int      s_ap_rows;
static app_ap_t s_aps[LIST_APS];

static void clear_content(void) { lcd_fill(0, 20, LCD_W, 180, BLACK); }

static void button(int x, int y, int w, int h, uint16_t colour, const char *label)
{
    lcd_fill(x, y, w, h, colour);
    lcd_printf(x + (w - (int)strlen(label) * 8) / 2, y + (h - 16) / 2, 0, 1, WHITE, colour, "%s", label);
}

static void draw_frame(void)
{
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    for (int i = 0; i < TABS; i++) button(i * 80, 202, 78, 38, i == s_tab ? BLUE : DARK, TAB_NAME[i]);
}

static void draw_header(const app_status_t *s)
{
    if (s->link_up)
        lcd_printf(0, 0, 40, 1, WHITE, BLUE, " rf-warden  Wi-Fi ch %2u  APs %2d  New %d", s->sensor_channel,
                   s->ap_count, s->new_alerts);
    else
        lcd_printf(0, 0, 40, 1, BLACK, YELLOW, " rf-warden  NO WI-FI SENSOR");
}

static void draw_status(const app_status_t *s)
{
    /* Never say "all clear" while blind on Wi-Fi. */
    if (s->open_alerts)
        lcd_printf(40, 30, 10, 3, WHITE, RED, "%d ALERT%s", s->open_alerts, s->open_alerts == 1 ? "" : "S");
    else if (!s->link_up)
        lcd_printf(40, 30, 10, 3, BLACK, YELLOW, "WIFI BLIND");
    else
        lcd_printf(40, 30, 10, 3, BLACK, GREEN, "NO ALERTS");
    lcd_printf(8, 90, 38, 1, WHITE, BLACK, "Wi-Fi sensor  %s  drops %lu", s->link_up ? "OK" : "MISSING",
               (unsigned long)s->sensor_dropped);
    lcd_printf(8, 108, 38, 1, WHITE, BLACK, "Sub-GHz       433 %s  915 %s", s->rf433.present ? "OK" : "--",
               s->rf915.present ? "OK" : "--");
    lcd_printf(8, 126, 38, 1, WHITE, BLACK, "LoRa          %s", !s->lora_ok ? "MISSING" :
               LORA_TX_ENABLED ? "OK" : "found, TX disabled");
    lcd_printf(8, 144, 38, 1, WHITE, BLACK, "SD log        %s", s->sd_ok ? "recording" : "NO CARD");
    lcd_printf(8, 162, 38, 1, s->trusted_count ? WHITE : YELLOW, BLACK, "Trusted nets  %d%s", s->trusted_count,
               s->trusted_count ? "" : " (add in WIFI)");
    lcd_printf(8, 180, 38, 1, GREY, BLACK, "Probes %lu  Suppressed %lu", (unsigned long)s->probes,
               (unsigned long)s->suppressed);
}

static uint16_t severity_colour(uint8_t sev)
{
    return sev >= RFW_SEV_HIGH ? RED : sev == RFW_SEV_MEDIUM ? YELLOW : GREY;
}

static void draw_alerts(void)
{
    static rfw_alert_t a[ROWS];
    static const char *const SEV[] = {"?", "LOW", "MEDIUM", "HIGH", "CRITICAL"};
    static const char *const STATE[] = {"tap to ack", "acked", "closed"};
    s_alert_rows = app_get_alerts(a, s_row_alert, ROWS);
    if (!s_alert_rows) lcd_printf(8, 30, 38, 1, GREY, BLACK, "Nothing recorded since start-up");
    for (int i = 0; i < s_alert_rows; i++) {
        int y = 22 + i * 36;
        lcd_fill(0, y, 6, 33, a[i].state == RFW_STATE_CLOSED ? GREY : severity_colour(a[i].severity));
        lcd_printf(10, y, 38, 1, a[i].state == RFW_STATE_NEW ? WHITE : GREY, BLACK, "%s", a[i].text);
        lcd_printf(10, y + 17, 38, 1, GREY, BLACK, "%-8s x%lu %lus ago  %s", SEV[a[i].severity <= 4 ? a[i].severity : 0],
                   (unsigned long)a[i].count, (unsigned long)((app_now_ms() - a[i].last_ms) / 1000),
                   STATE[a[i].state <= 2 ? a[i].state : 0]);
    }
}

static const char *const SEC_NAME[] = {"OPEN", "WEP", "WPA", "WPA2", "WPA3"};

static void ssid_text(const rfw_ap_msg_t *m, char out[33])
{
    memset(out, 0, 33);
    if (!m->ssid_len) { strcpy(out, "<hidden>"); return; }
    for (int i = 0; i < m->ssid_len && i < 32; i++)
        out[i] = (m->ssid[i] >= 32 && m->ssid[i] <= 126) ? m->ssid[i] : '?';
}

static void draw_wifi(void)
{
    int n = app_get_aps(s_aps, LIST_APS);
    char name[33];
    if (s_detail) {
        for (int i = 0; i < n; i++) {
            const rfw_ap_msg_t *m = &s_aps[i].msg;
            if (memcmp(m->bssid, s_bssid, 6) != 0) continue;
            ssid_text(m, name);
            lcd_printf(8, 28, 38, 1, WHITE, BLACK, "%s", name);
            lcd_printf(8, 46, 38, 1, WHITE, BLACK, "%02X:%02X:%02X:%02X:%02X:%02X", m->bssid[0], m->bssid[1],
                       m->bssid[2], m->bssid[3], m->bssid[4], m->bssid[5]);
            lcd_printf(8, 64, 38, 1, WHITE, BLACK, "Channel %u   %d dBm", m->channel, m->rssi);
            lcd_printf(8, 82, 38, 1, WHITE, BLACK, "Security %s   PMF %s", SEC_NAME[m->sec <= 4 ? m->sec : 0],
                       m->pmf == 2 ? "required" : m->pmf == 1 ? "capable" : "no");
            lcd_printf(8, 100, 38, 1, s_aps[i].trusted ? GREEN : GREY, BLACK, "%s",
                       s_aps[i].trusted ? "On the trusted list" : "Not on the trusted list");
            lcd_printf(8, 118, 38, 1, GREY, BLACK, "Trust only networks you have verified");
            button(8, 148, 150, 46, s_aps[i].trusted ? RED : GREEN, s_aps[i].trusted ? "UNTRUST" : "TRUST");
            button(166, 148, 146, 46, DARK, "BACK");
            return;
        }
        lcd_printf(8, 28, 38, 1, GREY, BLACK, "Out of range now");
        button(166, 148, 146, 46, DARK, "BACK");
        return;
    }
    if (s_page * ROWS >= n) s_page = 0;
    s_ap_rows = 0;
    for (int r = 0; r < ROWS; r++) {
        int i = s_page * ROWS + r, y = 22 + r * 28;
        if (i >= n) { lcd_fill(0, y, LCD_W, 26, BLACK); continue; }
        const rfw_ap_msg_t *m = &s_aps[i].msg;
        ssid_text(m, name);
        memcpy(s_row_bssid[r], m->bssid, 6);
        s_ap_rows = r + 1;
        lcd_printf(4, y + 5, 39, 1, s_aps[i].trusted ? GREEN : WHITE, BLACK, "%-22.22s %2u %-4s %4d", name,
                   m->channel, SEC_NAME[m->sec <= 4 ? m->sec : 0], m->rssi);
    }
    lcd_printf(8, 174, 24, 1, GREY, BLACK, "Page %d of %d  (tap row)", s_page + 1, n ? (n + ROWS - 1) / ROWS : 1);
    button(216, 166, 100, 32, DARK, "NEXT");
}

static void draw_band(int y, const char *title, const app_rf_t *rf)
{
    if (!rf->present) {
        lcd_printf(8, y, 38, 1, GREY, BLACK, "%s: no receiver", title);
        return;
    }
    lcd_printf(8, y, 38, 1, rf->interference ? RED : WHITE, BLACK, "%s: %s", title,
               rf->interference ? "INTERFERENCE" : "normal");
    int level = isnan(rf->level) ? -120 : (int)rf->level;
    lcd_printf(8, y + 18, 38, 1, WHITE, BLACK, "now %4d  usual %4d  limit %4d", level, (int)rf->baseline,
               (int)rf->threshold);
    lcd_printf(8, y + 36, 38, 1, GREY, BLACK, "whole band (upper quartile) %4d",
               isnan(rf->sweep) ? -120 : (int)rf->sweep);
    int w = (level + 120) * 3;
    if (w < 0) w = 0;
    if (w > 300) w = 300;
    lcd_fill(8, y + 56, w, 8, rf->interference ? RED : GREEN);
    lcd_fill(8 + w, y + 56, 300 - w, 8, DARK);
}

static void draw(const app_status_t *s)
{
    draw_header(s);
    if (s_tab == TAB_STATUS) draw_status(s);
    else if (s_tab == TAB_ALERTS) draw_alerts();
    else if (s_tab == TAB_WIFI) draw_wifi();
    else {
        draw_band(26, "433 MHz", &s->rf433);
        draw_band(112, "902-928 MHz", &s->rf915);
    }
}

static void tap(int x, int y)
{
    if (y >= 196) {
        int t = x / 80;
        s_tab = t < 0 ? 0 : t >= TABS ? TABS - 1 : t;
        s_detail = false;
        s_page = 0;
        draw_frame();
        return;
    }
    if (s_tab == TAB_ALERTS && y >= 22) {
        int r = (y - 22) / 36;
        if (r < s_alert_rows) app_ack_alert(s_row_alert[r]);
        clear_content();
    } else if (s_tab == TAB_WIFI && !s_detail) {
        if (y >= 164 && x >= 200) {
            s_page++;
            clear_content();
        } else if (y >= 22 && y < 22 + ROWS * 28 && (y - 22) / 28 < s_ap_rows) {
            memcpy(s_bssid, s_row_bssid[(y - 22) / 28], 6);
            s_detail = true;
            clear_content();
        }
    } else if (s_tab == TAB_WIFI && y >= 148) {
        if (x >= 166) {
            s_detail = false;
        } else {
            int n = app_get_aps(s_aps, LIST_APS);
            for (int i = 0; i < n; i++) {
                if (memcmp(s_aps[i].msg.bssid, s_bssid, 6) != 0) continue;
                if (s_aps[i].trusted) app_untrust(s_bssid);
                else app_trust(s_bssid);
                link_config_changed();
                break;
            }
        }
        clear_content();
    }
}

/* FR-11: hold the button for 10 s, then confirm on screen. */
static void check_reset_button(const touch_cal_t *cal)
{
    static uint32_t since;
    if (gpio_get_level(PIN_RESET_BUTTON)) { since = 0; return; }
    if (!since) since = app_now_ms();
    if (app_now_ms() - since < RESET_MS) return;
    since = 0;
    lcd_backlight(1);
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_printf(16, 50, 36, 1, WHITE, BLACK, "Erase keys, logs and settings?");
    button(20, 120, 130, 60, RED, "ERASE");
    button(170, 120, 130, 60, DARK, "CANCEL");
    for (int i = 0; i < 500; i++) {                       /* 10 s to decide */
        vTaskDelay(pdMS_TO_TICKS(20));
        int x, y;
        if (!touch_point(cal, &x, &y) || y < 110) continue;
        if (x < 160) store_factory_reset();
        break;
    }
    draw_frame();
}

void ui_run(void)
{
    gpio_set_direction(PIN_RESET_BUTTON, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_RESET_BUTTON, GPIO_PULLUP_ONLY);

    touch_cal_t cal = {.swap = 1, .u1 = 500, .u2 = 3600, .v1 = 500, .v3 = 3600};   /* rough, until calibrated */
    if (!store_load_touch(&cal)) {
        touch_cal_t fresh;
        if (touch_calibrate(&fresh)) {
            cal = fresh;
            store_save_touch(&cal);
        }
    }
    draw_frame();

    bool down = false, awake = true;
    uint32_t last_touch = app_now_ms(), last_draw = 0, generation = app_alert_generation();
    for (;;) {
        int x = 0, y = 0;
        bool pressed = touch_point(&cal, &x, &y);
        uint32_t now = app_now_ms();
        bool redraw = false;

        if (app_alert_generation() != generation) {       /* a new alert wakes the screen */
            generation = app_alert_generation();
            last_touch = now;
            redraw = true;
        }
        if (pressed) last_touch = now;
        bool want_awake = now - last_touch < SCREEN_OFF_MS;
        if (want_awake != awake) {
            awake = want_awake;
            lcd_backlight(awake);
            if (awake && pressed) down = true;            /* the waking touch does nothing else */
        }
        if (pressed && !down && awake) {
            tap(x, y);
            redraw = true;
        }
        down = pressed;

        app_tick();
        check_reset_button(&cal);
        if (awake && (redraw || now - last_draw >= 500)) {
            last_draw = now;
            app_status_t s;
            app_get_status(&s);
            draw(&s);
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
