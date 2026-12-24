/* ngage-emu: the memory card's CID (see mmccid.h). */
#include "mmccid.h"

#include <stdio.h>
#include <string.h>

const u8 ng_cid_default[NG_CID_BYTES] = {
    0x00, 'N', 'G', 'N', 'G', 'E', 'M', 'U', ' ', 0x10, 0x00, 0x00, 0x00, 0x01, 0x16, 0x45
};

u8 ng_crc7(const u8 *p, int n)
{
    u8 crc = 0;
    int i, b;
    for (i = 0; i < n; i++) {
        for (b = 7; b >= 0; b--) {
            int in = ((p[i] >> b) & 1) ^ ((crc >> 6) & 1);
            crc = (u8)((crc << 1) & 0x7F);
            if (in) {
                crc ^= 0x09;
            }
        }
    }
    return crc;
}

u8 ng_crc7_byte(const u8 *p, int n) { return (u8)((u32)ng_crc7(p, n) << 1 | 1u); }

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int ng_cid_parse(const char *text, u8 out[NG_CID_BYTES], char *err, int errlen)
{
    int n = 0;
    const char *p;
    u8 want;
    for (p = text; *p; p++) {
        int v;
        if (*p == ' ' || *p == '-' || *p == ':') {
            continue;
        }
        v = hexval(*p);
        if (v < 0) {
            snprintf(err, (size_t)errlen, "a CID is written in hex digits, not '%c'", *p);
            return 0;
        }
        if (n == 2 * NG_CID_BYTES) {
            snprintf(err, (size_t)errlen, "a CID has 32 hex digits (or 30 without the CRC byte)");
            return 0;
        }
        if (n & 1) {
            out[n / 2] = (u8)(out[n / 2] | v);
        } else {
            out[n / 2] = (u8)(v << 4);
        }
        n++;
    }
    want = ng_crc7_byte(out, 15);
    if (n == 30) {
        out[15] = want;
    } else if (n == 32) {
        if (out[15] != want) {
            snprintf(err, (size_t)errlen, "the CRC byte is wrong: the last two digits should be %02X", want);
            return 0;
        }
    } else {
        snprintf(err, (size_t)errlen, "a CID has 32 hex digits (or 30 without the CRC byte)");
        return 0;
    }
    return 1;
}

int ng_cid_from_name(const char *name, u8 out[NG_CID_BYTES])
{
    const char *p = strstr(name, "MMC-ID");
    u8 cid[NG_CID_BYTES], crc;
    int w, ok;
    if (!p) {
        return 0;
    }
    p += 6;
    while (*p == ' ' || *p == '_') {
        p++;
    }
    for (w = 3; w >= 0; w--) {
        u32 v = 0;
        int digits = 0, i;
        while (hexval(*p) >= 0) {
            if (++digits > 8) {
                return -1;
            }
            v = v << 4 | (u32)hexval(*p++);
        }
        if (!digits || (w && *p++ != '-') || (!w && hexval(*p) >= 0)) {
            return -1;
        }
        for (i = 0; i < 4; i++) {
            cid[4 * w + i] = (u8)(v >> (24 - 8 * i));
        }
    }
    crc = ng_crc7_byte(cid, 15);
    ok = cid[15] == crc;
    cid[15] = crc;
    memcpy(out, cid, sizeof cid);
    return ok ? 1 : 2;
}

void ng_cid_format(const u8 cid[NG_CID_BYTES], char hex[2 * NG_CID_BYTES + 1], char *desc, int desclen)
{
    char name[7];
    int i;
    for (i = 0; i < NG_CID_BYTES; i++) {
        snprintf(hex + 2 * i, 3, "%02X", cid[i]);
    }
    for (i = 0; i < 6; i++) {
        name[i] = (cid[3 + i] >= 0x20 && cid[3 + i] < 0x7F) ? (char)cid[3 + i] : '.';
    }
    name[6] = 0;
    snprintf(desc, (size_t)desclen,
             "manufacturer %02X, OEM %04X, name \"%s\", revision %d.%d, serial %08lX, made %02d/%d",
             cid[0], (cid[1] << 8) | cid[2], name, cid[9] >> 4, cid[9] & 15,
             (unsigned long)(((u32)cid[10] << 24) | ((u32)cid[11] << 16) | ((u32)cid[12] << 8) | cid[13]),
             cid[14] >> 4, 1997 + (cid[14] & 15));
}
