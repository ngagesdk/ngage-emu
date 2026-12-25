/* MMC host controller and card: command timing, responses, time-outs. */
#include "mmc.h"
#include "mmccid.h"
#include "test.h"

#include <string.h>

/* Issues command idx with argument arg, data length len and control bits
 * ctrl at cycle now, then finishes it. Returns the status register. */
static u32 data_command(NgMmc *m, u32 idx, u32 arg, u32 len, u32 ctrl, u64 now)
{
    ng_mmc_write(m, 0x1C, idx, now);
    ng_mmc_write(m, 0x20, arg, now);
    ng_mmc_write(m, 0x08, len, now);
    ng_mmc_write(m, 0x04, ctrl | 1u, now);
    while (ng_mmc_next_event(m) != ~(u64)0 && (m->status & 8u)) {
        ng_mmc_advance(m, ng_mmc_next_event(m));
    }
    return ng_mmc_read(m, 0x18);
}

/* Lets everything the card and the controller have under way end; the cycle
 * it did, or now. */
static u64 settle(NgMmc *m, u64 now)
{
    while (ng_mmc_next_event(m) != ~(u64)0) {
        now = ng_mmc_next_event(m) > now ? ng_mmc_next_event(m) : now;
        ng_mmc_advance(m, now);
    }
    return now;
}

static u32 command(NgMmc *m, u32 idx, u32 arg, u32 ctrl, u64 now)
{
    return data_command(m, idx, arg, 0, ctrl, now);
}

/* Bits hi..lo of a 128-bit register, most significant byte first. */
static u32 bits(const u8 *r, int hi, int lo)
{
    u32 v = 0;
    int b;
    for (b = hi; b >= lo; b--) {
        v = v << 1 | ((r[15 - b / 8] >> (b & 7)) & 1u);
    }
    return v;
}

