/* ngage-emu: Nokia service firmware files (see nokiafw.h). */
#include "nokiafw.h"

#include <stdio.h>
#include <string.h>

static u32 be(const u8 *p, int n)
{
    u32 v = 0;
    while (n--) {
        v = (v << 8) | *p++;
    }
    return v;
}

static u8 sum8(const u8 *p, size_t n)
{
    u8 s = 0;
    while (n--) {
        s = (u8)(s + *p++);
    }
    return s;
}

/* Checks a chunk {0x20, BE u32 length, 0xFF - sum of the length bytes, data}
 * of the Bluetooth module's firmware at p, of which got bytes of total are
 * there already, and copies it into bt if set. Returns its length, 0 if it is
 * damaged. */
static u32 bt_chunk(const u8 *f, size_t size, size_t p, u32 got, u32 total, u8 *bt)
{
    u32 len;
    if (p + 6 > size || f[p] != 0x20 || (u8)(0xFF - sum8(f + p + 1, 4)) != f[p + 5]) {
        return 0;
    }
    len = be(f + p + 1, 4);
    if (len > size - p - 6 || len > total - got) {
        return 0;
    }
    if (bt && got + len <= NG_BT_FW_MAX) {
        memcpy(bt + got, f + p + 6, len);
    }
    return len;
}

/* Which models have flash at pa to pa + len - 1, as a bit each. */
static unsigned models_with(u32 pa, u32 len)
{
    unsigned fit = 0;
    int i;
    for (i = 0; i < NG_MODEL_COUNT; i++) {
        long off = ng_model_offset(ng_model((NgModelId)i), pa);
        if (len && off >= 0 && ng_model_offset(ng_model((NgModelId)i), pa + len - 1) == off + (long)len - 1) {
            fit |= 1u << i;
        }
    }
    return fit;
}

/* Walks the file; with image set, writes the data blocks into it, a flash
 * image of model hw. With bt set, also copies the Bluetooth module's firmware
 * into it: at most NG_BT_FW_MAX bytes. */
static int walk(const u8 *f, size_t size, NgFwInfo *info, const NgModel *hw, u8 *image, u8 *bt, char *err, int errlen)
{
    size_t p, end;
    u32 i, count, bt_got = 0;
    unsigned fit = (1u << NG_MODEL_COUNT) - 1u;
    memset(info, 0, sizeof *info);
    if (size < 9 || f[0] != 0xA2) {
        snprintf(err, (size_t)errlen, "not a Nokia firmware file (it does not start with A2)");
        return 0;
    }
    end = 5 + (size_t)be(f + 1, 4);
    if (end > size) {
        goto truncated;
    }
    count = be(f + 5, 4);
    for (p = 9, i = 0; i < count; i++) {
        u8 len;
        if (p + 2 > end) {
            goto truncated;
        }
        len = f[p + 1];
        if (p + 2 + len > end) {
            goto truncated;
        }
        if (f[p] == 0xC3) {
            size_t n = len < sizeof info->name ? len : sizeof info->name - 1;
            memcpy(info->name, f + p + 2, n);
            info->name[n] = 0;
        }
        p += 2 + (size_t)len;
    }
    if (p != end) {
        snprintf(err, (size_t)errlen, "the header's fields do not fill the header");
        return 0;
    }
    while (p < size) {
        if (f[p] == 0x25) {
            u32 total, got = 0;
            if (p + 15 > size) {
                goto truncated;
            }
            total = be(f + p + 6, 4);
            p += 15;
            while (got < total) {
                u32 len = bt_chunk(f, size, p, got, total, bt);
                if (!len) {
                    goto bad;
                }
                p += 6 + (size_t)len;
                got += len;
            }
            bt_got = got;
            info->has_loader = 1;
            info->bt_size = total;
        } else if (f[p] == 0x21) {
            if (p + 6 > size) {
                goto truncated;
            }
            if (info->has_loader || (u8)(0xFF - sum8(f + p + 1, 4)) != f[p + 5]) {
                goto bad;
            }
            info->has_loader = 1;
            info->bt_size = be(f + p + 1, 4);
            p += 6;
        } else if (f[p] == 0x20) {
            u32 len = bt_chunk(f, size, p, bt_got, info->bt_size, bt);
            if (!len) {
                goto bad;
            }
            p += 6 + (size_t)len;
            bt_got += len;
        } else if (f[p] == 0x14) {
            u32 pa, len;
            long off;
            if (p + 10 > size) {
                goto truncated;
            }
            if ((u8)(0xFF - sum8(f + p + 1, 8)) != f[p + 9]) {
                goto bad;
            }
            pa = be(f + p + 1, 4);
            len = be(f + p + 6, 3);
            if (len > size - p - 10) {
                goto truncated;
            }
            if ((u8)(sum8(f + p + 10, len) + f[p + 5]) != 0) {
                snprintf(err, (size_t)errlen, "the data of the block for %08X is damaged (checksum)", pa);
                return 0;
            }
            if (!models_with(pa, len)) {
                snprintf(err, (size_t)errlen, "a block for %08X-%08X lies outside the N-Gage's flash",
                         pa, pa + len - 1);
                return 0;
            }
            fit &= models_with(pa, len);
            if (!fit) {
                snprintf(err, (size_t)errlen, "the block for %08X does not belong to the same model as the others", pa);
                return 0;
            }
            if (image && (off = ng_model_offset(hw, pa)) >= 0 && ng_model_offset(hw, pa + len - 1) >= 0) {
                memcpy(image + off, f + p + 10, len);
            }
            info->blocks++;
            info->bytes += len;
            p += 10 + (size_t)len;
        } else {
            snprintf(err, (size_t)errlen, "unknown block type %02X at offset %lu", f[p], (unsigned long)p);
            return 0;
        }
    }
    if (!info->blocks) {
        snprintf(err, (size_t)errlen, "the file holds no flash data");
        return 0;
    }
    if (bt_got != info->bt_size) {
        goto truncated;
    }
    for (i = 0; i < NG_MODEL_COUNT; i++) {
        if (fit == 1u << i) {
            info->hw = ng_model((NgModelId)i);
        }
    }
    return 1;
truncated:
    snprintf(err, (size_t)errlen, "the file is cut short");
    return 0;
bad:
    snprintf(err, (size_t)errlen, "a block header at offset %lu is damaged", (unsigned long)p);
    return 0;
}

