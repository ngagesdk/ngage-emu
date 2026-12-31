/* ngage-emu: the memory card token of ECP-protected games. See ecp.h. */
#include "ecp.h"

#include "mmccid.h"
#include "ecp_identity_table.h"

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

/* SHA-1 of exactly 16 bytes: MID, six product-name bytes, nine table bytes.
 * The padded message fits in one block. Compare all 20 digest bytes. */
static u32 ecp_rol(u32 v, unsigned n)
{
    return (v << n) | (v >> (32u - n));
}

static void ecp_digest(const u8 data[16], u8 digest[20])
{
    u32 w[80] = { 0 };
    u32 a = 0x67452301u, b = 0xefcdab89u, c = 0x98badcfeu,
        d = 0x10325476u, e = 0xc3d2e1f0u;
    int i;
    for (i = 0; i < 4; i++) {
        w[i] = be32(data + 4 * i);
    }
    w[4] = 0x80000000u;
    w[15] = 128;
    for (i = 16; i < 80; i++) {
        w[i] = ecp_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    for (i = 0; i < 80; i++) {
        u32 f, k, t;
        if (i < 20) {
            f = (b & c) | (~b & d); k = 0x5a827999u;
        } else if (i < 40) {
            f = b ^ c ^ d; k = 0x6ed9eba1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu;
        } else {
            f = b ^ c ^ d; k = 0xca62c1d6u;
        }
        t = ecp_rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ecp_rol(b, 30); b = a; a = t;
    }
    w[0] = a + 0x67452301u; w[1] = b + 0xefcdab89u;
    w[2] = c + 0x98badcfeu; w[3] = d + 0x10325476u;
    w[4] = e + 0xc3d2e1f0u;
    for (i = 0; i < 20; i++) {
        digest[i] = (u8)(w[i / 4] >> (24 - 8 * (i & 3)));
    }
}

int ng_ecp_identity(const u8 plain[16], const u8 *digest, size_t digest_n,
                    u8 token[NG_ECP_TOKEN], int *manufacturer, char *err, int errlen)
{
    static const u8 prefix[4] = { 0x00, 0x04, 0x00, 0x0B };
    static const u8 masks[] = { 2, 0, 6 };
    u8 delta = (u8)(plain[8] - plain[0]);
    u8 legacy[NG_ECP_TOKEN], verified[NG_ECP_TOKEN];
    int fam, a, i, legacy_hits = 0, verified_mid = -1, verified_families = 0;
    if (manufacturer) {
        *manufacturer = -1;
    }
    for (i = 1; i < 8; i++) {
        if ((u8)(plain[i + 8] - plain[i]) != delta) {
            snprintf(err, (size_t)errlen, "the decrypted block's halves do not differ by one constant");
            return NG_ECP_NO_IDENTITY;
        }
    }
    /* Do not select by order. Even after a match, check the other families
     * for a different token/MID pair. Repeated descriptions of the same
     * verified pair are not ambiguous. */
    for (fam = 0; fam < 3; fam++) {
        /* Without independent evidence XOR 6 cannot be selected. */
        u8 mask = masks[fam], base = (u8)(plain[0] - mask);
        for (a = 1; a < 256; a += 2) {
            u8 inv = 1, t[NG_ECP_TOKEN];
            int ok = 1;
            while ((u8)(a * inv) != 1u) {
                inv++;
            }
            for (i = 0; i < 8; i++) {
                t[i] = (u8)(inv * (u8)(plain[i] - base - (i ^ mask)));
            }
            if (memcmp(t, prefix, sizeof prefix)) {
                continue;
            }
            for (i = 0; i < 8 && ok; i++) {
                u8 l = (u8)(a * t[i] + base + (i ^ mask));
                ok = l == plain[i] && (u8)(l + delta) == plain[i + 8];
            }
            if (!ok) {
                continue;
            }
            if (fam < 2) {
                memcpy(legacy, t, sizeof legacy);
                legacy_hits++;
            }
            if (digest && digest_n == 20) {
                u8 input[16], got[20];
                int mid;
                memcpy(input + 1, t + 2, 6);
                memcpy(input + 7, ng_ecp_identity_table + 12 * (t[7] & 127), 9);
                for (mid = 0; mid < 256; mid++) {
                    input[0] = (u8)mid;
                    ecp_digest(input, got);
                    if (memcmp(got, digest, sizeof got)) {
                        continue;
                    }
                    if (verified_mid >= 0 &&
                        (verified_mid != mid || memcmp(verified, t, sizeof verified))) {
                        snprintf(err, (size_t)errlen, "ambiguous nokia.dat identity");
                        return NG_ECP_NO_IDENTITY;
                    }
                    memcpy(verified, t, sizeof verified);
                    verified_mid = mid;
                    verified_families |= 1 << fam;
                }
            }
        }
    }
    if (verified_mid >= 0) {
        memcpy(token, verified, sizeof verified);
        if (manufacturer) {
            *manufacturer = verified_mid;
        }
        snprintf(err, (size_t)errlen, "VERIFIED_NOKIA_DAT: %s%s%s",
                 verified_families & 1 ? "i XOR 2 " : "",
                 verified_families & 2 ? "i " : "",
                 verified_families & 4 ? "i XOR 6" : "");
        return NG_ECP_VERIFIED_NOKIA_DAT;
    }
    /* Identical to the historic two-family unique-solution gate. */
    if (legacy_hits != 1) {
        snprintf(err, (size_t)errlen, legacy_hits ? "the decrypted block fits %d tokens" : "the decrypted block fits no token",
                 legacy_hits);
        return NG_ECP_NO_IDENTITY;
    }
    memcpy(token, legacy, sizeof legacy);
    snprintf(err, (size_t)errlen, "UNVERIFIED_LEGACY: %s",
             digest && digest_n == 20 ? "no nokia.dat match" : "no valid card-root nokia.dat");
    return NG_ECP_UNVERIFIED_LEGACY;
}

/* Compatibility API for existing callers, including the desktop frontend.
 * Without a card-root digest it preserves the previous selection rule. */
int ng_ecp_affine(const u8 plain[16], u8 token[NG_ECP_TOKEN], char *err, int errlen)
{
    char diagnostic[100];
    if (ng_ecp_identity(plain, NULL, 0, token, NULL, diagnostic, sizeof diagnostic) == NG_ECP_NO_IDENTITY) {
        snprintf(err, (size_t)errlen, "%s", diagnostic);
        return 0;
    }
    return 1;
}

void ng_ecp_apply(u8 cid[16], const u8 token[NG_ECP_TOKEN], int genuine)
{
    memcpy(cid + 1, token, NG_ECP_TOKEN);
    if (!genuine) {
        cid[9] = NG_ECP_PRV;
    }
    cid[15] = ng_crc7_byte(cid, 15);
}

int ng_ecp_matches(const u8 cid[16], const u8 token[NG_ECP_TOKEN])
{
    return !memcmp(cid + 1, token, NG_ECP_TOKEN);
}
