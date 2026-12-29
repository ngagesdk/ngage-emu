/* ngage-emu: the MMC host controller and the card in the slot. See mmc.h. */
#include "mmc.h"
#include "mmccid.h"

#include "log.h"

#include <string.h>

#define R_CTRL   (0x04u >> 2)
#define R_STATUS (0x18u >> 2)
#define R_CMD    (0x1Cu >> 2)
#define R_ARG    (0x20u >> 2)
#define R_DCTRL  (0x08u >> 2)
#define R_DATA   (0x24u >> 2)

#define CTRL_START 0x01u
#define CTRL_ABORT 0x02u /* ends a data transfer: data busy reads 0 after it [DEV] */
#define FMT_NONE   0u
#define FMT_R1     1u
#define FMT_R3     2u
#define FMT_R2     3u
#define FMT_R1B    4u
/* [ROM] The data commands' types (epbus.dll 0x503F4B48-0x503F4B84, the
 * request's mode and direction): 5 and 8 start a transfer with a command
 * (answered with an R1), 6 and 9 move the next block of a multiple-block
 * transfer (no command), 7 and 10 stop it with the command in +1C (CMD12);
 * 5-7 towards the card, 8-10 from it. 7 and 10 move one more block before
 * the command goes out: the driver sets the block's length in +08 for them
 * as for 6 and 9 (0x503F4C74). */
#define FMT_WRITE      5u
#define FMT_NEXT_WRITE 6u /* the next block, no command */
#define FMT_STOP_WRITE 7u /* the last block, then the command (CMD12) */
#define FMT_READ       8u
#define FMT_NEXT_READ  9u
#define FMT_STOP_READ  10u

#define ST_DATA_BUSY 0x004u
#define ST_CMD_BUSY  0x008u
#define ST_DATA_RDY  0x010u /* the port has data, or takes some [DEV] */
#define ST_TIMEOUT   0x040u
#define ST_RESP      0x100u

/* Times, all measured on a phone with its own 32 MB card [DEV: ngbench
 * mmcbench.c, HARDWARE.md "Memory card"]: in clocks of the card's bus where they
 * follow it, else in ns. The card's own times differ from card to card; every
 * card here has those of that one.
 *   A command, start to response: 104 clocks (a 48-bit command, 8 of
 * turn-round, a 48-bit response) and 0.7 us of the controller. */
#define CMD_CLOCKS 104u
#define CMD_NS     700u

/* An R2 has 88 bits more [DOC], and is readable word by word as it arrives
 * [HYP]: response ready comes this long before the bus is idle. epbus.dll
 * waits for either before each word and gives up if idle came without ready
 * (0x503F49F4); it reads the last word after idle. Its interrupt and thread
 * latency is thousands of cycles once memory stalls are counted (arm915t.c),
 * more than a response's time on the bus, so the controller cannot go idle
 * while it has words for the driver to wait on: [HYP] the bus goes idle once
 * the tail has passed and all but the last word have been read. */
#define R2_TAIL_CLOCKS 88u

/* From the response to a read block's first byte: in the 64 KB of the card
 * the last read was in, and elsewhere. The next block of a transfer follows
 * after some clocks only. */
#define AREA_SHIFT       16
#define READ_NEAR_NS     118600u
#define READ_FAR_NS      222600u
#define READ_NEXT_CLOCKS 25u
/* After a read block's last byte, its CRC and end bit. */
#define READ_TAIL_CLOCKS 18u

/* After a block is written: its CRC and the card's answer, and then the card
 * stores it and holds the bus busy: a single block, what a multiple-block
 * write left after its CMD12 (whether 2 blocks or 4), and longer for the
 * first write to another 64 KB of the card. Between the blocks of a transfer
 * it stores nothing. */
#define WRITE_TAIL_CLOCKS 50u
#define PROG_NS           292000u
#define PROG_MULTI_NS     815000u
#define PROG_FAR_NS       22200000u
#define NO_AREA           0xFFFFFFFFu

/* 2 GB, the most byte addresses reach on a card. */
#define MAX_BLOCKS 0x400000u

/* R1 card status error bits. */
#define CS_OUT_OF_RANGE 0x80000000u
#define CS_WP_VIOLATION 0x04000000u

