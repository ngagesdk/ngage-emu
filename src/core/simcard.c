/* ngage-emu: a GSM SIM card, see simcard.h.
 *
 * Commands, files and response layouts follow 3GPP TS 51.011 (GSM 11.11)
 * [SPEC]; the T=0 procedure-byte exchange follows ISO/IEC 7816-3 [SPEC]. */
#include "simcard.h"

#include <string.h>

/* File types and structures (TS 51.011 9.2.1) */
enum
{
    T_MF = 1,
    T_DF = 2,
    T_EF = 4
};
enum
{
    S_TRANSPARENT = 0,
    S_LINEAR = 1,
    S_CYCLIC = 3
};

struct NgSimFile
{
    u16 id;
    u16 parent; /* directory it is in; 0 for the MF */
    u8 type;
    u8 structure;
    u8 reclen; /* record length; 0 for transparent files */
    u16 size;  /* bytes */
    u16 off;   /* where its contents start in store[] */
};

#define MF     0x3F00
#define DF_GSM 0x7F20
#define DF_TEL 0x7F10

/* Offsets in store[] follow from the sizes; see file_table_init(). */
static NgSimFile files[] = {
    { MF, 0, T_MF, 0, 0, 0, 0 },
    { DF_TEL, MF, T_DF, 0, 0, 0, 0 },
    { DF_GSM, MF, T_DF, 0, 0, 0, 0 },
    { 0x2FE2, MF, T_EF, S_TRANSPARENT, 0, 10, 0 },     /* ICCID */
    { 0x6F3A, DF_TEL, T_EF, S_LINEAR, 28, 280, 0 },    /* ADN: 10 records */
    { 0x6F3C, DF_TEL, T_EF, S_LINEAR, 176, 880, 0 },   /* SMS: 5 records */
    { 0x6F40, DF_TEL, T_EF, S_LINEAR, 28, 28, 0 },     /* MSISDN */
    { 0x6F42, DF_TEL, T_EF, S_LINEAR, 40, 40, 0 },     /* SMSP */
    { 0x6F43, DF_TEL, T_EF, S_TRANSPARENT, 0, 2, 0 },  /* SMSS */
    { 0x6F44, DF_TEL, T_EF, S_CYCLIC, 28, 140, 0 },    /* LND: 5 records */
    { 0x6F4A, DF_TEL, T_EF, S_LINEAR, 13, 65, 0 },     /* EXT1: 5 records */
    { 0x6F05, DF_GSM, T_EF, S_TRANSPARENT, 0, 4, 0 },  /* LP */
    { 0x6F07, DF_GSM, T_EF, S_TRANSPARENT, 0, 9, 0 },  /* IMSI */
    { 0x6F20, DF_GSM, T_EF, S_TRANSPARENT, 0, 9, 0 },  /* Kc */
    { 0x6F30, DF_GSM, T_EF, S_TRANSPARENT, 0, 24, 0 }, /* PLMNsel */
    { 0x6F31, DF_GSM, T_EF, S_TRANSPARENT, 0, 1, 0 },  /* HPLMN search period */
    { 0x6F38, DF_GSM, T_EF, S_TRANSPARENT, 0, 5, 0 },  /* SST: services 1-20 */
    { 0x6F46, DF_GSM, T_EF, S_TRANSPARENT, 0, 17, 0 }, /* SPN */
    { 0x6F74, DF_GSM, T_EF, S_TRANSPARENT, 0, 16, 0 }, /* BCCH */
    { 0x6F78, DF_GSM, T_EF, S_TRANSPARENT, 0, 2, 0 },  /* ACC */
    { 0x6F7B, DF_GSM, T_EF, S_TRANSPARENT, 0, 12, 0 }, /* FPLMN */
    { 0x6F7E, DF_GSM, T_EF, S_TRANSPARENT, 0, 11, 0 }, /* LOCI */
    { 0x6FAD, DF_GSM, T_EF, S_TRANSPARENT, 0, 4, 0 },  /* AD */
    { 0x6FAE, DF_GSM, T_EF, S_TRANSPARENT, 0, 1, 0 },  /* Phase */
};
#define NFILES ((int)(sizeof files / sizeof files[0]))

