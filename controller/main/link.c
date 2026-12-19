#include "link.h"
#include <string.h>
#include "app.h"
#include "board.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "rfw_link.h"
#include "store.h"

#define LINK_UART       UART_NUM_1
#define LINK_TIMEOUT_MS 3000

static volatile bool s_need_config = true;

void link_config_changed(void) { s_need_config = true; }

static void send_msg(uint8_t type, const void *payload, uint16_t len)
{
    uint8_t out[RFW_LINK_MAX_PAYLOAD + RFW_LINK_OVERHEAD];
    size_t n = rfw_link_build(out, type, payload, len);
    uart_write_bytes(LINK_UART, out, n);
}

static void send_config(void)
{
    rfw_config_msg_t c = {.trusted_channel_mask = app_trusted_channels(), .scanning = 1};
    memcpy(c.id_key, store_id_key(), sizeof(c.id_key));
    send_msg(RFW_CMD_CONFIG, &c, sizeof(c));
}

#define UNPACK(type, var) type var; if (p->len != sizeof(var)) break; memcpy(&var, p->buf, sizeof(var))

static void dispatch(const rfw_parser_t *p)
{
    switch (p->type) {
    case RFW_MSG_HELLO: s_need_config = true; break;
    case RFW_MSG_STATS: {
        UNPACK(rfw_stats_t, s);
        if (!s.has_config) s_need_config = true;    /* it restarted */
        app_on_sensor_stats(&s);
        break;
    }
    case RFW_MSG_AP:     { UNPACK(rfw_ap_msg_t, m);     app_on_ap(&m);     break; }
    case RFW_MSG_DEAUTH: { UNPACK(rfw_deauth_msg_t, m); app_on_deauth(&m); break; }
    case RFW_MSG_PROBE:  { UNPACK(rfw_probe_msg_t, m);  app_on_probe(&m);  break; }
    default: break;
    }
}

static void link_task(void *arg)
{
    static rfw_parser_t parser;
    uint8_t chunk[256];
    uint32_t last_rx = 0, last_hello = 0;
    bool heard = false;
    for (;;) {
        int n = uart_read_bytes(LINK_UART, chunk, sizeof(chunk), pdMS_TO_TICKS(10));
        for (int i = 0; i < n; i++) {
            if (!rfw_link_feed(&parser, chunk[i])) continue;
            last_rx = app_now_ms();
            heard = true;
            dispatch(&parser);
        }
        uint32_t now = app_now_ms();
        bool up = heard && now - last_rx < LINK_TIMEOUT_MS;
        app_set_link(up);
        if (up && s_need_config) {
            s_need_config = false;
            send_config();
        }
        if (!up && now - last_hello >= 1000) {
            last_hello = now;
            s_need_config = true;
            send_msg(RFW_CMD_HELLO, NULL, 0);
        }
    }
}

void link_start(void)
{
    uart_config_t uc = {.baud_rate = RFW_LINK_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                        .source_clk = UART_SCLK_DEFAULT};
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, 16 * 1024, 1024, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &uc));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, PIN_LINK_TX, PIN_LINK_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    xTaskCreate(link_task, "link", 5120, NULL, 4, NULL);
}