int ng_fw_check(const u8 *file, size_t size, NgFwInfo *info, char *err, int errlen)
{
    return walk(file, size, info, NULL, NULL, NULL, err, errlen);
}

void ng_fw_apply(const u8 *file, size_t size, const NgModel *hw, u8 *image)
{
    NgFwInfo info;
    char err[160];
    walk(file, size, &info, hw, image, NULL, err, (int)sizeof err);
}

u32 ng_fw_bt_firmware(const u8 *file, size_t size, u8 *out)
{
    NgFwInfo info;
    char err[160];
    if (!walk(file, size, &info, NULL, NULL, out, err, (int)sizeof err) || info.bt_size > NG_BT_FW_MAX) {
        return 0;
    }
    return info.bt_size;
}

/* ---------------------------------------------------------- the coded area
 *
 * [DEV] The MCU file holds flash 0x0000A000-0x002B2FFF coded; a phone reads
 * it plain (the bootstrap's MD5 check covers it), though its flash holds it
 * coded as well (docs/HARDWARE.md, step 9). The emulator keeps it plain. The ROM header names the
 * area at 0x174: start, end, then three words that look like a key id and
 * key. Found by comparing the V4.03 files with a phone's flash: every
 * 16-bit word w at byte address a is stored as L(w) ^ Q(a >> 1), with L a
 * fixed linear map of the word's bits and Q a quadratic function of the
 * halfword address's 21 bits (a constant, one word per bit, one per pair
 * of bits). The tables below undo it; they hold for all 1.39 million words
 * of the area. [FILE] The coding depends on the address alone: V3.47 and
 * V3.30 decode with the same tables up to the end their own header names
 * (0x2B1000, 0x2B2000), and their main MD5s then match; the key words
 * differ between versions and do not matter. [DEV] A V3.46 phone's flash
 * holds the area coded the same way. */
#define FW_CODED_AT    0x174u
#define FW_CODED_START 0x0000A000u
#define FW_CODED_END   0x002B3000u /* the latest end known (V4.03) */
#define FW_KEY_ID_PPM  0x00000BC4u /* language packs, and so a phone */
#define FW_KEY_ID_MCU  0x000011C4u /* MCU files */