/* Status words (TS 51.011 9.4) */
#define SW_OK         0x9000
#define SW_RESP(n)    (0x9F00 | (n))
#define SW_NOT_FOUND  0x9404
#define SW_NO_EF      0x9400
#define SW_BAD_OFFSET 0x9402
#define SW_FILE_TYPE  0x9408
#define SW_BAD_P3(n)  (0x6700 | (n))
#define SW_BAD_P1P2   0x6B00
#define SW_BAD_INS    0x6D00
#define SW_BAD_CLA    0x6E00
#define SW_CHV_WRONG  0x9804 /* or not given yet */
#define SW_CHV_STATE  0x9808 /* not with the CHV as it is (switched off) */
#define SW_CHV_BLOCK  0x9840

#define CLA_GSM 0xA0

static void file_table_init(void)
{
    int i;
    u16 off = 0;
    for (i = 0; i < NFILES; i++) {
        files[i].off = off;
        off = (u16)(off + files[i].size);
    }
}

static const NgSimFile *find(u16 id)
{
    int i;
    for (i = 0; i < NFILES; i++) {
        if (files[i].id == id) {
            return &files[i];
        }
    }
    return NULL;
}

/* The contents of a file that is in files[]. */
static u8 *contents(NgSimCard *c, u16 id)
{
    const NgSimFile *f = find(id);
    return c->store + (f ? f->off : 0);
}

/* Digits into TS 51.011 BCD with swapped nibbles. */
static void put_bcd(u8 *out, const char *d, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        u8 v = d[i] ? (u8)(d[i] - '0') : 0x0F;
        if (i & 1) {
            out[i >> 1] = (u8)((out[i >> 1] & 0x0F) | (v << 4));
        } else {
            out[i >> 1] = (u8)(0xF0 | v);
        }
    }
}

/* Copies at most size - 1 digits; the rest of dst stays 0. */
static void copy_digits(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n > size - 1) {
        n = size - 1;
    }
    memcpy(dst, src, n);
}

static void put_code(u8 *out, const char *digits)
{
    memset(out, 0xFF, 8);
    memcpy(out, digits, strlen(digits));
}

int ng_simcard_set_pin(NgSimCard *c, const char *pin)
{
    size_t n = strlen(pin);
    if (n < 4 || n > 8 || strspn(pin, "0123456789") != n) {
        return -1;
    }
    put_code(c->chv[0].code, pin);
    c->chv[0].enabled = 1;
    c->chv[0].verified = 0;
    return 0;
}