/* Card states (MMC spec 3.x, card status bits 12-9). */
enum
{
    ST_IDLE,
    ST_READY,
    ST_IDENT,
    ST_STBY,
    ST_TRAN,
    ST_DATA,
    ST_RCV,
    ST_PRG,
    ST_DIS
};

void ng_mmc_reset(NgMmc *m)
{
    memset(m, 0, sizeof *m);
    /* [DEV] A phone reads +00 as 0x00A500A5 (ngpeek); nothing in the ROM
     * writes it. [HYP] An identification word, read-only. */
    m->reg[0] = 0x00A500A5u;
    m->ocr = 0x80FF8000u; /* powered up, 2.7-3.6 V */
    m->read_area = m->write_area = NO_AREA;
}

/* Sets bits hi..lo (counted from 0 = the CRC's end bit) of a 128-bit
 * register held most significant byte first. */
static void reg_bits(u8 *r, int hi, int lo, u32 v)
{
    int b;
    for (b = lo; b <= hi; b++, v >>= 1) {
        u8 mask = (u8)(1u << (b & 7));
        if (v & 1u) {
            r[15 - b / 8] |= mask;
        } else {
            r[15 - b / 8] &= (u8)~mask;
        }
    }
}

void ng_mmc_insert(NgMmc *m, u8 *data, u32 blocks, const u8 cid[16], int read_only)
{
    u32 mult = 0, len = 9, size = blocks;
    u8 *c = m->csd;
    /* Capacity = (C_SIZE + 1) x 2^(C_SIZE_MULT + 2) blocks, C_SIZE up to
       4095 and C_SIZE_MULT up to 7, which is 1 GB of 512-byte blocks: a
       2 GB card gives its size in blocks of 1024 (READ_BL_LEN 10). */
    while (size > 4096u && mult < 7u) {
        size >>= 1;
        mult++;
    }
    size >>= 2;
    if (size > 4096u) {
        size >>= 1;
        len = 10;
    }
    if (size > 4096u) {
        size = 4096u; /* byte addresses go no further than 2 GB */
    }
    m->present = 1;
    m->state = ST_IDLE;
    m->ext_read = 0;
    m->read_area = m->write_area = NO_AREA;
    m->data = data;
    m->data_blocks = blocks;
    m->ocr = 0x80FF8000u;
    m->blocks = size << (mult + 2 + len - 9u);
    m->read_only = read_only;
    memcpy(m->cid, cid, 16);
    memset(c, 0, 16);
    /* CSD, MultiMediaCard system specification 3.x 5.3. */
    reg_bits(c, 127, 126, 2);    /* CSD_STRUCTURE 1.2 */
    reg_bits(c, 125, 122, 3);    /* SPEC_VERS 3.x */
    reg_bits(c, 119, 112, 0x26); /* TAAC 1.5 ms */
    reg_bits(c, 103, 96, 0x2A);  /* TRAN_SPEED 20 MHz */
    /* CCC: classes 0, 2, 4-7; a write-protected card is a ROM card, as a
     * retail game card is: classes 0 and 2, no block write (the phone's
     * GD1DRV.ldd tells games a ROM card by that, see mmc.h). */
    reg_bits(c, 95, 84, read_only ? NG_MMC_CCC_ROM : 0x0F5u);
    reg_bits(c, 83, 80, len);                 /* READ_BL_LEN 512 or 1024 */
    reg_bits(c, 79, 79, 1);                   /* READ_BL_PARTIAL */
    reg_bits(c, 73, 62, size - 1);            /* C_SIZE */
    reg_bits(c, 61, 50, 0xFFF);               /* VDD currents: the most */
    reg_bits(c, 49, 47, mult);                /* C_SIZE_MULT */
    reg_bits(c, 46, 37, 0x3FF);               /* ERASE_GRP_SIZE, _MULT */
    reg_bits(c, 36, 32, 0x1F);                /* WP_GRP_SIZE */
    reg_bits(c, 28, 26, 2);                   /* R2W_FACTOR 4 */
    reg_bits(c, 25, 22, len);                 /* WRITE_BL_LEN, the same */
    reg_bits(c, 12, 12, read_only ? 1u : 0u); /* TMP_WRITE_PROTECT */
    c[15] = ng_crc7_byte(c, 15);
}

