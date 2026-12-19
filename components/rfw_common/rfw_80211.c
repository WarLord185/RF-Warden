#include "rfw_80211.h"
#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void parse_rsn(const uint8_t *d, size_t tl, rfw_frame_t *f)
{
    /* version(2) group(4) pairwise_count(2) pairwise[] akm_count(2) akm[] caps(2) */
    if (tl < 8) return;
    size_t o = 6;
    size_t n = le16(d + o);
    o += 2;
    if (o + 4 * n > tl) return;
    for (size_t k = 0; k < n; k++, o += 4) {
        if (memcmp(d + o, "\x00\x0f\xac", 3) != 0) continue;
        uint8_t t = d[o + 3];
        if (t == 2) f->cipher |= RFW_CIPH_TKIP;
        else if (t == 4) f->cipher |= RFW_CIPH_CCMP;
        else if (t == 8 || t == 9) f->cipher |= RFW_CIPH_GCMP;
    }
    if (o + 2 > tl) return;
    n = le16(d + o);
    o += 2;
    if (o + 4 * n > tl) return;
    for (size_t k = 0; k < n; k++, o += 4) {
        if (memcmp(d + o, "\x00\x0f\xac", 3) != 0) continue;
        uint8_t t = d[o + 3];
        if (t == 1 || t == 3 || t == 5 || t == 11 || t == 12) f->akm |= RFW_AKM_EAP;
        else if (t == 2 || t == 4 || t == 6) f->akm |= RFW_AKM_PSK;
        else if (t == 8 || t == 9) f->akm |= RFW_AKM_SAE;
        else if (t == 18) f->akm |= RFW_AKM_OWE;
    }
    if (o + 2 <= tl) {
        uint16_t caps = le16(d + o);
        if (caps & 0x0040) f->pmf = 2;        /* management frame protection required */
        else if (caps & 0x0080) f->pmf = 1;   /* capable */
    }
}

bool rfw_parse_mgmt(const uint8_t *p, size_t len, rfw_frame_t *f)
{
    memset(f, 0, sizeof(*f));
    if (len < 24 || (p[0] & 0x0F) != 0x00) return false;   /* version 0, type management */

    switch (p[0] >> 4) {
    case 4:  f->kind = RFW_FRAME_PROBE_REQ; break;
    case 5:  f->kind = RFW_FRAME_PROBE_RESP; break;
    case 8:  f->kind = RFW_FRAME_BEACON; break;
    case 10: f->kind = RFW_FRAME_DISASSOC; break;
    case 12: f->kind = RFW_FRAME_DEAUTH; break;
    default: return false;
    }
    memcpy(f->addr1, p + 4, 6);
    memcpy(f->addr2, p + 10, 6);
    memcpy(f->addr3, p + 16, 6);

    if (f->kind == RFW_FRAME_DEAUTH || f->kind == RFW_FRAME_DISASSOC) {
        /* With 802.11w the body is encrypted, so the reason code is only read from unprotected frames. */
        if (len >= 26 && !(p[1] & 0x40)) f->reason = le16(p + 24);
        return true;
    }

    bool has_fixed = (f->kind != RFW_FRAME_PROBE_REQ);
    size_t i = has_fixed ? 36 : 24;                      /* timestamp(8) interval(2) capability(2) */
    if (len < i) return false;
    uint16_t capab = has_fixed ? le16(p + 34) : 0;

    bool got_ssid = false, has_rsn = false, has_wpa = false;
    while (i + 2 <= len) {
        uint8_t id = p[i];
        size_t tl = p[i + 1];
        if (i + 2 + tl > len) break;
        const uint8_t *d = p + i + 2;

        if (id == 0 && !got_ssid && tl <= 32) {
            got_ssid = true;
            bool all_zero = true;
            for (size_t k = 0; k < tl; k++)
                if (d[k]) all_zero = false;
            if (!all_zero) {
                f->ssid_len = (uint8_t)tl;
                memcpy(f->ssid, d, tl);
            }
        } else if (id == 3 && tl == 1) {
            f->ds_channel = d[0];
        } else if (id == 48) {
            has_rsn = true;
            parse_rsn(d, tl, f);
        } else if (id == 221 && tl >= 4 && memcmp(d, "\x00\x50\xf2\x01", 4) == 0) {
            has_wpa = true;
        }
        i += 2 + tl;
    }
    if (!got_ssid) return false;

    if (has_rsn) {
        if (f->akm == RFW_AKM_OWE) f->sec = RFW_SEC_OPEN;
        else if ((f->akm & RFW_AKM_SAE) && !(f->akm & (RFW_AKM_PSK | RFW_AKM_EAP))) f->sec = RFW_SEC_WPA3;
        else f->sec = RFW_SEC_WPA2;
    } else if (has_wpa) {
        f->sec = RFW_SEC_WPA;
    } else if (capab & 0x0010) {
        f->sec = RFW_SEC_WEP;
    } else {
        f->sec = RFW_SEC_OPEN;
    }
    return true;
}
