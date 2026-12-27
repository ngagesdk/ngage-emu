/* ngage-emu: nokia.dat, the phone's own check of a game card. See nokiadat.h. */
#include "nokiadat.h"

#include "nokiafw.h"

#include <string.h>

#define KEY_COUNT 128
#define KEY_BYTES 9
#define KEY_STEP  12
#define KEY_SPAN  0x00800000u /* where in the flash image to look */

static u32 rol(u32 x, int n)
{
    return (x << n) | (x >> (32 - n));
}

static void sha1_block(u32 h[5], const u8 *p)
{
    u32 w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f, k, t;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (i = 16; i < 80; i++) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    for (i = 0; i < 80; i++) {
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

void ng_sha1(const u8 *data, size_t n, u8 out[20])
{
    u32 h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    u8 last[128];
    size_t done = 0, rest, tail;
    u64 bits = (u64)n * 8u;
    int i;
    for (; n - done >= 64; done += 64) {
        sha1_block(h, data + done);
    }
    rest = n - done;
    memset(last, 0, sizeof last);
    memcpy(last, data + done, rest);
    last[rest] = 0x80;
    tail = rest < 56 ? 64 : 128;
    for (i = 0; i < 8; i++) {
        last[tail - 1 - (size_t)i] = (u8)(bits >> (8 * i));
    }
    sha1_block(h, last);
    if (tail == 128) {
        sha1_block(h, last + 64);
    }
    for (i = 0; i < 20; i++) {
        out[i] = (u8)(h[i / 4] >> (24 - 8 * (i % 4)));
    }
}

/* Whether p looks like the key table: 128 entries of 9 bytes, not all
 * the same byte, and 3 zero bytes of padding. */
static int key_table(const u8 *p)
{
    int i, j;
    for (i = 0; i < KEY_COUNT; i++) {
        const u8 *e = p + KEY_STEP * i;
        int differ = 0;
        if (e[9] || e[10] || e[11]) {
            return 0;
        }
        for (j = 1; j < KEY_BYTES; j++) {
            differ |= e[j] != e[0];
        }
        if (!differ) {
            return 0;
        }
    }
    return 1;
}

int ng_nokiadat_mid(const u8 *flash, size_t size, const u8 dat[NG_NOKIADAT_SIZE], const u8 cid[16], u8 *mid)
{
    size_t span = size < KEY_SPAN ? size : KEY_SPAN, at;
    int tables = 0, m;
    u8 in[1 + 6 + KEY_BYTES], h[20];
    if (span < KEY_COUNT * KEY_STEP) {
        return -1;
    }
    memcpy(in + 1, cid + 3, 6);
    for (at = 0; at + KEY_COUNT * KEY_STEP <= span; at += 4) {
        if (!key_table(flash + at)) {
            continue;
        }
        tables++;
        memcpy(in + 7, flash + at + KEY_STEP * (cid[8] & 0x7Fu), KEY_BYTES);
        for (m = 0; m < 256; m++) {
            in[0] = (u8)m;
            ng_sha1(in, sizeof in, h);
            if (!memcmp(h, dat, sizeof h)) {
                *mid = (u8)m;
                return 1;
            }
        }
    }
    return tables ? 0 : -1;
}