/* Bits hi..lo of a 128-bit register held most significant byte first. */
static u32 get_bits(const u8 *r, int hi, int lo)
{
    u32 v = 0;
    int b;
    for (b = hi; b >= lo; b--) {
        v = v << 1 | ((r[15 - b / 8] >> (b & 7)) & 1u);
    }
    return v;
}

u32 ng_mmc_csd_blocks(const u8 csd[16])
{
    u64 n = (u64)(get_bits(csd, 73, 62) + 1u) << (get_bits(csd, 49, 47) + 2u);
    u32 bl = get_bits(csd, 83, 80);
    n = bl >= 9u ? n << (bl - 9u) : n >> (9u - bl);
    return n > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)n;
}

u32 ng_mmc_csd_ccc(const u8 csd[16]) { return get_bits(csd, 95, 84); }

int ng_mmc_csd_protected(const u8 csd[16])
{
    return (int)get_bits(csd, 13, 12) != 0;
}

void ng_mmc_card_registers(NgMmc *m, const u8 csd[16], u32 ocr, int read_only)
{
    if (csd) {
        u32 n;
        memcpy(m->csd, csd, 16);
        if (read_only && !ng_mmc_csd_protected(m->csd)) {
            reg_bits(m->csd, 12, 12, 1u);
            m->csd[15] = ng_crc7_byte(m->csd, 15);
        }
        n = ng_mmc_csd_blocks(m->csd);
        m->blocks = n < m->data_blocks ? n : m->data_blocks;
        if (m->blocks > MAX_BLOCKS) {
            m->blocks = MAX_BLOCKS;
        }
        m->read_only = ng_mmc_csd_protected(m->csd);
    }
    if (ocr) {
        m->ocr = ocr;
    }
}

static void cmd_reset(NgMmc *m)
{
    m->status &= ~(ST_CMD_BUSY | ST_TIMEOUT | ST_RESP | 0x002u | 0x200u);
    m->resp_n = m->resp_i = 0;
    m->done_at = m->idle_at = 0;
    m->r2_tail_done = 0;
}

/* CPU cycles of n clocks of the card's bus, and of n ns. */
static u64 bus_cycles(const NgMmc *m, u32 n)
{
    u32 hz = m->clk_hz ? m->clk_hz : 26000000u / 3u;
    return ((u64)n * (m->cpu_hz ? m->cpu_hz : 104000000u) + hz - 1u) / hz;
}

static u64 ns_cycles(const NgMmc *m, u32 n)
{
    return (u64)n * ((m->cpu_hz ? m->cpu_hz : 104000000u) / 1000u) / 1000000u;
}

static u64 command_cycles(const NgMmc *m) { return bus_cycles(m, CMD_CLOCKS) + ns_cycles(m, CMD_NS); }

/* The controller drops its transfer; the card stays in the state it is in. */
static void data_abort(NgMmc *m)
{
    m->data_dir = 0;
    m->data_left = 0;
    m->multi = 0;
    m->stop = m->moved = 0;
    m->data_at = m->tail_at = 0;
    m->status &= ~ST_DATA_BUSY;
}

/* Ends the data transfer: the card is back in the transfer state. */
static void data_end(NgMmc *m)
{
    data_abort(m);
    if (m->state == ST_DATA || m->state == ST_RCV || m->state == ST_PRG) {
        m->state = ST_TRAN;
    }
}

/* Bytes the card has. A transfer ends there also when it began at an address
 * that is no multiple of four. */
static u32 card_bytes(const NgMmc *m) { return m->blocks * NG_MMC_BLOCK; }

/* [HYP] The data port gives the card's bytes four at a time, the first
 * in the low byte, so that a DMA copy to memory keeps their order. */
static u32 data_read(NgMmc *m)
{
    u32 v = 0;
    int i;
    if (m->data_dir != NG_MMC_READ || !m->data_left || m->data_at) {
        return 0;
    }
    for (i = 0; i < 4 && m->data_left && m->data_addr < card_bytes(m); i++) {
        v |= (u32)m->data[m->data_addr++] << (8 * i);
        m->data_left--;
        m->bytes_read++;
    }
    if (m->data_addr >= card_bytes(m)) {
        m->data_left = 0; /* the end of the card */
        m->multi = 0;
    }
    if (!m->data_left) {
        m->moved = 1;
    }
    return v;
}

