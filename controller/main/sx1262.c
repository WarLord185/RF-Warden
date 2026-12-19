#include "sx1262.h"
#include <string.h>
#include "board.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static spi_device_handle_t s_dev;

static bool wait_ready(void)
{
    for (int i = 0; i < 100; i++) {
        if (!gpio_get_level(PIN_LORA_BUSY)) return true;
        vTaskDelay(1);
    }
    return false;
}

static void xfer(const uint8_t *tx, uint8_t *rx, size_t n)
{
    wait_ready();
    spi_transaction_t t = {.length = n * 8, .tx_buffer = tx, .rx_buffer = rx};
    ESP_ERROR_CHECK(spi_device_polling_transmit(s_dev, &t));
}

#define CMD(...) do { const uint8_t c_[] = {__VA_ARGS__}; xfer(c_, NULL, sizeof(c_)); } while (0)

static uint8_t read_reg(uint16_t addr)
{
    uint8_t tx[5] = {0x1D, (uint8_t)(addr >> 8), (uint8_t)addr, 0, 0}, rx[5] = {0};
    xfer(tx, rx, 5);
    return rx[4];
}

static void rf_switch(bool sending)
{
    gpio_set_level(PIN_LORA_RXEN, sending ? LORA_RXEN_ON_TX : !LORA_RXEN_ON_TX);
    gpio_set_level(PIN_LORA_TXEN, sending ? !LORA_RXEN_ON_TX : LORA_RXEN_ON_TX);
}

bool sx1262_init(spi_host_device_t host)
{
    const int outputs[] = {PIN_LORA_RST, PIN_LORA_RXEN, PIN_LORA_TXEN};
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(outputs[i]);
        gpio_set_direction(outputs[i], GPIO_MODE_OUTPUT);
    }
    gpio_set_direction(PIN_LORA_BUSY, GPIO_MODE_INPUT);
    gpio_set_direction(PIN_LORA_DIO1, GPIO_MODE_INPUT);
    rf_switch(false);

    spi_device_interface_config_t dc = {.clock_speed_hz = 8000000, .mode = 0, .spics_io_num = PIN_LORA_CS,
                                        .queue_size = 1};
    ESP_ERROR_CHECK(spi_bus_add_device(host, &dc, &s_dev));

    gpio_set_level(PIN_LORA_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(PIN_LORA_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    if (!wait_ready()) return false;
    /* reset value of the LoRa sync word proves something is really answering */
    if (read_reg(0x0740) != 0x14 || read_reg(0x0741) != 0x24) return false;

    CMD(0x80, 0x00);                            /* standby on the internal RC oscillator */
    CMD(0x97, 0x02, 0x00, 0x01, 0x40);          /* DIO3 powers the 1.8 V TCXO, 5 ms start-up */
    CMD(0x07, 0x00, 0x00);                      /* clear the error left by starting without it */
    CMD(0x89, 0x7F);                            /* calibrate everything */
    vTaskDelay(pdMS_TO_TICKS(10));
    CMD(0x98, 0xE1, 0xE9);                      /* image calibration, 902-928 MHz */
    CMD(0x96, 0x01);                            /* DC-DC regulator */
    CMD(0x8A, 0x01);                            /* LoRa */
    uint32_t f = (uint32_t)(((uint64_t)LORA_FREQ_HZ << 25) / 32000000ULL);
    CMD(0x86, (uint8_t)(f >> 24), (uint8_t)(f >> 16), (uint8_t)(f >> 8), (uint8_t)f);
    CMD(0x95, 0x04, 0x07, 0x00, 0x01);          /* SX1262 power amplifier */
    CMD(0x8E, (uint8_t)(LORA_POWER_DBM > 20 ? 20 : LORA_POWER_DBM), 0x04);
    uint8_t clamp = read_reg(0x08D8) | 0x1E;    /* datasheet 15.2: PA clamping workaround */
    CMD(0x0D, 0x08, 0xD8, clamp);
    CMD(0x8F, 0x00, 0x00);
    CMD(0x8B, 0x09, 0x04, 0x01, 0x00);          /* SF9, 125 kHz, CR 4/5 */
    CMD(0x08, 0x02, 0x01, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00);   /* TxDone and timeout on DIO1 */
    return true;
}

bool sx1262_send(const uint8_t *data, uint8_t len)
{
    uint8_t buf[2 + 64] = {0x0E, 0x00};
    if (len > 64) return false;
    memcpy(buf + 2, data, len);
    xfer(buf, NULL, 2u + len);
    CMD(0x8C, 0x00, 0x08, 0x00, len, 0x01, 0x00);    /* 8 preamble, explicit header, CRC on */
    CMD(0x02, 0xFF, 0xFF);
    rf_switch(true);
    CMD(0x83, 0x02, 0xEE, 0x00);                     /* send; chip gives up after 3 s */
    bool done = false;
    for (int i = 0; i < 320 && !done; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        done = gpio_get_level(PIN_LORA_DIO1);
    }
    uint8_t q[4] = {0x12, 0, 0, 0}, r[4] = {0};
    xfer(q, r, 4);
    CMD(0x02, 0xFF, 0xFF);
    rf_switch(false);
    return done && (r[3] & 0x01);                    /* TxDone */
}
