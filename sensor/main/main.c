/*
 * rf-warden Wi-Fi sensor: Seeed XIAO ESP32-C6 (the proposal's fallback sensor until the XIAO C5 arrives).
 *
 * Receive only. It never calls a Wi-Fi transmit function (NFR-1) and asks the radio for management frames only,
 * so data frames and their content never reach the firmware (BR-2). Client addresses are replaced by a keyed
 * hash before anything leaves this board (NFR-3).
 *
 * Wiring to the controller: D5/GPIO23 (TX) -> S3 GPIO47, D4/GPIO22 (RX) <- S3 GPIO21, GND - GND.
 */
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "nvs_flash.h"
#include "rfw_80211.h"
#include "rfw_detect.h"
#include "rfw_link.h"

static const char *TAG = "sensor";

#define LINK_UART       UART_NUM_1
#define LINK_TX_PIN     23
#define LINK_RX_PIN     22
#define RF_ENABLE_PIN   3       /* XIAO C6 antenna switch: low enables it */
#define RF_SELECT_PIN   14      /* low = on-board ceramic antenna, high = u.FL */
#define USE_EXTERNAL_ANTENNA 0

#define MAX_APS         48

typedef struct {
    bool         used, dirty;
    uint32_t     last_seen;
    rfw_ap_msg_t msg;
} ap_t;

typedef struct {
    rfw_frame_t frame;
    int8_t      rssi;
    uint8_t     channel;
} event_t;

static ap_t              s_ap[MAX_APS];
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;   /* AP table and scheduler */
static rfw_sched_t       s_sched;
static QueueHandle_t     s_events;
static uint8_t           s_id_key[32];
static volatile bool     s_have_config;
static volatile bool     s_scanning = true;
static volatile uint8_t  s_channel = 1;
static volatile uint32_t s_mgmt, s_dropped;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void send_msg(uint8_t type, const void *payload, uint16_t len)
{
    uint8_t out[RFW_LINK_MAX_PAYLOAD + RFW_LINK_OVERHEAD];
    size_t n = rfw_link_build(out, type, payload, len);
    uart_write_bytes(LINK_UART, out, n);      /* one call per message, so tasks cannot interleave */
}

static uint64_t keyed_id(const void *data, size_t len)
{
    uint8_t mac[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), s_id_key, sizeof(s_id_key), data, len, mac);
    uint64_t v;
    memcpy(&v, mac, sizeof(v));
    return v;
}

/* ------------------------------------------------------------------ capture (Wi-Fi task: keep it short) */
static void upsert_ap(const rfw_frame_t *f, int8_t rssi, uint8_t channel)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_mux);
    int idx = -1, spare = 0;
    for (int i = 0; i < MAX_APS; i++) {
        if (s_ap[i].used && memcmp(s_ap[i].msg.bssid, f->addr3, 6) == 0) { idx = i; break; }
        if (!s_ap[i].used) { if (s_ap[spare].used) spare = i; }
        else if (s_ap[spare].used && now - s_ap[i].last_seen > now - s_ap[spare].last_seen) spare = i;
    }
    ap_t *a = &s_ap[idx >= 0 ? idx : spare];
    if (idx < 0) {
        memset(a, 0, sizeof(*a));
        a->used = true;
        memcpy(a->msg.bssid, f->addr3, 6);
    }
    if (f->ssid_len) {                                  /* never replace a real name with "hidden" */
        a->msg.ssid_len = f->ssid_len;
        memcpy(a->msg.ssid, f->ssid, sizeof(a->msg.ssid));
    }
    a->msg.channel = f->ds_channel ? f->ds_channel : channel;
    a->msg.rssi = rssi;
    a->msg.sec = f->sec;
    a->msg.akm = f->akm;
    a->msg.cipher = f->cipher;
    a->msg.pmf = f->pmf;
    a->last_seen = now;
    a->dirty = true;
    portEXIT_CRITICAL(&s_mux);
}

static void sniffer_cb(void *buf, wifi_promiscuous_pkt_type_t type)
{
    const wifi_promiscuous_pkt_t *pkt = buf;
    if (type != WIFI_PKT_MGMT || pkt->rx_ctrl.rx_state != 0 || pkt->rx_ctrl.sig_len <= 4) return;
    s_mgmt++;

    event_t e;
    if (!rfw_parse_mgmt(pkt->payload, pkt->rx_ctrl.sig_len - 4, &e.frame)) return;
    e.rssi = (int8_t)pkt->rx_ctrl.rssi;
    e.channel = (uint8_t)pkt->rx_ctrl.channel;

    if (e.frame.kind == RFW_FRAME_BEACON || e.frame.kind == RFW_FRAME_PROBE_RESP) {
        upsert_ap(&e.frame, e.rssi, e.channel);
        return;
    }
    if (e.frame.kind == RFW_FRAME_DEAUTH || e.frame.kind == RFW_FRAME_DISASSOC) {
        portENTER_CRITICAL(&s_mux);
        rfw_sched_deauth(&s_sched, e.channel, now_ms());
        portEXIT_CRITICAL(&s_mux);
    }
    if (xQueueSend(s_events, &e, 0) != pdTRUE) s_dropped++;
}