static void data_write(NgMmc *m, u32 v)
{
    int i;
    if (m->data_dir != NG_MMC_WRITE || !m->data_left) {
        return;
    }
    for (i = 0; i < 4 && m->data_left && m->data_addr < card_bytes(m); i++) {
        m->data[m->data_addr++] = (u8)(v >> (8 * i));
        m->data_left--;
        m->bytes_written++;
    }
    if (m->data_addr >= card_bytes(m)) {
        m->data_left = 0;
        m->multi = 0;
    }
    if (!m->data_left) {
        m->moved = 1;
    }
}

u32 ng_mmc_read(NgMmc *m, u32 off)
{
    unsigned r = (off >> 2) & (NG_MMC_REGS - 1);
    switch (r) {
    case R_CTRL:
        return m->reg[R_CTRL] & ~CTRL_START;
    case R_STATUS:
        return m->status |
               (ng_mmc_data_ready(m, NG_MMC_READ) || ng_mmc_data_ready(m, NG_MMC_WRITE) ? ST_DATA_RDY : 0u);
    case R_ARG:
        if (m->resp_i < m->resp_n) {
            u32 v = m->resp[m->resp_i++];
            if (m->resp_i == m->resp_n) {
                m->status &= ~ST_RESP;
            }
            if (m->r2_tail_done && m->resp_i + 1 >= m->resp_n) {
                m->r2_tail_done = 0;
                m->status &= ~ST_CMD_BUSY;
            }
            return v;
        }
        return 0;
    case R_DATA:
        return data_read(m);
    default:
        return m->reg[r];
    }
}

void ng_mmc_contact(NgMmc *m, int closed)
{
    if (m->open == !closed) {
        return;
    }
    m->open = !closed;
    m->state = ST_IDLE;
    m->ext_read = 0;
}

void ng_mmc_supply(NgMmc *m, int on)
{
    if (m->off == !on) {
        return;
    }
    m->off = !on;
    m->state = ST_IDLE;
    m->ext_read = 0;
}

/* The next block of an open multiple-block transfer. */
static void next_block(NgMmc *m, u64 now)
{
    m->data_left = m->reg[R_DCTRL];
    m->status |= ST_DATA_BUSY;
    if (m->data_dir == NG_MMC_READ) {
        m->data_at = now + bus_cycles(m, READ_NEXT_CLOCKS);
    }
}

/* CPU cycles the card takes to store what it was sent, ns of them if it is
 * in the 64 KB the last write was in. */
static u64 program(NgMmc *m, u32 ns)
{
    u32 area = (m->data_addr - 1u) >> AREA_SHIFT, was = m->write_area;
    m->write_area = area;
    return ns_cycles(m, area == was ? ns : ns + PROG_FAR_NS);
}

void ng_mmc_write(NgMmc *m, u32 off, u32 v, u64 now)
{
    unsigned r = (off >> 2) & (NG_MMC_REGS - 1);
    if (r == R_STATUS) {
        return;
    }
    if (r == R_DATA) {
        data_write(m, v);
        return;
    }
    m->reg[r] = v;
    if (r != R_CTRL) {
        return;
    }
    cmd_reset(m);
    if (!(v & CTRL_START)) {
        if (v & CTRL_ABORT) {
            data_abort(m);
        }
        return;
    }
    if (((v >> 2) & 15u) == FMT_NEXT_WRITE || ((v >> 2) & 15u) == FMT_NEXT_READ) {
        /* The next block of an open multiple-block transfer: no command
           goes to the card, nothing answers [ROM: epbus.dll expects no
           response for these, 0x503F4F78]. */
        int dir = ((v >> 2) & 15u) == FMT_NEXT_READ ? NG_MMC_READ : NG_MMC_WRITE;
        if (m->multi && m->data_dir == dir && !m->data_left) {
            next_block(m, now);
        }
        return;
    }
    if (((v >> 2) & 15u) == FMT_STOP_WRITE || ((v >> 2) & 15u) == FMT_STOP_READ) {
        /* The last block of an open multiple-block transfer, then the
           command (CMD12). Without one open, only the command. */
        int dir = ((v >> 2) & 15u) == FMT_STOP_READ ? NG_MMC_READ : NG_MMC_WRITE;
        if (m->multi && m->data_dir == dir && !m->data_left && m->reg[R_DCTRL]) {
            next_block(m, now);
            m->stop = 1;
            return;
        }
    }
    m->status |= ST_CMD_BUSY;
    if (((v >> 2) & 15u) == FMT_WRITE || ((v >> 2) & 15u) == FMT_READ) {
        m->status |= ST_DATA_BUSY; /* [DEV] once the command has gone out, before the response */
    }
    m->done_at = now + command_cycles(m);
}

