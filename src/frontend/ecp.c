/* ngage-emu: the memory card token of ECP-protected games. See ecp.h. */
#include "ecp.h"

#include "mmccid.h"

#include <stdio.h>
#include <string.h>

/* cwivenc.dat, all words big-endian */
#define WB_SIZE       0x2807Cu
#define WB_ROUNDS     0x74u /* 9 rounds x 16 positions x 256 words */
#define WB_ROUNDS_SUM 0x24074u
#define WB_FINAL      0x24078u /* 16 positions x 256 words */
#define WB_FINAL_SUM  0x28078u

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static int contains(const u8 *p, size_t n, const char *s)
{
    size_t k = strlen(s), i;
    for (i = 0; i + k <= n; i++) {
        if (!memcmp(p + i, s, k)) {
            return 1;
        }
    }
    return 0;
}

int ng_ecp_decrypt(const u8 *nc, size_t nc_n, const u8 *wb, size_t wb_n, u8 plain[16], char *err, int errlen)
{
    /* the inverse row shift */
    static const u8 perm[16] = { 0, 13, 10, 7, 4, 1, 14, 11, 8, 5, 2, 15, 12, 9, 6, 3 };
    u8 st[16], next[16];
    u32 sum, i, namelen;
    int r, c, j;
    if (nc_n != 16) {
        snprintf(err, (size_t)errlen, "nc.dat is %u bytes, not 16", (unsigned)nc_n);
        return 0;
    }
    if (wb_n < WB_SIZE || be32(wb) != 0x11223344u || be32(wb + 4) != 2u) {
        snprintf(err, (size_t)errlen, "cwivenc.dat is not a version 2 table container");
        return 0;
    }
    namelen = be32(wb + 12);
    if (namelen != 12u || memcmp(wb + 16, "WBAESDecrypt", 12) || !contains(wb, 0x100, "Standard_Beta")) {
        snprintf(err, (size_t)errlen, "cwivenc.dat holds another algorithm than Standard_Beta WBAESDecrypt");
        return 0;
    }
    for (sum = 0, i = WB_ROUNDS; i < WB_ROUNDS_SUM; i += 4) {
        sum += be32(wb + i);
    }
    if (sum != be32(wb + WB_ROUNDS_SUM)) {
        snprintf(err, (size_t)errlen, "cwivenc.dat: the round tables' checksum is wrong");
        return 0;
    }
    for (sum = 0, i = WB_FINAL; i < WB_FINAL_SUM; i += 4) {
        sum += be32(wb + i);
    }
    if (sum != be32(wb + WB_FINAL_SUM)) {
        snprintf(err, (size_t)errlen, "cwivenc.dat: the final table's checksum is wrong");
        return 0;
    }
    memcpy(st, nc, 16);
    for (r = 8; r >= 0; r--) {
        for (c = 0; c < 4; c++) {
            u32 w = 0;
            for (j = 0; j < 4; j++) {
                int p = 4 * c + j;
                w ^= be32(wb + WB_ROUNDS + 4u * (((u32)r * 16u + (u32)p) * 256u + st[perm[p]]));
            }
            next[4 * c] = (u8)(w >> 24);
            next[4 * c + 1] = (u8)(w >> 16);
            next[4 * c + 2] = (u8)(w >> 8);
            next[4 * c + 3] = (u8)w;
        }
        memcpy(st, next, 16);
    }
    for (j = 0; j < 16; j++) {
        plain[j] = (u8)be32(wb + WB_FINAL + 4u * ((u32)j * 256u + st[perm[j]]));
    }
    return 1;
}

int ng_ecp_affine(const u8 plain[16], u8 token[NG_ECP_TOKEN], char *err, int errlen)
{
    static const u8 prefix[4] = { 0x00, 0x04, 0x00, 0x0B };
    u8 delta = (u8)(plain[8] - plain[0]), found[NG_ECP_TOKEN];
    int fam, a, i, hits = 0;
    for (i = 1; i < 8; i++) {
        if ((u8)(plain[i + 8] - plain[i]) != delta) {
            snprintf(err, (size_t)errlen, "the decrypted block's halves do not differ by one constant");
            return 0;
        }
    }
    for (fam = 0; fam < 2; fam++) { /* f(i) = i XOR 2, f(i) = i */
        u8 b = (u8)(plain[0] - (fam ? 0 : 2));
        for (a = 1; a < 256; a += 2) {
            u8 inv = 1, t[NG_ECP_TOKEN];
            int ok = 1;
            while ((u8)(a * inv) != 1u) {
                inv++;
            }
            for (i = 0; i < 8; i++) {
                u8 f = (u8)(fam ? i : i ^ 2);
                t[i] = (u8)(inv * (u8)(plain[i] - b - f));
            }
            if (memcmp(t, prefix, sizeof prefix)) {
                continue;
            }
            for (i = 0; i < 8 && ok; i++) {
                u8 l = (u8)(a * t[i] + b + (fam ? i : i ^ 2));
                ok = l == plain[i] && (u8)(l + delta) == plain[i + 8];
            }
            if (ok) {
                memcpy(found, t, sizeof found);
                hits++;
            }
        }
    }
    if (hits != 1) {
        snprintf(err, (size_t)errlen, hits ? "the decrypted block fits %d tokens" : "the decrypted block fits no token",
                 hits);
        return 0;
    }
    memcpy(token, found, sizeof found);
    return 1;
}

void ng_ecp_apply(u8 cid[16], const u8 token[NG_ECP_TOKEN], int genuine)
{
    memcpy(cid + 1, token, NG_ECP_TOKEN);
    if (!genuine) {
        cid[9] = NG_ECP_PRV;
    }
    cid[15] = (u8)((ng_crc7(cid, 15) << 1) | 1u);
}

int ng_ecp_matches(const u8 cid[16], const u8 token[NG_ECP_TOKEN])
{
    return !memcmp(cid + 1, token, NG_ECP_TOKEN);
}
