/*
 * Wired link between the Wi-Fi sensor and the controller (grown from the feasibility protocol.h).
 *
 *   A5 5A | type (1) | len (2, LE) | payload | crc16 (2, LE)      CRC-16/XMODEM over type, len, payload
 *
 * Only frame-header summaries cross the link. Client addresses leave the sensor as keyed hashes.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RFW_LINK_BAUD        921600
#define RFW_LINK_VERSION     2
#define RFW_LINK_MAX_PAYLOAD 128
#define RFW_LINK_OVERHEAD    7

enum {
    RFW_MSG_HELLO  = 0x01,  /* sensor -> controller */
    RFW_MSG_STATS  = 0x02,
    RFW_MSG_AP     = 0x03,
    RFW_MSG_DEAUTH = 0x04,
    RFW_MSG_PROBE  = 0x05,
    RFW_CMD_HELLO  = 0x81,  /* controller -> sensor */
    RFW_CMD_CONFIG = 0x82,
};

#define RFW_DEAUTH_TO_BROADCAST 0x01
#define RFW_DEAUTH_FROM_AP      0x02
#define RFW_DEAUTH_IS_DISASSOC  0x04

typedef struct __attribute__((packed)) {
    uint8_t version;
    uint8_t has_config;
} rfw_hello_t;

typedef struct __attribute__((packed)) {
    uint32_t uptime_ms;
    uint32_t mgmt_frames;
    uint32_t dropped;       /* events lost because a queue was full */
    uint8_t  channel;
    uint8_t  has_config;
} rfw_stats_t;

typedef struct __attribute__((packed)) {
    uint8_t bssid[6];
    uint8_t ssid_len;       /* 0 = hidden */
    char    ssid[32];       /* raw bytes, not NUL-terminated */
    uint8_t channel;
    int8_t  rssi;
    uint8_t sec, akm, cipher, pmf;
} rfw_ap_msg_t;

typedef struct __attribute__((packed)) {
    uint8_t  bssid[6];
    uint64_t target_id;     /* keyed hash of the destination address */
    uint64_t source_id;     /* keyed hash of the source address */
    uint8_t  channel;
    int8_t   rssi;
    uint8_t  flags;         /* RFW_DEAUTH_* */
    uint16_t reason;
} rfw_deauth_msg_t;

typedef struct __attribute__((packed)) {
    uint64_t client_id;     /* keyed hash of the probing device's address */
    uint64_t name_id;       /* keyed hash of the requested name, 0 = wildcard probe */
    uint8_t  channel;
    int8_t   rssi;
    uint8_t  randomised;    /* locally administered address */
} rfw_probe_msg_t;

typedef struct __attribute__((packed)) {
    uint8_t  id_key[32];            /* HMAC key for client identifiers; held in RAM on the sensor */
    uint16_t trusted_channel_mask;  /* bit n = channel n carries a trusted network */
    uint8_t  scanning;
} rfw_config_msg_t;

static inline uint16_t rfw_crc_update(uint16_t crc, uint8_t b)
{
    crc ^= (uint16_t)b << 8;
    for (int i = 0; i < 8; i++)
        crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    return crc;
}

/* Builds a whole message in out (needs len + 7 bytes). Returns the byte count. */
static inline size_t rfw_link_build(uint8_t *out, uint8_t type, const void *payload, uint16_t len)
{
    out[0] = 0xA5;
    out[1] = 0x5A;
    out[2] = type;
    out[3] = (uint8_t)len;
    out[4] = (uint8_t)(len >> 8);
    if (len) memcpy(out + 5, payload, len);
    uint16_t c = 0;
    for (size_t i = 2; i < 5u + len; i++) c = rfw_crc_update(c, out[i]);
    out[5 + len] = (uint8_t)c;
    out[6 + len] = (uint8_t)(c >> 8);
    return (size_t)len + RFW_LINK_OVERHEAD;
}

typedef struct {
    uint8_t  buf[RFW_LINK_MAX_PAYLOAD];
    uint8_t  state, type;
    uint16_t len, got, crc, rx_crc;
    uint32_t crc_errors, size_errors;
} rfw_parser_t;

/* Feed one byte. Returns true when a CRC-valid message is waiting in type/len/buf. */
static inline bool rfw_link_feed(rfw_parser_t *p, uint8_t b)
{
    switch (p->state) {
    case 0: if (b == 0xA5) p->state = 1; break;
    case 1: p->state = (b == 0x5A) ? 2 : (b == 0xA5) ? 1 : 0; break;
    case 2: p->type = b; p->crc = rfw_crc_update(0, b); p->state = 3; break;
    case 3: p->len = b; p->crc = rfw_crc_update(p->crc, b); p->state = 4; break;
    case 4:
        p->len |= (uint16_t)(b << 8);
        p->crc = rfw_crc_update(p->crc, b);
        if (p->len > RFW_LINK_MAX_PAYLOAD) { p->size_errors++; p->state = 0; }
        else { p->got = 0; p->state = p->len ? 5 : 6; }
        break;
    case 5:
        p->buf[p->got++] = b;
        p->crc = rfw_crc_update(p->crc, b);
        if (p->got >= p->len) p->state = 6;
        break;
    case 6: p->rx_crc = b; p->state = 7; break;
    default:
        p->rx_crc |= (uint16_t)(b << 8);
        p->state = 0;
        if (p->rx_crc == p->crc) return true;
        p->crc_errors++;
        break;
    }
    return false;
}
