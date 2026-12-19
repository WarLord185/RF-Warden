/* 802.11 management frame header parsing. Pure C, no ESP-IDF dependencies. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Ordered weakest to strongest so "weaker security" is a simple comparison. */
typedef enum { RFW_SEC_OPEN = 0, RFW_SEC_WEP, RFW_SEC_WPA, RFW_SEC_WPA2, RFW_SEC_WPA3 } rfw_sec_t;

#define RFW_AKM_PSK 1
#define RFW_AKM_EAP 2
#define RFW_AKM_SAE 4
#define RFW_AKM_OWE 8
#define RFW_CIPH_TKIP 1
#define RFW_CIPH_CCMP 2
#define RFW_CIPH_GCMP 4

typedef enum {
    RFW_FRAME_OTHER = 0,
    RFW_FRAME_BEACON,
    RFW_FRAME_PROBE_RESP,
    RFW_FRAME_PROBE_REQ,
    RFW_FRAME_DEAUTH,
    RFW_FRAME_DISASSOC,
} rfw_frame_kind_t;

typedef struct {
    rfw_frame_kind_t kind;
    uint8_t  addr1[6], addr2[6], addr3[6];
    uint8_t  ssid_len;      /* 0 = hidden / wildcard */
    char     ssid[32];
    uint8_t  ds_channel;    /* 0 if the frame has no DS parameter set */
    uint8_t  sec, akm, cipher, pmf;
    uint16_t reason;        /* deauth / disassoc */
} rfw_frame_t;

/* len excludes the FCS. Returns false for anything that is not a frame of interest. */
bool rfw_parse_mgmt(const uint8_t *p, size_t len, rfw_frame_t *out);