/* The card's status word for an R1 response. */
static u32 card_status(const NgMmc *m)
{
    /* state, READY_FOR_DATA unless programming */
    return ((u32)m->state << 9) | (m->state == ST_PRG ? 0u : 0x100u);
}

static void put_r2(NgMmc *m, const u8 *reg)
{
    int i;
    for (i = 0; i < 4; i++) {
        m->resp[i] = (u32)reg[4 * i] << 24 | (u32)reg[4 * i + 1] << 16 | (u32)reg[4 * i + 2] << 8 | reg[4 * i + 3];
    }
    m->resp_n = 4;
}

static void put_word(NgMmc *m, u32 w)
{
    m->resp[0] = w;
    m->resp_n = 1;
}

/* The card's answer to command idx; 0 if it does not answer. */
static int card_command(NgMmc *m, unsigned idx, u32 arg, u64 now)
{
    if (!m->present || m->open || m->off) {
        return 0;
    }
    switch (idx) {
    case 0:
        m->state = ST_IDLE;
        return 0;
    case 1: /* SEND_OP_COND: OCR, powered up, 2.7-3.6 V */
        if (m->state != ST_IDLE && m->state != ST_READY) {
            return 0;
        }
        m->state = ST_READY;
        put_word(m, m->ocr);
        return 1;
    case 2: /* ALL_SEND_CID */
        if (m->state != ST_READY) {
            return 0;
        }
        m->state = ST_IDENT;
        put_r2(m, m->cid);
        return 1;
    case 3: /* SET_RELATIVE_ADDR */
        if (m->state != ST_IDENT) {
            return 0;
        }
        put_word(m, card_status(m));
        m->rca = (u16)(arg >> 16);
        m->state = ST_STBY;
        return 1;
    default:
        break;
    }
    /* Addressed commands from here on. */
    if (m->state < ST_STBY) {
        return 0;
    }
    switch (idx) {
    case 7: /* SELECT/DESELECT_CARD */
        put_word(m, card_status(m));
        m->state = (u16)(arg >> 16) == m->rca && m->rca ? ST_TRAN : ST_STBY;
        return 1;
    case 9: /* SEND_CSD */
        if ((u16)(arg >> 16) != m->rca || m->state != ST_STBY) {
            return 0;
        }
        put_r2(m, m->csd);
        return 1;
    case 10: /* SEND_CID */
        if ((u16)(arg >> 16) != m->rca || m->state != ST_STBY) {
            return 0;
        }
        put_r2(m, m->cid);
        return 1;
    case 13: /* SEND_STATUS */
        if ((u16)(arg >> 16) != m->rca) {
            return 0;
        }
        put_word(m, card_status(m));
        return 1;
    case 15: /* GO_INACTIVE_STATE */
        m->state = ST_IDLE;
        m->present = 0;
        return 0;
    case 16: /* SET_BLOCKLEN */
        put_word(m, card_status(m));
        return 1;
    case 12: /* STOP_TRANSMISSION */
        put_word(m, card_status(m));
        if (m->state == ST_RCV) {  /* busy until what it has is programmed */
            m->resp[0] &= ~0x100u; /* [DEV] 0xC00: not ready for data */
            data_abort(m);
            m->state = ST_PRG;
            m->status |= ST_DATA_BUSY;
            m->prog_at = now + program(m, PROG_MULTI_NS);
        } else if (m->state == ST_DATA) {
            data_end(m);
        }
        return 1;
    case 17: /* READ_SINGLE_BLOCK */
    case 18: /* READ_MULTIPLE_BLOCK */
    case 24: /* WRITE_BLOCK */
    case 25: /* WRITE_MULTIPLE_BLOCK */
        if (m->state != ST_TRAN) {
            put_word(m, card_status(m) | 0x00400000u); /* ILLEGAL_COMMAND */
            return 1;
        }
        if (arg >= card_bytes(m)) {
            put_word(m, card_status(m) | CS_OUT_OF_RANGE);
            return 1;
        }
        if (idx >= 24 && m->read_only) {
            put_word(m, card_status(m) | CS_WP_VIOLATION);
            return 1;
        }
        put_word(m, card_status(m));
        m->data_addr = arg;
        m->data_left = m->reg[R_DCTRL];
        m->data_dir = idx >= 24 ? NG_MMC_WRITE : NG_MMC_READ;
        m->multi = idx == 18 || idx == 25;
        m->state = idx >= 24 ? ST_RCV : ST_DATA;
        m->status |= ST_DATA_BUSY;
        if (idx < 24) {
            u32 area = arg >> AREA_SHIFT;
            m->data_at = now + ns_cycles(m, area == m->read_area ? READ_NEAR_NS : READ_FAR_NS);
            m->read_area = area;
        }
        return 1;
    default:
        return 0;
    }
}