void ng_simcard_init(NgSimCard *c, const char *imsi, const char *iccid)
{
    u8 *p;
    int n;
    memset(c, 0, sizeof *c);
    file_table_init();
    copy_digits(c->imsi, sizeof c->imsi, imsi ? imsi : NG_SIM_IMSI_DEFAULT);
    copy_digits(c->iccid, sizeof c->iccid, iccid ? iccid : NG_SIM_ICCID_DEFAULT);
    memset(c->store, 0xFF, sizeof c->store);
    put_code(c->chv[0].code, NG_SIM_PIN);
    put_code(c->chv[0].unblock, NG_SIM_PUK);
    put_code(c->chv[1].code, NG_SIM_PIN2);
    put_code(c->chv[1].unblock, NG_SIM_PUK2);
    c->chv[0].tries = c->chv[1].tries = 3;
    c->chv[0].unblock_tries = c->chv[1].unblock_tries = 10;
    c->chv[1].enabled = 1;

    put_bcd(contents(c, 0x2FE2), c->iccid, 20);

    /* IMSI: length byte, then parity nibble (odd number of digits: 9) and
     * the digits (TS 51.011 10.3.2) */
    p = contents(c, 0x6F07);
    n = (int)strlen(c->imsi);
    p[0] = (u8)((n + 2) / 2);
    p[1] = (u8)(((n & 1) ? 0x09 : 0x01) | ((c->imsi[0] - '0') << 4));
    put_bcd(p + 2, c->imsi + 1, n - 1);

    contents(c, 0x6F20)[8] = 0x07; /* Kc: no key (seq 7) */
    contents(c, 0x6F31)[0] = 0x0A; /* 30 minutes */
    p = contents(c, 0x6F38);       /* SST: allocated+active */
    p[0] = 0x03 | 0x0C | 0xC0;     /* CHV1 disable, ADN, SMS */
    p[1] = 0x00;
    p[2] = 0x03 | 0xC0;      /* MSISDN, SMSP */
    p[3] = 0x03;             /* LND */
    p[4] = 0x03;             /* SPN (service 17) */
    p = contents(c, 0x6F46); /* SPN: "EmuTel", 11.11 10.3.11 */
    p[0] = 0x00;             /* no need to show the network's name too */
    memset(p + 1, 0xFF, 16);
    memcpy(p + 1, "EmuTel", 6);
    p = contents(c, 0x6F74); /* BCCH: empty */
    memset(p, 0x00, 16);
    p = contents(c, 0x6F78); /* access class 0 */
    p[0] = 0x00;
    p[1] = 0x01;
    p = contents(c, 0x6F7E); /* LOCI: not updated */
    p[4] = 0x00;
    p[5] = 0xF1;
    p[6] = 0x10; /* LAI 001-01 */
    p[7] = 0xFF;
    p[8] = 0xFE;
    p[9] = 0xFF;
    p[10] = 0x01;
    p = contents(c, 0x6FAD); /* AD: normal, MNC 2 digits */
    p[0] = 0x00;
    p[1] = 0x00;
    p[2] = 0x00;
    p[3] = 0x02;
    contents(c, 0x6FAE)[0] = 0x02; /* phase 2 */
    p = contents(c, 0x6F3C);       /* SMS: all free */
    for (n = 0; n < 5; n++) {
        p[n * 176] = 0x00;
    }
    p = contents(c, 0x6F42); /* SMSP: only the service centre's number, +15550100, made up */
    p[12] = 0xFD;
    p[25] = 5;
    p[26] = 0x91;
    p[27] = 0x51;
    p[28] = 0x55;
    p[29] = 0x10;
    p[30] = 0x00;
    p = contents(c, 0x6F43); /* SMSS */
    p[0] = 0xFF;
    p[1] = 0xFF;
    c->df = MF;
    c->data_want = -1;
}

void ng_simcard_set_provider(NgSimCard *c, const char *name)
{
    size_t n = strlen(name);
    u8 *p = contents(c, 0x6F46);
    memset(p + 1, 0xFF, 16);
    memcpy(p + 1, name, n < 16u ? n : 16u);
}

int ng_simcard_reset(NgSimCard *c, u8 *out)
{
    /* Direct convention (TS 3B), T=0 only, no interface bytes, two
     * historical bytes [HYP: any short valid ATR will do]. */
    static const u8 atr[] = { 0x3B, 0x02, 0x14, 0x50 };
    c->hdr_n = 0;
    c->data_want = -1;
    c->df = MF;
    c->ef = NULL;
    c->record = 0;
    c->resp_len = 0;
    c->chv[0].verified = c->chv[1].verified = 0;
    memcpy(out, atr, sizeof atr);
    return (int)sizeof atr;
}

static int sw(u8 *out, int n, u16 w)
{
    out[n] = (u8)(w >> 8);
    out[n + 1] = (u8)w;
    return n + 2;
}

