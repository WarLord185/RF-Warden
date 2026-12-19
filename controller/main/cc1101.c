#include "cc1101.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SRES 0x30
#define SRX  0x34
#define SIDLE 0x36
#define REG_FREQ2   0x0D
#define REG_VERSION 0x31    /* status registers need the burst bit */
#define REG_RSSI    0x34

static void xfer(cc1101_t *c, const uint8_t *tx, uint8_t *rx, size_t n)
{
    spi_transaction_t t = {.length = n * 8, .tx_buffer = tx, .rx_buffer = rx};
    ESP_ERROR_CHECK(spi_device_polling_transmit(c->dev, &t));
}

static void strobe(cc1101_t *c, uint8_t cmd) { xfer(c, &cmd, NULL, 1); }

static void write_reg(cc1101_t *c, uint8_t reg, uint8_t val)
{
    uint8_t tx[2] = {reg, val};
    xfer(c, tx, NULL, 2);
}

static uint8_t read_status(cc1101_t *c, uint8_t reg)
{
    uint8_t tx[2] = {(uint8_t)(reg | 0xC0), 0}, rx[2] = {0};
    xfer(c, tx, rx, 2);
    return rx[1];
}

/* OOK, about 203 kHz wide, 4.8 kBaud, asynchronous: enough to measure level (and later decode remotes). */
static const uint8_t CONFIG[][2] = {
    {0x00, 0x29}, {0x02, 0x0D},                              /* GDO2, GDO0 (serial data out) */
    {0x07, 0x00}, {0x08, 0x32},                              /* no packet handling: asynchronous serial */
    {0x0B, 0x06}, {0x10, 0x87}, {0x11, 0x83}, {0x12, 0x30},  /* IF, bandwidth, data rate, OOK, no sync */
    {0x18, 0x18}, {0x19, 0x14},                              /* calibrate when leaving idle */
    {0x1B, 0x03}, {0x1C, 0x00}, {0x1D, 0x91},                /* gain control */
    {0x23, 0xE9}, {0x24, 0x2A}, {0x25, 0x00}, {0x26, 0x1F},  /* synthesiser calibration */
    {0x2C, 0x81}, {0x2D, 0x35}, {0x2E, 0x09},
};

bool cc1101_init(cc1101_t *c, spi_host_device_t host, int cs_pin)
{
    spi_device_interface_config_t dc = {.clock_speed_hz = 4000000, .mode = 0, .spics_io_num = cs_pin,
                                        .queue_size = 1, .cs_ena_pretrans = 2};
    ESP_ERROR_CHECK(spi_bus_add_device(host, &dc, &c->dev));
    strobe(c, SRES);
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t v = read_status(c, REG_VERSION);
    c->present = (v == 0x14 || v == 0x04 || v == 0x17);
    if (!c->present) return false;
    for (size_t i = 0; i < sizeof(CONFIG) / sizeof(CONFIG[0]); i++) write_reg(c, CONFIG[i][0], CONFIG[i][1]);
    return true;
}

void cc1101_listen(cc1101_t *c, uint32_t freq_hz)
{
    uint32_t word = (uint32_t)(((uint64_t)freq_hz << 16) / 26000000ULL);   /* 26 MHz crystal */
    strobe(c, SIDLE);
    write_reg(c, REG_FREQ2, (uint8_t)(word >> 16));
    write_reg(c, REG_FREQ2 + 1, (uint8_t)(word >> 8));
    write_reg(c, REG_FREQ2 + 2, (uint8_t)word);
    strobe(c, SRX);
}

float cc1101_rssi_dbm(cc1101_t *c)
{
    int raw = read_status(c, REG_RSSI);
    if (raw >= 128) raw -= 256;
    return (float)raw / 2.0f - 74.0f;
}