/* The data port has moved a block's last byte. */
static void block_moved(NgMmc *m, u64 now)
{
    m->moved = 0;
    if (m->data_dir == NG_MMC_READ) {
        m->tail_at = now + bus_cycles(m, READ_TAIL_CLOCKS);
    } else if (m->stop) { /* the stop command goes out; what then is stored holds the bus */
        m->stop = 0;
        m->status |= ST_CMD_BUSY;
        m->done_at = now + command_cycles(m);
    } else if (m->multi) {
        m->prog_at = now + bus_cycles(m, WRITE_TAIL_CLOCKS);
    } else {
        /* [DEV] The controller stays busy until the card has stored the
           block, as the driver finds on its next command (0x503F41E0). */
        m->data_dir = 0;
        m->state = ST_PRG;
        m->prog_at = now + bus_cycles(m, WRITE_TAIL_CLOCKS) + program(m, PROG_NS);
    }
}

void ng_mmc_advance(NgMmc *m, u64 now)
{
    u32 ctrl = m->reg[R_CTRL];
    unsigned fmt = (ctrl >> 2) & 15u;
    if (m->moved) {
        block_moved(m, now);
    }
    if (m->data_at && now >= m->data_at) {
        m->data_at = 0; /* the block's first byte */
    }
    if (m->tail_at && now >= m->tail_at) {
        m->tail_at = 0;
        if (m->stop) { /* [DEV] CMD12's response comes with the block's end */
            m->stop = 0;
            m->done_at = now;
        } else if (m->multi) {
            m->status &= ~ST_DATA_BUSY; /* stays open for the next block */
        } else {
            data_end(m);
        }
    }
    if (m->idle_at && now >= m->idle_at) {
        m->idle_at = 0;
        if (m->resp_i + 1 < m->resp_n) {
            m->r2_tail_done = 1; /* idle when all but the last word are read */
        } else {
            m->status &= ~ST_CMD_BUSY;
        }
    }
    if (m->prog_at && now >= m->prog_at) {
        m->prog_at = 0;
        if (m->state == ST_PRG) {
            data_end(m);
        } else if (!m->data_left) {
            m->status &= ~ST_DATA_BUSY; /* ready for the next block */
        }
    }
    if (!m->done_at || now < m->done_at) {
        return;
    }
    m->done_at = 0;
    m->commands++;
    m->status &= ~ST_CMD_BUSY;
    m->resp_n = m->resp_i = 0;
    m->r2_tail_done = 0;
    if (card_command(m, m->reg[R_CMD] & 0x3Fu, m->reg[R_ARG], now) && fmt != FMT_NONE) {
        if (fmt == FMT_WRITE || fmt == FMT_READ) {
            if (!m->data_dir) {
                m->status &= ~ST_DATA_BUSY; /* [HYP] the card refused */
            } else if (m->data_dir != (fmt == FMT_READ ? NG_MMC_READ : NG_MMC_WRITE)) {
                m->data_dir = 0; /* [DEV] the wrong way round: nothing comes, busy for good */
            }
        }
        m->status |= ST_RESP;
        if (fmt == FMT_R2) {
            m->status |= ST_CMD_BUSY;
            m->idle_at = now + bus_cycles(m, R2_TAIL_CLOCKS);
        }
    } else if (fmt != FMT_NONE) {
        m->status = (m->status & ~ST_DATA_BUSY) | ST_TIMEOUT;
    }
    ng_log(NG_LOG_DEBUG, "mmc: command %u (%08X), %s", (unsigned)(m->reg[R_CMD] & 0x3Fu),
           (unsigned)m->reg[R_ARG],
           (m->status & ST_RESP) ? "answered" : fmt != FMT_NONE ? "time-out"
                                                                : "no response");
}