/* SELECT response for a directory (TS 51.011 9.2.1). */
static int df_response(NgSimCard *c, const NgSimFile *f, u8 *r)
{
    int i, ndf = 0, nef = 0;
    for (i = 0; i < NFILES; i++) {
        if (files[i].parent != f->id) {
            continue;
        }
        if (files[i].type == T_DF) {
            ndf++;
        } else {
            nef++;
        }
    }
    memset(r, 0, 22);
    r[2] = 0x10;
    r[3] = 0x00; /* free memory */
    r[4] = (u8)(f->id >> 8);
    r[5] = (u8)f->id;
    r[6] = f->type;
    r[12] = 9; /* bytes that follow */
    /* File characteristics: CHV1 disabled if b8, 1.8 V and 3 V technology
     * (b6, b5) [SPEC: GSM 11.11 9.2.1, GSM 11.18]; its clock may stop at any
     * level (b1), without which ENOS never goes into deep sleep. */
    r[13] = c->chv[0].enabled ? 0x31 : 0xB1;
    r[14] = (u8)ndf;
    r[15] = (u8)nef;
    r[16] = 4;                /* CHVs, unblock CHVs, admin */
    for (i = 0; i < 2; i++) { /* CHV1 and 2: initialised, tries left */
        r[18 + 2 * i] = (u8)(0x80 | c->chv[i].tries);
        r[19 + 2 * i] = (u8)(0x80 | c->chv[i].unblock_tries);
    }
    return 22;
}

/* Whether anyone may read this file (TS 51.011 10): ICCID, LP, AD, Phase.
 * The others want CHV1. */
static int is_open(const NgSimFile *f)
{
    return f->id == 0x2FE2 || f->id == 0x6F05 || f->id == 0x6FAD || f->id == 0x6FAE;
}

static int chv1_ok(const NgSimCard *c)
{
    return !c->chv[0].enabled || c->chv[0].verified;
}

static int ef_response(const NgSimFile *f, u8 *r)
{
    memset(r, 0, 15);
    r[2] = (u8)(f->size >> 8);
    r[3] = (u8)f->size;
    r[4] = (u8)(f->id >> 8);
    r[5] = (u8)f->id;
    r[6] = T_EF;
    r[8] = is_open(f) ? 0x01 : 0x11; /* read, update: 1 CHV1 */
    r[9] = 0x11;
    r[10] = 0x44; /* read/update: CHV1, ... */
    r[11] = 0x01; /* not invalidated */
    r[12] = 2;
    r[13] = f->structure;
    r[14] = f->reclen;
    return 15;
}

/* A code against the right one; wrong ones cost a try. */
static u16 try_code(u8 *tries, const u8 *right, const u8 *code)
{
    if (!*tries) {
        return SW_CHV_BLOCK;
    }
    if (memcmp(right, code, 8)) {
        return --*tries ? SW_CHV_WRONG : SW_CHV_BLOCK;
    }
    return SW_OK;
}

/* VERIFY, CHANGE, DISABLE, ENABLE and UNBLOCK CHV (TS 51.011 9.2.9-13) */
static u16 do_chv(NgSimCard *c)
{
    u8 ins = c->hdr[1], p2 = c->hdr[3];
    int len = ins == 0x24 || ins == 0x2C ? 16 : 8;
    NgSimChv *v = &c->chv[p2 == 2];
    u16 w;
    if (c->hdr[4] != len) {
        return (u16)SW_BAD_P3(len);
    }
    if (c->hdr[2] || (p2 != 2 && p2 != (ins == 0x2C ? 0 : 1)) || (p2 == 2 && (ins == 0x26 || ins == 0x28))) {
        return SW_BAD_P1P2;
    }
    if (ins == 0x2C) {
        w = try_code(&v->unblock_tries, v->unblock, c->data);
        if (w == SW_OK) {
            memcpy(v->code, c->data + 8, 8);
            v->unblock_tries = 10;
            v->tries = 3;
            v->enabled = v->verified = 1;
        }
        return w;
    }
    if (v->tries && v->enabled == (ins == 0x28)) {
        return SW_CHV_STATE;
    }
    w = try_code(&v->tries, v->code, c->data);
    if (w == SW_OK) {
        v->tries = 3;
        v->verified = 1;
        if (ins == 0x24) {
            memcpy(v->code, c->data + 8, 8);
        } else if (ins != 0x20) {
            v->enabled = ins == 0x28;
        }
    } else {
        v->verified = 0;
    }
    return w;
}