/* L^-1 as columns: bit j of the stored word flips the word by fw_linv[j] */
static const u16 fw_linv[16] = { 0x0401, 0x0012, 0x2004, 0x8008, 0x0010, 0x00A0, 0x0144, 0x0080, 0x0109, 0x0202, 0x4400, 0x0840, 0x1000, 0x2200, 0x5000, 0x8020 };
static const u16 fw_const = 0x6F33;
static const u16 fw_lin[21] = { 0xE16C, 0x270B, 0xA21E, 0x0212, 0x3216, 0x775F, 0xAB4F, 0xBB5E, 0xA3BF, 0xA2A6, 0xFF6F, 0xD5ED, 0xA3BF, 0xFFEF, 0x1212, 0x0080, 0x5401, 0x77F7, 0xFDED, 0xA2B6, 0xD509 };
static const u16 fw_quad[21][21] = {
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0080, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1000, 0x0000, 0x00A0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0012, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x5401, 0x0000, 0x0000, 0x0000, 0x0000, 0xA5ED, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x5400, 0x0000, 0x2216, 0x80A8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x80A0, 0x2212, 0xF7FF, 0x0000, 0x0000, 0x0000, 0x5000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0010, 0x0000, 0x5400, 0x0000, 0x0000, 0xD5A9, 0x0000, 0x00A0, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1000, 0x0212, 0x5401, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x2216, 0x0000, 0x0000, 0xD5A9, 0x0000, 0x0000, 0x0000, 0x0012, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0010, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x80A8, 0x0000, 0x0000, 0x0000, 0x0080, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x80A0, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
    { 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
};

static u16 fw_mask(u32 h)
{
    u16 v = fw_const;
    int i, j;
    for (i = 0; i < 21; i++) {
        if (!((h >> i) & 1)) {
            continue;
        }
        v ^= fw_lin[i];
        for (j = i + 1; j < 21; j++) {
            if ((h >> j) & 1) {
                v ^= fw_quad[i][j];
            }
        }
    }
    return v;
}

int ng_fw_decode(u8 *image, char *err, int errlen)
{
    const u8 *h = image + FW_CODED_AT;
    u32 start = ng_rd32le(h), end = ng_rd32le(h + 4), a;
    if (start == 0xFFFFFFFFu) {
        return 0; /* no coded area */
    }
    if (start != FW_CODED_START || end <= start || end > FW_CODED_END || (end & 0xFFFu) ||
        (ng_rd32le(h + 8) != FW_KEY_ID_PPM && ng_rd32le(h + 8) != FW_KEY_ID_MCU)) {
        snprintf(err, (size_t)errlen, "the ROM's coded area (%08lX-%08lX, key id %08lX) is not one this "
                                      "emulator can decode",
                 (unsigned long)start, (unsigned long)end,
                 (unsigned long)ng_rd32le(h + 8));
        return -1;
    }
    for (a = start; a < end; a += 2) {
        u16 w = (u16)((image[a] | (image[a + 1] << 8)) ^ fw_mask(a >> 1)), v = 0;
        int j;
        for (j = 0; j < 16; j++) {
            if ((w >> j) & 1) {
                v ^= fw_linv[j];
            }
        }
        image[a] = (u8)v;
        image[a + 1] = (u8)(v >> 8);
    }
    return 1;
}

/* A text in the image: characters of `step` bytes, the low byte first. */
typedef struct Text
{
    const u8 *image, *end;
    int step;
} Text;

/* The character at p, 0 outside the image and for all but printable ASCII
 * and line ends. */
static int char_at(const Text *t, const u8 *p)
{
    if (p < t->image || t->end - p < t->step || (t->step == 2 && p[1]) || (*p != '\n' && (*p < ' ' || *p > '~'))) {
        return 0;
    }
    return *p;
}

/* Reads the line that ends before *p, without spaces, into out and moves *p
 * to the end of the line before it. A line ends with a line feed or, in the
 * file the phone shows, with a backslash and an n. */
static int line_before(const Text *t, const u8 **p, char *out, size_t cap)
{
    const u8 *from = *p;
    size_t n = 0, i;
    int c;
    if (from - t->image >= t->step && char_at(t, from - t->step) == '\n') {
        from -= t->step;
    } else if (from - t->image >= 2 * t->step && char_at(t, from - t->step) == 'n' && char_at(t, from - 2 * t->step) == '\\') {
        from -= 2 * t->step;
    } else {
        return 0;
    }
    *p = from;
    while (from - t->image >= t->step && (c = char_at(t, from - t->step)) > ' ' && n < cap) {
        if (c == 'n' && from - t->image >= 2 * t->step && char_at(t, from - 2 * t->step) == '\\') {
            break;
        }
        from -= t->step;
        n++;
    }
    if (!n || n >= cap) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        out[i] = (char)from[i * (size_t)t->step];
    }
    out[n] = 0;
    *p = from;
    return 1;
}

/* Is "(c) NMP" or "(c)NMP" at p? */
static int is_mark(const Text *t, const u8 *p)
{
    static const char mark[] = "(c)NMP";
    size_t i;
    for (i = 0; mark[i]; i++, p += t->step) {
        if (i == 3 && char_at(t, p) == ' ') {
            p += t->step;
        }
        if (char_at(t, p) != mark[i]) {
            return 0;
        }
    }
    return 1;
}

int ng_fw_version(const u8 *image, size_t size, NgFwVersion *out)
{
    Text t;
    t.image = image;
    t.end = image + size;
    /* First the UTF-16 one, which the phone shows. */
    for (t.step = 2; t.step; t.step--) {
        const u8 *p = image, *at;
        while (p < t.end && (p = (const u8 *)memchr(p, '(', (size_t)(t.end - p))) != NULL) {
            at = p;
            /* The Bluetooth module has such a text too: its model is LPRF. */
            if (is_mark(&t, p) && line_before(&t, &at, out->model, sizeof out->model) && strchr(out->model, '-') &&
                line_before(&t, &at, out->date, sizeof out->date) &&
                line_before(&t, &at, out->version, sizeof out->version) && at - image >= 2 * t.step &&
                char_at(&t, at - t.step) == ' ' && char_at(&t, at - 2 * t.step) == 'V') {
                return 1;
            }
            p++;
        }
    }
    memset(out, 0, sizeof *out);
    return 0;
}