int ng_mmc_card_command(NgMmc *m, unsigned idx, u32 arg, u8 out[17], u64 now)
{
    u32 keep[4];
    int keep_n = m->resp_n, keep_i = m->resp_i, len = 0, i;
    memcpy(keep, m->resp, sizeof keep);
    m->ext_read = 0; /* a command ends the other host's read */
    m->ext_commands++;
    if (idx >= 24 && idx <= 27) {
        return 0; /* [HYP] not from the DSP: refused as if no card answered */
    }
    if (card_command(m, idx, arg, now)) {
        if ((idx == 17 || idx == 18) && m->data_dir == NG_MMC_READ) {
            /* the transfer is the other host's: the phone's controller has none */
            m->data_dir = 0;
            m->data_left = 0;
            m->data_at = 0;
            m->status &= ~ST_DATA_BUSY;
            m->ext_addr = arg;
            m->ext_read = 1;
            if (idx == 17) {
                m->multi = 0;
                m->state = ST_TRAN; /* [HYP] back once the block is out */
            }
        }
        if (m->resp_n == 4) { /* R2: the register with its own CRC */
            out[0] = 0x3F;
            for (i = 0; i < 16; i++) {
                out[1 + i] = (u8)(m->resp[i / 4] >> (24 - 8 * (i % 4)));
            }
            len = 17;
        } else {
            u32 w = m->resp[0];
            out[0] = idx == 1 ? 0x3Fu : (u8)idx; /* R3 carries 111111b and no CRC */
            out[1] = (u8)(w >> 24);
            out[2] = (u8)(w >> 16);
            out[3] = (u8)(w >> 8);
            out[4] = (u8)w;
            out[5] = idx == 1 ? 0xFFu : ng_crc7_byte(out, 5);
            len = 6;
        }
    }
    memcpy(m->resp, keep, sizeof keep);
    m->resp_n = keep_n;
    m->resp_i = keep_i;
    return len;
}

int ng_mmc_card_read(NgMmc *m, u8 *out, int n)
{
    int i;
    for (i = 0; i < n && m->ext_read && m->ext_addr < m->blocks * NG_MMC_BLOCK; i++) {
        out[i] = m->data[m->ext_addr++];
    }
    m->ext_bytes += (u64)i;
    return i;
}

u64 ng_mmc_next_event(const NgMmc *m)
{
    u64 t = ~(u64)0;
    if (m->moved) {
        return 0; /* now */
    }
    if (m->done_at) {
        t = m->done_at;
    }
    if (m->idle_at && m->idle_at < t) {
        t = m->idle_at;
    }
    if (m->prog_at && m->prog_at < t) {
        t = m->prog_at;
    }
    if (m->data_at && m->data_at < t) {
        t = m->data_at;
    }
    if (m->tail_at && m->tail_at < t) {
        t = m->tail_at;
    }
    return t;
}

int ng_mmc_data_ready(const NgMmc *m, int dir)
{
    /* not while it answers a command or programs the last block */
    /* [HYP] With the contacts open no start bit or CRC status comes: the
     * transfer hangs. Which bit of +18 says so on a phone is not known. */
    return !m->open && !m->off && m->data_dir == dir && m->data_left && !(m->status & ST_CMD_BUSY) && !m->prog_at && !m->data_at;
}

int ng_mmc_line(const NgMmc *m, int id)
{
    switch (id) {
    case NG_MMC_SRC_DATA_IDLE:
        return !(m->status & ST_DATA_BUSY);
    case NG_MMC_SRC_DATA_RDY: /* [HYP] as the status bit */
        return ng_mmc_data_ready(m, NG_MMC_READ) || ng_mmc_data_ready(m, NG_MMC_WRITE);
    case NG_MMC_SRC_CMD_IDLE:
        return !(m->status & ST_CMD_BUSY);
    case NG_MMC_SRC_CMD_RDY:
        return (m->status & ST_RESP) != 0;
    default:
        return 0;
    }
}