static u16 do_select(NgSimCard *c)
{
    u16 id = (u16)((c->data[0] << 8) | c->data[1]);
    const NgSimFile *f = find(id);
    if (!f) {
        return SW_NOT_FOUND;
    }
    if (f->type == T_EF) {
        c->ef = f;
        c->record = 0;
        c->resp_len = ef_response(f, c->resp);
    } else {
        c->df = f->id;
        c->ef = NULL;
        c->resp_len = df_response(c, f, c->resp);
    }
    return (u16)SW_RESP(c->resp_len);
}

/* Bytes P3 asks for: P3 = 0 means 256 for outgoing data. */
static int p3_len(const NgSimCard *c)
{
    return c->hdr[4] ? c->hdr[4] : 256;
}

/* Commands that send data to the phone: card sends INS, data, SW. */
static int outgoing(NgSimCard *c, u8 *out)
{
    u8 ins = c->hdr[1], p1 = c->hdr[2], p2 = c->hdr[3];
    int len = p3_len(c), n = 0;
    const NgSimFile *f = c->ef;
    const u8 *src = NULL;

    switch (ins) {
    case 0xC0: /* GET RESPONSE */
        if (!c->resp_len) {
            return sw(out, 0, 0x6F00);
        }
        if (len > c->resp_len) {
            return sw(out, 0, (u16)SW_BAD_P3(c->resp_len));
        }
        src = c->resp;
        break;
    case 0xF2:
    { /* STATUS */
        u8 r[22];
        int rl = df_response(c, find(c->df), r);
        if (len > rl) {
            len = rl;
        }
        out[n++] = ins;
        memcpy(out + n, r, (size_t)len);
        return sw(out, n + len, SW_OK);
    }
    case 0xB0:
    { /* READ BINARY */
        int off = (p1 << 8) | p2;
        if (!f) {
            return sw(out, 0, SW_NO_EF);
        }
        if (!is_open(f) && !chv1_ok(c)) {
            return sw(out, 0, SW_CHV_WRONG);
        }
        if (f->structure != S_TRANSPARENT) {
            return sw(out, 0, SW_FILE_TYPE);
        }
        if (off + len > f->size) {
            return sw(out, 0, SW_BAD_OFFSET);
        }
        src = c->store + f->off + off;
        break;
    }
    case 0xB2:
    { /* READ RECORD */
        int recs, rec;
        if (!f) {
            return sw(out, 0, SW_NO_EF);
        }
        if (!is_open(f) && !chv1_ok(c)) {
            return sw(out, 0, SW_CHV_WRONG);
        }
        if (f->structure == S_TRANSPARENT) {
            return sw(out, 0, SW_FILE_TYPE);
        }
        recs = f->size / f->reclen;
        if (p2 == 0x04) {
            rec = p1 ? p1 : c->record; /* absolute / current */
        } else if (p2 == 0x02) {
            rec = c->record + 1; /* next */
        } else if (p2 == 0x03) {
            rec = c->record ? c->record - 1 : recs; /* previous */
        } else {
            return sw(out, 0, SW_BAD_P1P2);
        }
        if (rec < 1 || rec > recs) {
            return sw(out, 0, SW_BAD_OFFSET);
        }
        if (len != f->reclen) {
            return sw(out, 0, (u16)SW_BAD_P3(f->reclen));
        }
        c->record = rec;
        src = c->store + f->off + (rec - 1) * f->reclen;
        break;
    }
    case 0x12: /* FETCH: no SIM toolkit */
    default:
        return sw(out, 0, SW_BAD_INS);
    }
    out[n++] = ins;
    memcpy(out + n, src, (size_t)len);
    return sw(out, n + len, SW_OK);
}

