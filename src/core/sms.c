/* ngage-emu: text messages, see sms.h. */
#include "sms.h"

#include <string.h>

static const char digits[] = "0123456789*#abc";

/* The default alphabet's code for an ASCII character, or -1. */
static int code_of(char ch)
{
    switch (ch) {
    case '@':
        return 0x00;
    case '$':
        return 0x02;
    case '_':
        return 0x11;
    case '\n':
        return 0x0A;
    default:
        break;
    }
    if ((ch >= ' ' && ch <= '?') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
        return ch;
    }
    return -1;
}

static char char_of(int code)
{
    int c;
    for (c = '\n'; c < 127; c++) {
        if (code_of((char)c) == code) {
            return (char)c;
        }
    }
    return '?';
}

u32 ng_sms_deliver(u8 out[NG_SMS_TPDU], const char *number, const char *text, const u8 time[7])
{
    int plus = number[0] == '+';
    size_t len = strlen(number + plus), chars = strlen(text), i;
    u32 n = 0;
    if (!len || len > NG_SMS_DIGITS || strspn(number + plus, "0123456789*#") != len || chars > NG_SMS_TEXT) {
        return 0;
    }
    for (i = 0; i < chars; i++) {
        if (code_of(text[i]) < 0) {
            return 0;
        }
    }
    memset(out, 0, NG_SMS_TPDU);
    out[n++] = 0x04; /* SMS-DELIVER, no more messages wait */
    out[n++] = (u8)len;
    out[n++] = plus ? 0x91 : 0x81; /* international or unknown, telephone numbering plan */
    for (i = 0; i < len; i++) {
        out[n + i / 2u] |= (u8)((u32)(strchr(digits, number[(size_t)plus + i]) - digits) << (i & 1u ? 4 : 0));
    }
    if (len & 1u) {
        out[n + len / 2u] |= 0xF0;
    }
    n += (u32)(len + 1u) / 2u;
    n += 2; /* protocol identifier and coding scheme: 0 */
    memcpy(out + n, time, 7);
    n += 7;
    out[n++] = (u8)chars;
    for (i = 0; i < chars; i++) {
        u32 v = (u32)code_of(text[i]) << (i * 7u % 8u);
        out[n + i * 7u / 8u] |= (u8)v;
        if (v > 0xFFu) {
            out[n + i * 7u / 8u + 1u] |= (u8)(v >> 8);
        }
    }
    return n + (u32)(chars * 7u + 7u) / 8u;
}

int ng_sms_submit(const u8 *m, u32 n, char number[NG_SMS_DIGITS + 2u], char text[NG_SMS_TEXT + 1u])
{
    static const u8 vp_size[4] = { 0, 7, 1, 7 };
    u32 len, k = 0, i, at, chars, skip = 0;
    number[0] = text[0] = 0;
    if (n < 4u || (m[0] & 3u) != 1u || m[2] > NG_SMS_DIGITS) {
        return 0;
    }
    len = m[2];
    if ((m[3] & 0x70u) == 0x10u) {
        number[k++] = '+';
    }
    at = 4u + (len + 1u) / 2u;
    if (at + 3u + vp_size[m[0] >> 3 & 3u] > n) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        u32 d = m[4u + i / 2u] >> (i & 1u ? 4 : 0) & 15u;
        number[k++] = d < 15u ? digits[d] : '?';
    }
    number[k] = 0;
    i = m[at + 1u]; /* coding scheme */
    at += 2u + vp_size[m[0] >> 3 & 3u];
    chars = m[at++];
    if ((i & 0xCCu) == 0x08u || (i & 0xCCu) == 0x04u) { /* 16 or 8 bits a character */
        u32 w = i & 8u ? 2u : 1u;
        for (i = 0; i + w <= chars && at + i + w <= n && i / w < NG_SMS_TEXT; i += w) {
            u8 c = m[at + i + w - 1u];
            text[i / w] = (w == 2u && m[at + i]) || ((c < ' ' || c > '~') && c != '\n') ? '?' : (char)c;
        }
        text[i / w] = 0;
        return 1;
    }
    if (chars > NG_SMS_TEXT || at + (chars * 7u + 7u) / 8u > n) {
        return 0;
    }
    if (m[0] & 0x40u && chars) { /* a header before the text */
        skip = ((m[at] + 1u) * 8u + 6u) / 7u;
    }
    for (i = skip, k = 0; i < chars; i++) {
        u32 b = i * 7u, v = m[at + b / 8u];
        if (b % 8u > 1u) {
            v |= (u32)m[at + b / 8u + 1u] << 8;
        }
        text[k++] = char_of((int)(v >> (b % 8u) & 0x7Fu));
    }
    text[k] = 0;
    return 1;
}