/* A card of 1024 blocks: CSD, block reads and writes, write protection. */
static void test_mmc_data(void)
{
    static u8 card[1024 * 512];
    static const u8 cid[16] = { 0x06, 0x00, 0x04, 0x00, 0x0B, 0x37, 0xD8, 0x17,
                                0xD8, 0x01, 0x18, 0xA9, 0x4A, 0x60, 0x96, 0x6F };
    NgMmc m;
    u32 st, i, w;
    u64 t = 1000;
    for (i = 0; i < sizeof card; i++) {
        card[i] = (u8)(i ^ (i >> 9));
    }
    ng_mmc_reset(&m);
    ng_mmc_insert(&m, card, 1024, cid, 0);
    CHECK_EQ("mmc csd structure", bits(m.csd, 127, 126), 2);
    CHECK_EQ("mmc csd capacity",
             (bits(m.csd, 73, 62) + 1u) << (bits(m.csd, 49, 47) + 2u + bits(m.csd, 83, 80)), sizeof card);
    CHECK_EQ("mmc csd crc", m.csd[15] & 1u, 1);
    CHECK_EQ("mmc csd writable", bits(m.csd, 12, 12), 0);
    command(&m, 0, 0, 0x00, t += 5000);
    command(&m, 1, 0x80008000u, 0x48, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    /* An R2: ready comes before idle. */
    ng_mmc_write(&m, 0x1C, 2, t += 5000);
    ng_mmc_write(&m, 0x04, 0x0D, t);
    ng_mmc_advance(&m, ng_mmc_next_event(&m));
    CHECK_EQ("mmc r2 ready", ng_mmc_line(&m, NG_MMC_SRC_CMD_RDY), 1);
    CHECK_EQ("mmc r2 not idle yet", ng_mmc_line(&m, NG_MMC_SRC_CMD_IDLE), 0);
    CHECK_EQ("mmc r2 cid", ng_mmc_read(&m, 0x20), 0x06000400u);
    ng_mmc_advance(&m, ng_mmc_next_event(&m));
    CHECK_EQ("mmc r2 not idle with words unread", ng_mmc_line(&m, NG_MMC_SRC_CMD_IDLE), 0);
    CHECK_EQ("mmc r2 still ready", ng_mmc_line(&m, NG_MMC_SRC_CMD_RDY), 1);
    for (i = 0; i < 2; i++) {
        (void)ng_mmc_read(&m, 0x20);
    }
    CHECK_EQ("mmc r2 idle before the last word", ng_mmc_line(&m, NG_MMC_SRC_CMD_IDLE), 1);
    CHECK_EQ("mmc r2 last word ready", ng_mmc_line(&m, NG_MMC_SRC_CMD_RDY), 1);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 3, 0x00010000u, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 7, 0x00010000u, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);

    /* CMD17 from block 3, as epbus.dll issues it (control 0x21). */
    st = data_command(&m, 17, 3 * 512, 512, 0x20, t += 5000);
    CHECK_EQ("mmc read response", st & 0x14Cu, 0x104);
    CHECK_EQ("mmc read r1", ng_mmc_read(&m, 0x20), 0x00000900u); /* the state it was in: transfer */
    CHECK_EQ("mmc read: no data yet", ng_mmc_data_ready(&m, NG_MMC_READ), 0);
    CHECK_EQ("mmc read: status before data", ng_mmc_read(&m, 0x18), 0x004u);
    t = settle(&m, t);
    CHECK_EQ("mmc read: status with data", ng_mmc_read(&m, 0x18), 0x014u);
    CHECK_EQ("mmc read data ready", ng_mmc_data_ready(&m, NG_MMC_READ), 1);
    CHECK_EQ("mmc read not data idle", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 0);
    w = ng_mmc_read(&m, 0x24);
    CHECK_EQ("mmc read word 0", w, (u32)card[1536] | (u32)card[1537] << 8 | (u32)card[1538] << 16 | (u32)card[1539] << 24);
    for (i = 1; i < 128; i++) {
        w = ng_mmc_read(&m, 0x24);
    }
    CHECK_EQ("mmc read word 127", w >> 24, card[2047]);
    CHECK_EQ("mmc read: its end to come", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 0);
    t = settle(&m, t);
    CHECK_EQ("mmc read done", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 1);
    CHECK_EQ("mmc read no more data", ng_mmc_data_ready(&m, NG_MMC_READ), 0);

    /* CMD24 to block 5 (control 0x15): once the block has gone the card
     * stores it, as its status says, and the controller reads data busy until
     * it has [DEV]. */
    st = data_command(&m, 24, 5 * 512, 512, 0x14, t += 5000);
    CHECK_EQ("mmc write response", st & 0x14Cu, 0x104);
    (void)ng_mmc_read(&m, 0x20);
    CHECK_EQ("mmc write takes data", ng_mmc_data_ready(&m, NG_MMC_WRITE), 1);
    for (i = 0; i < 128; i++) {
        ng_mmc_write(&m, 0x24, 0xA5000000u | i, t + i);
    }
    CHECK_EQ("mmc write stored", card[5 * 512 + 4 * 7], 7);
    CHECK_EQ("mmc write stored top", card[5 * 512 + 3], 0xA5);
    ng_mmc_advance(&m, t);
    CHECK_EQ("mmc block gone: not data idle", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 0);
    CHECK_EQ("mmc block gone: data busy", ng_mmc_read(&m, 0x18) & 0x14u, 0x4);
    command(&m, 13, 0x00010000u, 0x04, t += 5000);
    CHECK_EQ("mmc status programming", ng_mmc_read(&m, 0x20), 0x00000E00u);
    ng_mmc_advance(&m, ng_mmc_next_event(&m));
    CHECK_EQ("mmc programmed", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 1);
    CHECK_EQ("mmc programmed: not data busy", ng_mmc_read(&m, 0x18) & 0x4u, 0);
    command(&m, 13, 0x00010000u, 0x04, t = settle(&m, t));
    CHECK_EQ("mmc status back", ng_mmc_read(&m, 0x20), 0x00000900u);

    /* CMD18 from block 2, the next block (control 0x25, no command),
       and the last block with the stop (control 0x29: +1C 12, +20 0,
       +08 512, as epbus.dll sets them): block 4 moves, then CMD12. */
    data_command(&m, 18, 2 * 512, 512, 0x20, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    t = settle(&m, t);
    for (i = 0; i < 128; i++) {
        w = ng_mmc_read(&m, 0x24);
    }
    t = settle(&m, t);
    CHECK_EQ("mmc multi block 2", w >> 24, card[3 * 512 - 1]);
    CHECK_EQ("mmc multi idle between", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 1);
    ng_mmc_write(&m, 0x04, 0x25, t += 5000);
    CHECK_EQ("mmc multi next no command", ng_mmc_read(&m, 0x18) & 0x10Cu, 0x004);
    t = settle(&m, t);
    w = ng_mmc_read(&m, 0x24);
    CHECK_EQ("mmc multi block 3", w & 0xFFu, card[3 * 512]);
    for (i = 1; i < 128; i++) {
        (void)ng_mmc_read(&m, 0x24);
    }
    t = settle(&m, t);
    st = data_command(&m, 12, 0, 512, 0x28, t += 5000);
    CHECK_EQ("mmc stop block first", st & 0x10Cu, 0x004);
    t = settle(&m, t);
    CHECK_EQ("mmc stop block ready", ng_mmc_data_ready(&m, NG_MMC_READ), 1);
    w = ng_mmc_read(&m, 0x24);
    CHECK_EQ("mmc stop block 4", w & 0xFFu, card[4 * 512]);
    for (i = 1; i < 128; i++) {
        w = ng_mmc_read(&m, 0x24);
    }
    CHECK_EQ("mmc stop block 4 end", w >> 24, card[5 * 512 - 1]);
    CHECK_EQ("mmc stop not before the block", ng_mmc_read(&m, 0x18) & 0x108u, 0);
    CHECK_EQ("mmc stop due", ng_mmc_next_event(&m), 0);
    t = settle(&m, t);
    CHECK_EQ("mmc stop response", ng_mmc_read(&m, 0x18) & 0x14Cu, 0x100);
    CHECK_EQ("mmc stop r1", ng_mmc_read(&m, 0x20), 0x00000B00u); /* was data */
    command(&m, 13, 0x00010000u, 0x04, t += 5000);
    CHECK_EQ("mmc stopped", ng_mmc_read(&m, 0x20), 0x00000900u);

    /* A CMD12 with no block to move (control 0x29, +08 0): at once. */
    data_command(&m, 18, 2 * 512, 512, 0x20, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    st = data_command(&m, 12, 0, 0, 0x28, t += 5000);
    CHECK_EQ("mmc stop alone", st & 0x14Cu, 0x100);

    /* CMD25 to blocks 8, 9 (control 0x19) and 10 (with the stop, control
       0x1D), then CMD12. */
    command(&m, 13, 0x00010000u, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    data_command(&m, 25, 8 * 512, 512, 0x14, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    for (i = 0; i < 128; i++) {
        ng_mmc_write(&m, 0x24, 0x11111111u, t);
    }
    ng_mmc_advance(&m, t);
    ng_mmc_write(&m, 0x04, 0x19, t + 10);
    CHECK_EQ("mmc multi write waits", ng_mmc_data_ready(&m, NG_MMC_WRITE), 0);
    ng_mmc_advance(&m, ng_mmc_next_event(&m));
    CHECK_EQ("mmc multi write next", ng_mmc_data_ready(&m, NG_MMC_WRITE), 1);
    for (i = 0; i < 128; i++) {
        ng_mmc_write(&m, 0x24, 0x22222222u, t += 10);
    }
    t = settle(&m, t);
    data_command(&m, 12, 0, 512, 0x1C, t += 5000);
    CHECK_EQ("mmc stop write block", ng_mmc_data_ready(&m, NG_MMC_WRITE), 1);
    for (i = 0; i < 128; i++) {
        ng_mmc_write(&m, 0x24, 0x33333333u, t += 10);
    }
    CHECK_EQ("mmc multi wrote 8", card[8 * 512 + 511], 0x11);
    CHECK_EQ("mmc multi wrote 9", card[9 * 512], 0x22);
    CHECK_EQ("mmc multi wrote 10", card[10 * 512 + 511], 0x33);
    t = settle(&m, t);
    CHECK_EQ("mmc stop write r1", ng_mmc_read(&m, 0x20), 0x00000C00u); /* was receiving, not ready */
    CHECK_EQ("mmc stop write idle", ng_mmc_line(&m, NG_MMC_SRC_DATA_IDLE), 1);
    command(&m, 13, 0x00010000u, 0x04, t += 50000);
    CHECK_EQ("mmc multi write done", ng_mmc_read(&m, 0x20), 0x00000900u);

    /* [DEV] A read started as a transfer towards the card: the port takes
       data at once, and the card waits to send until CMD12. Writing 2 to the
       control register ends the controller's side alone. */
    st = data_command(&m, 17, 0, 512, 0x14, t += 5000);
    CHECK_EQ("mmc wrong way: answered", st & 0x10Cu, 0x104);
    CHECK_EQ("mmc wrong way: r1", ng_mmc_read(&m, 0x20), 0x00000900u);
    t = settle(&m, t);
    CHECK_EQ("mmc wrong way: stays busy", ng_mmc_read(&m, 0x18) & 0x4u, 0x4);
    ng_mmc_write(&m, 0x04, 2, t);
    CHECK_EQ("mmc aborted: idle", ng_mmc_read(&m, 0x18), 0);
    command(&m, 13, 0x00010000u, 0x04, t += 5000);
    CHECK_EQ("mmc aborted: the card still sends", ng_mmc_read(&m, 0x20), 0x00000B00u);
    command(&m, 12, 0, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 13, 0x00010000u, 0x04, t += 5000);
    CHECK_EQ("mmc aborted: stopped", ng_mmc_read(&m, 0x20), 0x00000900u);

    /* Out of range, and a write-protected card. */
    data_command(&m, 17, 1024 * 512, 512, 0x20, t += 5000);
    CHECK_EQ("mmc read out of range", ng_mmc_read(&m, 0x20), 0x80000900u);
    CHECK_EQ("mmc refused: not busy", ng_mmc_read(&m, 0x18) & 0x4u, 0);
    {
        NgMmc p;
        ng_mmc_reset(&p);
        ng_mmc_insert(&p, card, 1024, cid, 1);
        CHECK_EQ("mmc csd write-protected", bits(p.csd, 12, 12), 1);
        CHECK_EQ("mmc csd protected crc", p.csd[15], ng_crc7_byte(p.csd, 15));
        CHECK_EQ("mmc protected flag", p.read_only, 1);
        /* GD1DRV.ldd's sorting (mmc.h): a ROM card, as a retail game card. */
        CHECK_EQ("mmc protected: rom card", ng_mmc_csd_ccc(p.csd) & 0x214u, 0x004u);
        ng_mmc_insert(&p, card, 1024, cid, 0);
        CHECK_EQ("mmc writable: read/write card", ng_mmc_csd_ccc(p.csd) & 0x214u, 0x014u);
    }
    {
        /* A real card's CSD and OCR: its size (at most the blocks there
           are), its protection; read_only makes the CSD say so. */
        NgMmc p;
        u8 real[16];
        ng_mmc_reset(&p);
        ng_mmc_insert(&p, card, 1024, cid, 0);
        memcpy(real, p.csd, 16);
        CHECK_EQ("mmc csd blocks", ng_mmc_csd_blocks(real), 1024);
        ng_mmc_card_registers(&p, NULL, 0x80FF8080u, 0);
        CHECK_EQ("mmc own ocr", p.ocr, 0x80FF8080u);
        CHECK_EQ("mmc csd kept", memcmp(p.csd, real, 16), 0);
        real[6] = (u8)(real[6] & ~3u); /* C_SIZE 2047 -> 1023 + its low bits */
        real[7] = 0x3F;
        real[15] = ng_crc7_byte(real, 15);
        ng_mmc_card_registers(&p, real, 0, 0);
        CHECK_EQ("mmc real csd size", p.blocks, ng_mmc_csd_blocks(real) < 1024u ? ng_mmc_csd_blocks(real) : 1024u);
        CHECK_EQ("mmc real csd writable", p.read_only, 0);
        ng_mmc_card_registers(&p, real, 0, 1);
        CHECK_EQ("mmc real csd made protected", ng_mmc_csd_protected(p.csd), 1);
        CHECK_EQ("mmc real csd protected crc", p.csd[15], ng_crc7_byte(p.csd, 15));
        CHECK_EQ("mmc real csd read-only", p.read_only, 1);
        real[14] |= 0x20; /* PERM_WRITE_PROTECT */
        real[15] = ng_crc7_byte(real, 15);
        ng_mmc_card_registers(&p, real, 0, 0);
        CHECK_EQ("mmc perm protected", p.read_only, 1);
        CHECK_EQ("mmc perm csd unchanged", memcmp(p.csd, real, 16), 0);
        p.blocks = 0;
        real[6] = 0xFF;
        real[7] = 0xFF; /* larger than the data: the data's size */
        ng_mmc_card_registers(&p, real, 0, 0);
        CHECK_EQ("mmc csd larger than data", p.blocks, 1024);
    }
    m.read_only = 1;
    data_command(&m, 24, 0, 512, 0x14, t += 5000);
    CHECK_EQ("mmc write protected", ng_mmc_read(&m, 0x20), 0x04000900u);
    CHECK_EQ("mmc protected no data", ng_mmc_data_ready(&m, NG_MMC_WRITE), 0);
}

/* A block that starts at an unaligned address ends with the card. */
static void test_mmc_end(void)
{
    static u8 card[1024 * 512 + 4];
    static const u8 cid[16] = { 0 };
    const u32 size = 1024 * 512;
    NgMmc m;
    u32 i;
    u64 t = 1000;
    memset(card, 0x5A, sizeof card);
    ng_mmc_reset(&m);
    ng_mmc_insert(&m, card, 1024, cid, 0);
    command(&m, 0, 0, 0x00, t += 5000);
    command(&m, 1, 0x80008000u, 0x48, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 2, 0, 0x0C, t += 5000);
    for (i = 0; i < 4; i++) {
        (void)ng_mmc_read(&m, 0x20);
    }
    command(&m, 3, 0x00010000u, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 7, 0x00010000u, 0x04, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    data_command(&m, 17, size - 1, 512, 0x20, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    t = settle(&m, t);
    CHECK_EQ("mmc last byte alone", ng_mmc_read(&m, 0x24), 0x5A);
    CHECK_EQ("mmc read ends there", ng_mmc_data_ready(&m, NG_MMC_READ), 0);
    t = settle(&m, t);
    data_command(&m, 24, size - 1, 512, 0x14, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    ng_mmc_write(&m, 0x24, 0x11223344u, t);
    CHECK_EQ("mmc last byte written", card[size - 1], 0x44);
    CHECK_EQ("mmc nothing after the card", card[size], 0x5A);
}

/* Ticks of 26 MHz from the start of a transfer of one block until the bus is
 * idle again; the port moves its bytes at the bus's speed, as the DMA does. */
static u32 block_ticks(NgMmc *m, int write, u32 addr, u64 *t)
{
    u64 start = *t += 5000, now;
    u32 i;
    ng_mmc_write(m, 0x1C, write ? 24 : 17, start);
    ng_mmc_write(m, 0x20, addr, start);
    ng_mmc_write(m, 0x08, 512, start);
    ng_mmc_write(m, 0x04, write ? 0x15 : 0x21, start);
    now = start;
    while (!ng_mmc_data_ready(m, write ? NG_MMC_WRITE : NG_MMC_READ)) {
        now = ng_mmc_next_event(m);
        ng_mmc_advance(m, now);
    }
    for (i = 0; i < 128; i++) {
        if (write) {
            ng_mmc_write(m, 0x24, i, now);
        } else {
            (void)ng_mmc_read(m, 0x24);
        }
    }
    now += 4096u * 12u;
    *t = settle(m, now);
    return (u32)((*t - start) / 4u);
}

static int within(u32 v, u32 want, u32 permille)
{
    u32 d = v > want ? v - want : want - v;
    return (u64)d * 1000u <= (u64)want * permille;
}

/* [DEV] The times a phone and its card take (device/ngbench/tests/mmcbench.c). */
static void test_mmc_times(void)
{
    static u8 card[1024 * 512];
    static const u8 cid[16] = { 0 };
    NgMmc m;
    u32 i;
    u64 t = 1000;
    ng_mmc_reset(&m);
    ng_mmc_insert(&m, card, 1024, cid, 0);
    command(&m, 0, 0, 0x00, t += 5000);
    command(&m, 1, 0x80008000u, 0x48, t += 5000);
    (void)ng_mmc_read(&m, 0x20);
    command(&m, 2, 0, 0x0C, t += 5000);
    for (i = 0; i < 4; i++) {
        (void)ng_mmc_read(&m, 0x20);
    }
    command(&m, 3, 0x00010000u, 0x04, t += 5000);
    command(&m, 7, 0x00010000u, 0x04, t += 5000);
    ng_mmc_write(&m, 0x1C, 13, t += 5000);
    ng_mmc_write(&m, 0x20, 0x00010000u, t);
    ng_mmc_write(&m, 0x04, 0x05, t);
    CHECK_EQ("mmc time: a response, 330 ticks", within((u32)(ng_mmc_next_event(&m) - t) / 4u, 330, 10), 1);
    t = settle(&m, t);
    m.cpu_hz = 104000000u;
    m.clk_hz = 26000000u;
    ng_mmc_write(&m, 0x04, 0x05, t += 5000);
    CHECK_EQ("mmc time: at 26 MHz, 122 ticks", within((u32)(ng_mmc_next_event(&m) - t) / 4u, 122, 10), 1);
    t = settle(&m, t);
    m.clk_hz = 26000000u / 3u;
    CHECK_EQ("mmc time: read elsewhere", within(block_ticks(&m, 0, 0x10000, &t), 18472, 10), 1);
    CHECK_EQ("mmc time: read near it", within(block_ticks(&m, 0, 0x1FE00, &t), 15769, 10), 1);
    CHECK_EQ("mmc time: read over the 64 KB", within(block_ticks(&m, 0, 0x20000, &t), 18472, 10), 1);
    CHECK_EQ("mmc time: write elsewhere", within(block_ticks(&m, 1, 0x10000, &t), 598000, 10), 1);
    CHECK_EQ("mmc time: write near it", within(block_ticks(&m, 1, 0x1FE00, &t), 20368, 10), 1);
    CHECK_EQ("mmc time: write over the 64 KB", within(block_ticks(&m, 1, 0x20000, &t), 598000, 10), 1);
}

/* The CSD of cards up to 2 GB gives their size. */
static void test_mmc_sizes(void)
{
    static u8 none[512];
    static const u8 cid[16] = { 0 };
    NgMmc m;
    u32 blocks;
    for (blocks = 65536u; blocks <= 4194304u; blocks *= 2u) {
        ng_mmc_reset(&m);
        ng_mmc_insert(&m, none, blocks, cid, 0);
        CHECK_EQ("mmc size", m.blocks, blocks);
        CHECK_EQ("mmc size in the csd", ng_mmc_csd_blocks(m.csd), blocks);
    }
}

void test_mmc(void)
{
    NgMmc m;
    u32 st;
    int i;

    /* Empty slot: a command with a response times out. */
    ng_mmc_reset(&m);
    CHECK_EQ("mmc idle", ng_mmc_next_event(&m) == ~(u64)0, 1);
    CHECK_EQ("mmc cmd idle line", ng_mmc_line(&m, NG_MMC_SRC_CMD_IDLE), 1);
    ng_mmc_write(&m, 0x1C, 1, 100);
    ng_mmc_write(&m, 0x04, 0x49, 100);
    CHECK_EQ("mmc start reads 0", ng_mmc_read(&m, 0x04) & 1u, 0);
    CHECK_EQ("mmc busy", ng_mmc_read(&m, 0x18) & 8u, 8);
    CHECK_EQ("mmc not idle", ng_mmc_line(&m, NG_MMC_SRC_CMD_IDLE), 0);
    ng_mmc_advance(&m, ng_mmc_next_event(&m) - 1);
    CHECK_EQ("mmc still busy", ng_mmc_read(&m, 0x18) & 8u, 8);
    ng_mmc_advance(&m, ng_mmc_next_event(&m));
    st = ng_mmc_read(&m, 0x18);
    CHECK_EQ("mmc empty: timeout", st & 0x148u, 0x40);

    /* A card: CMD0, CMD1 (R3), CMD2 (R2), CMD3 (R1), CMD9 (R2). */
    ng_mmc_reset(&m);
    m.present = 1;
    for (i = 0; i < 16; i++) {
        m.cid[i] = (u8)(0x10 + i);
        m.csd[i] = (u8)(0x80 + i);
    }
    st = command(&m, 0, 0, 0x00, 1000);
    CHECK_EQ("mmc cmd0 no response", st & 0x148u, 0);
    st = command(&m, 1, 0x80008000u, 0x48, 5000);
    CHECK_EQ("mmc cmd1 response", st & 0x148u, 0x100);
    CHECK_EQ("mmc cmd1 ready line", ng_mmc_line(&m, NG_MMC_SRC_CMD_RDY), 1);
    CHECK_EQ("mmc ocr", ng_mmc_read(&m, 0x20), 0x80FF8000u);
    CHECK_EQ("mmc ocr read clears", ng_mmc_read(&m, 0x18) & 0x100u, 0);
    st = command(&m, 2, 0, 0x0C, 10000);
    /* busy until the R2 has been read */
    CHECK_EQ("mmc cmd2 response", st & 0x148u, 0x108);
    CHECK_EQ("mmc cid word 0", ng_mmc_read(&m, 0x20), 0x10111213u);
    CHECK_EQ("mmc cid word 1", ng_mmc_read(&m, 0x20), 0x14151617u);
    CHECK_EQ("mmc cid word 2", ng_mmc_read(&m, 0x20), 0x18191A1Bu);
    CHECK_EQ("mmc cid word 3", ng_mmc_read(&m, 0x20), 0x1C1D1E1Fu);
    st = command(&m, 3, 0x00010000u, 0x04, 15000);
    CHECK_EQ("mmc cmd3 response", st & 0x148u, 0x100);
    (void)ng_mmc_read(&m, 0x20);
    st = command(&m, 9, 0x00010000u, 0x0C, 20000);
    CHECK_EQ("mmc cmd9 response", st & 0x148u, 0x108);
    CHECK_EQ("mmc csd word 0", ng_mmc_read(&m, 0x20), 0x80818283u);
    /* CMD9 to another address is not answered. */
    for (i = 0; i < 3; i++) {
        (void)ng_mmc_read(&m, 0x20);
    }
    st = command(&m, 9, 0x00020000u, 0x0C, 25000);
    CHECK_EQ("mmc cmd9 wrong rca", st & 0x148u, 0x40);
    test_mmc_data();
    test_mmc_end();
    test_mmc_times();
    test_mmc_sizes();
}