/* Commands with data from the phone, once it has all arrived. */
static u16 incoming(NgSimCard *c)
{
    u8 ins = c->hdr[1], p1 = c->hdr[2], p2 = c->hdr[3];
    int len = c->hdr[4];
    const NgSimFile *f = c->ef;
    switch (ins) {
    case 0xA4: /* SELECT */
        return len == 2 ? do_select(c) : (u16)SW_BAD_P3(2);
    case 0xD6:
    { /* UPDATE BINARY */
        int off = (p1 << 8) | p2;
        if (!f) {
            return SW_NO_EF;
        }
        if (!chv1_ok(c)) {
            return SW_CHV_WRONG;
        }
        if (f->structure != S_TRANSPARENT) {
            return SW_FILE_TYPE;
        }
        if (off + len > f->size) {
            return SW_BAD_OFFSET;
        }
        memcpy(c->store + f->off + off, c->data, (size_t)len);
        return SW_OK;
    }
    case 0xDC:
    { /* UPDATE RECORD */
        int recs, rec;
        if (!f) {
            return SW_NO_EF;
        }
        if (!chv1_ok(c)) {
            return SW_CHV_WRONG;
        }
        if (f->structure == S_TRANSPARENT) {
            return SW_FILE_TYPE;
        }
        if (len != f->reclen) {
            return (u16)SW_BAD_P3(f->reclen);
        }
        recs = f->size / f->reclen;
        if (f->structure == S_CYCLIC && p2 == 0x03) {
            /* the oldest record becomes record 1 */
            u8 *base = c->store + f->off;
            memmove(base + f->reclen, base, (size_t)(f->size - f->reclen));
            memcpy(base, c->data, (size_t)len);
            c->record = 1;
            return SW_OK;
        }
        if (p2 == 0x04) {
            rec = p1 ? p1 : c->record;
        } else if (p2 == 0x02) {
            rec = c->record + 1;
        } else if (p2 == 0x03) {
            rec = c->record ? c->record - 1 : recs;
        } else {
            return SW_BAD_P1P2;
        }
        if (rec < 1 || rec > recs) {
            return SW_BAD_OFFSET;
        }
        c->record = rec;
        memcpy(c->store + f->off + (rec - 1) * f->reclen, c->data, (size_t)len);
        return SW_OK;
    }
    case 0x88:
    { /* RUN GSM ALGORITHM */
        int i;
        if (!chv1_ok(c)) {
            return SW_CHV_WRONG;
        }
        if (len != 16) {
            return (u16)SW_BAD_P3(16);
        }
        /* SRES (4) and Kc (8) derived from RAND: not a real A3/A8. */
        for (i = 0; i < 12; i++) {
            c->resp[i] = (u8)(c->data[i] ^ c->data[15 - i] ^ 0x5A);
        }
        c->resp_len = 12;
        return (u16)SW_RESP(12);
    }
    case 0x20:
    case 0x24:
    case 0x26:
    case 0x28:
    case 0x2C: /* CHV commands */
        return do_chv(c);
    case 0x10:
    case 0x14: /* TERMINAL PROFILE/RESPONSE */
    case 0x04:
    case 0x44:
    case 0xFA: /* INVALIDATE, REHABILITATE, SLEEP */
        return SW_OK;
    default:
        return SW_BAD_INS;
    }
}

static int has_data_in(u8 ins)
{
    switch (ins) {
    case 0xA4:
    case 0xD6:
    case 0xDC:
    case 0x88:
    case 0x20:
    case 0x24:
    case 0x26:
    case 0x28:
    case 0x2C:
    case 0x10:
    case 0x14:
    case 0x32:
    case 0xC2:
        return 1;
    default:
        return 0;
    }
}

int ng_simcard_byte(NgSimCard *c, u8 in, u8 *out)
{
    if (c->data_want >= 0) { /* data phase */
        c->data[c->data_n++] = in;
        if (c->data_n < c->data_want) {
            return 0;
        }
        c->data_want = -1;
        return sw(out, 0, incoming(c));
    }
    c->hdr[c->hdr_n++] = in;
    if (c->hdr_n < 5) {
        return 0;
    }
    c->hdr_n = 0;
    if (c->hdr[0] != CLA_GSM) {
        return sw(out, 0, SW_BAD_CLA);
    }
    if (has_data_in(c->hdr[1])) {
        if (!c->hdr[4]) {
            return sw(out, 0, incoming(c));
        }
        c->data_n = 0;
        c->data_want = c->hdr[4];
        out[0] = c->hdr[1]; /* procedure byte: send all */
        return 1;
    }
    return outgoing(c, out);
}