/* Hashes identifiers outside the Wi-Fi task and forwards deauth and probe events. */
static void event_task(void *arg)
{
    event_t e;
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    for (;;) {
        xQueueReceive(s_events, &e, portMAX_DELAY);
        if (!s_have_config) continue;                   /* no key yet: send nothing about clients */
        const rfw_frame_t *f = &e.frame;
        if (f->kind == RFW_FRAME_PROBE_REQ) {
            rfw_probe_msg_t m = {
                .client_id = keyed_id(f->addr2, 6),
                .name_id = f->ssid_len ? keyed_id(f->ssid, f->ssid_len) : 0,
                .channel = e.channel,
                .rssi = e.rssi,
                .randomised = (f->addr2[0] & 0x02) != 0,
            };
            send_msg(RFW_MSG_PROBE, &m, sizeof(m));
        } else {
            rfw_deauth_msg_t m = {
                .target_id = keyed_id(f->addr1, 6),
                .source_id = keyed_id(f->addr2, 6),
                .channel = e.channel,
                .rssi = e.rssi,
                .reason = f->reason,
            };
            memcpy(m.bssid, f->addr3, 6);
            if (memcmp(f->addr1, broadcast, 6) == 0) m.flags |= RFW_DEAUTH_TO_BROADCAST;
            if (memcmp(f->addr2, f->addr3, 6) == 0) m.flags |= RFW_DEAUTH_FROM_AP;
            if (f->kind == RFW_FRAME_DISASSOC) m.flags |= RFW_DEAUTH_IS_DISASSOC;
            send_msg(RFW_MSG_DEAUTH, &m, sizeof(m));
        }
    }
}

/* ------------------------------------------------------------------ channel schedule */
static void hop_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(RFW_DWELL_MS));
        if (!s_scanning) continue;
        portENTER_CRITICAL(&s_mux);
        uint8_t ch = rfw_sched_next(&s_sched, now_ms());
        portEXIT_CRITICAL(&s_mux);
        if (ch != s_channel && esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE) == ESP_OK) s_channel = ch;
    }
}

/* ------------------------------------------------------------------ link */
static void handle_command(const rfw_parser_t *p)
{
    if (p->type == RFW_CMD_HELLO) {
        rfw_hello_t h = {.version = RFW_LINK_VERSION, .has_config = s_have_config};
        send_msg(RFW_MSG_HELLO, &h, sizeof(h));
    } else if (p->type == RFW_CMD_CONFIG && p->len == sizeof(rfw_config_msg_t)) {
        rfw_config_msg_t c;
        memcpy(&c, p->buf, sizeof(c));
        portENTER_CRITICAL(&s_mux);
        s_sched.trusted_mask = c.trusted_channel_mask;
        portEXIT_CRITICAL(&s_mux);
        if (!s_have_config || memcmp(s_id_key, c.id_key, sizeof(s_id_key)) != 0) {
            s_have_config = false;
            memcpy(s_id_key, c.id_key, sizeof(s_id_key));
        }
        s_scanning = c.scanning != 0;
        s_have_config = true;
    }
}

static void send_updates(void)
{
    for (int i = 0; i < MAX_APS; i++) {
        rfw_ap_msg_t m;
        bool send = false;
        portENTER_CRITICAL(&s_mux);
        if (s_ap[i].used && s_ap[i].dirty) {
            m = s_ap[i].msg;
            s_ap[i].dirty = false;
            send = true;
        }
        portEXIT_CRITICAL(&s_mux);
        if (send) send_msg(RFW_MSG_AP, &m, sizeof(m));
    }
}

static void link_task(void *arg)
{
    static rfw_parser_t parser;
    uint8_t chunk[64];
    uint32_t last_stats = 0, last_ap = 0;
    for (;;) {
        int n = uart_read_bytes(LINK_UART, chunk, sizeof(chunk), pdMS_TO_TICKS(20));
        for (int i = 0; i < n; i++)
            if (rfw_link_feed(&parser, chunk[i])) handle_command(&parser);

        uint32_t now = now_ms();
        if (now - last_ap >= 500) { last_ap = now; send_updates(); }
        if (now - last_stats >= 500) {
            last_stats = now;
            rfw_stats_t s = {.uptime_ms = now, .mgmt_frames = s_mgmt, .dropped = s_dropped,
                             .channel = s_channel, .has_config = s_have_config};
            send_msg(RFW_MSG_STATS, &s, sizeof(s));
        }
    }
}

void app_main(void)
{
    gpio_reset_pin(RF_ENABLE_PIN);
    gpio_set_direction(RF_ENABLE_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(RF_ENABLE_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_reset_pin(RF_SELECT_PIN);
    gpio_set_direction(RF_SELECT_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(RF_SELECT_PIN, USE_EXTERNAL_ANTENNA);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    uart_config_t uc = {.baud_rate = RFW_LINK_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                        .source_clk = UART_SCLK_DEFAULT};
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, 1024, 8192, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &uc));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, LINK_TX_PIN, LINK_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    rfw_sched_init(&s_sched);
    s_events = xQueueCreate(64, sizeof(event_t));
    configASSERT(s_events);

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());
    wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(sniffer_cb));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
    ESP_ERROR_CHECK(esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE));

    xTaskCreate(event_task, "events", 4096, NULL, 4, NULL);
    xTaskCreate(hop_task, "hop", 3072, NULL, 5, NULL);
    xTaskCreate(link_task, "link", 4096, NULL, 3, NULL);
    ESP_LOGI(TAG, "listening; link on GPIO%d/GPIO%d", LINK_TX_PIN, LINK_RX_PIN);
}
