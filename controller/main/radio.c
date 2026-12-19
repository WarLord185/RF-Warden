/*
 * One task does both sampling and LoRa sending, so the two can never overlap: samples are simply not taken while
 * our own transmitter is on (proposal Table 19).
 */
#include "radio.h"
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "board.h"
#include "cc1101.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "store.h"
#include "sx1262.h"

#define SWEEP_PERIOD_MS 2000
#define SAMPLE_MS       50
#define SETTLE_MS       2

typedef struct {
    cc1101_t cc;
    uint32_t rest_hz, lo_hz, hi_hz, step_hz;
} band_t;

static const char *TAG = "radio";
static band_t s_band[2] = {
    [APP_BAND_433] = {.rest_hz = 433920000, .lo_hz = 433100000, .hi_hz = 434700000, .step_hz = 200000},
    [APP_BAND_915] = {.rest_hz = 915000000, .lo_hz = 902200000, .hi_hz = 927800000, .step_hz = 400000},
};
static QueueHandle_t s_alerts;
static bool s_lora_ok;

static int cmp_float(const void *a, const void *b)
{
    float d = *(const float *)a - *(const float *)b;
    return (d > 0) - (d < 0);
}

/* Upper quartile of the band, so a few busy frequencies do not count but a wide rise does. */
static float sweep(band_t *b)
{
    static float level[80];
    int n = 0;
    for (uint32_t f = b->lo_hz; f <= b->hi_hz && n < 80; f += b->step_hz) {
        cc1101_listen(&b->cc, f);
        vTaskDelay(pdMS_TO_TICKS(SETTLE_MS) + 1);
        level[n++] = cc1101_rssi_dbm(&b->cc);
    }
    cc1101_listen(&b->cc, b->rest_hz);
    vTaskDelay(pdMS_TO_TICKS(SETTLE_MS) + 1);
    qsort(level, n, sizeof(level[0]), cmp_float);
    return level[n * 3 / 4];
}

/* Payload: version | boot (4) | counter (4) | AES-256-GCM of 10 bytes | tag (16). No identifiers (BR-12). */
static void relay(const rfw_alert_t *a)
{
    static uint32_t counter;
    uint8_t pkt[1 + 4 + 4 + 10 + 16] = {1}, plain[10], nonce[12] = {'L', 'O', 'R', 'A'};
    uint32_t boot = store_boot_count(), up = app_now_ms() / 1000;
    counter++;
    memcpy(pkt + 1, &boot, 4);
    memcpy(pkt + 5, &counter, 4);
    memcpy(nonce + 4, pkt + 1, 8);
    plain[0] = a->type;
    plain[1] = a->severity;
    plain[2] = a->bands;
    plain[3] = a->channel;
    uint16_t count = a->count > 0xFFFF ? 0xFFFF : (uint16_t)a->count;
    memcpy(plain + 4, &count, 2);
    memcpy(plain + 6, &up, 4);
    if (!store_seal(store_lora_key(), nonce, pkt, 9, plain, sizeof(plain), pkt + 9, pkt + 19)) return;
    if (!sx1262_send(pkt, sizeof(pkt))) ESP_LOGW(TAG, "LoRa send failed");
}

static void radio_task(void *arg)
{
    TickType_t last_sweep = xTaskGetTickCount();
    for (int i = 0; i < 2; i++)
        if (s_band[i].cc.present) cc1101_listen(&s_band[i].cc, s_band[i].rest_hz);
    vTaskDelay(pdMS_TO_TICKS(20));
    for (;;) {
        rfw_alert_t a;
        if (xQueueReceive(s_alerts, &a, pdMS_TO_TICKS(SAMPLE_MS)) == pdTRUE) {
            if (s_lora_ok && LORA_TX_ENABLED) {
                relay(&a);
                vTaskDelay(pdMS_TO_TICKS(100));       /* let the receivers recover */
            }
            continue;
        }
        bool do_sweep = xTaskGetTickCount() - last_sweep >= pdMS_TO_TICKS(SWEEP_PERIOD_MS);
        if (do_sweep) last_sweep = xTaskGetTickCount();
        for (int i = 0; i < 2; i++) {
            if (!s_band[i].cc.present) continue;
            app_on_rf(i, cc1101_rssi_dbm(&s_band[i].cc), false);
            if (do_sweep) app_on_rf(i, sweep(&s_band[i]), true);
        }
    }
}

void radio_start(bool *lora_ok, bool *cc433_ok, bool *cc915_ok)
{
    const int cs[] = {PIN_CC433_CS, PIN_CC915_CS, PIN_LORA_CS};
    for (int i = 0; i < 3; i++) {                     /* every chip deselected before the bus starts */
        gpio_reset_pin(cs[i]);
        gpio_set_direction(cs[i], GPIO_MODE_OUTPUT);
        gpio_set_level(cs[i], 1);
    }
    spi_bus_config_t bus = {.sclk_io_num = PIN_RF_SCK, .mosi_io_num = PIN_RF_MOSI, .miso_io_num = PIN_RF_MISO,
                            .quadwp_io_num = -1, .quadhd_io_num = -1};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    *cc433_ok = cc1101_init(&s_band[APP_BAND_433].cc, SPI3_HOST, PIN_CC433_CS);
    *cc915_ok = cc1101_init(&s_band[APP_BAND_915].cc, SPI3_HOST, PIN_CC915_CS);
    s_lora_ok = *lora_ok = sx1262_init(SPI3_HOST);
    s_alerts = xQueueCreate(8, sizeof(rfw_alert_t));
    configASSERT(s_alerts);
}

void radio_run(void) { xTaskCreate(radio_task, "radio", 6144, NULL, 3, NULL); }

void radio_send_alert(const rfw_alert_t *a)
{
    if (s_alerts) xQueueSend(s_alerts, a, 0);
}
