/* ngage-emu: the MMC host controller and the card in the slot. See mmc.h. */
#include "mmc.h"

#include "log.h"

#include <string.h>

#define R_CTRL   (0x04u >> 2)
#define R_STATUS (0x18u >> 2)
#define R_CMD    (0x1Cu >> 2)
#define R_ARG    (0x20u >> 2)

#define CTRL_START 0x01u
#define FMT_NONE   0u
#define FMT_R1     1u
#define FMT_R3     2u
#define FMT_R2     3u
#define FMT_R1B    4u

#define ST_DATA_BUSY 0x004u
#define ST_CMD_BUSY  0x008u
#define ST_TIMEOUT   0x040u
#define ST_RESP      0x100u

/* [HYP] How long a command takes, start to response, in CPU cycles. On a
 * real bus it is about 100 card clocks (command, turn-round, response);
 * the card clock set-up in +0C/+10/+14 is not understood yet. */
#define CMD_CYCLES 2000u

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
}

static void cmd_reset(NgMmc *m)
{
    m->status &= ~(ST_CMD_BUSY | ST_TIMEOUT | ST_RESP | 0x002u | 0x200u);
    m->resp_n = m->resp_i = 0;
    m->done_at = 0;
}

u32 ng_mmc_read(NgMmc *m, u32 off)
{
    unsigned r = (off >> 2) & (NG_MMC_REGS - 1);
    switch (r) {
    case R_CTRL:
        return m->reg[R_CTRL] & ~CTRL_START;
    case R_STATUS:
        return m->status;
    case R_ARG:
        if (m->resp_i < m->resp_n) {
            u32 v = m->resp[m->resp_i++];
            if (m->resp_i == m->resp_n) {
                m->status &= ~ST_RESP;
            }
            return v;
        }
        return 0;
    default:
        return m->reg[r];
    }
}

void ng_mmc_write(NgMmc *m, u32 off, u32 v, u64 now)
{
    unsigned r = (off >> 2) & (NG_MMC_REGS - 1);
    if (r == R_STATUS) {
        return;
    }
    m->reg[r] = v;
    if (r != R_CTRL) {
        return;
    }
    cmd_reset(m);
    if (!(v & CTRL_START)) {
        return;
    }
    m->status |= ST_CMD_BUSY;
    m->done_at = now + CMD_CYCLES;
}

/* The card's status word for an R1 response. */
static u32 card_status(const NgMmc *m)
{
    return ((u32)m->state << 9) | 0x100u; /* state, READY_FOR_DATA */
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
static int card_command(NgMmc *m, unsigned idx, u32 arg)
{
    if (!m->present) {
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
        put_word(m, 0x80FF8000u);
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
    default:
        return 0;
    }
}

void ng_mmc_advance(NgMmc *m, u64 now)
{
    u32 ctrl = m->reg[R_CTRL];
    unsigned fmt = (ctrl >> 2) & 7u;
    if (!m->done_at || now < m->done_at) {
        return;
    }
    m->done_at = 0;
    m->status &= ~ST_CMD_BUSY;
    m->resp_n = m->resp_i = 0;
    if (card_command(m, m->reg[R_CMD] & 0x3Fu, m->reg[R_ARG]) && fmt != FMT_NONE) {
        m->status |= ST_RESP;
    } else if (fmt != FMT_NONE) {
        m->status |= ST_TIMEOUT;
    }
    ng_log(NG_LOG_DEBUG, "mmc: command %u (%08X), %s", (unsigned)(m->reg[R_CMD] & 0x3Fu),
           (unsigned)m->reg[R_ARG],
           (m->status & ST_RESP) ? "answered" : fmt != FMT_NONE ? "time-out"
                                                                : "no response");
}

u64 ng_mmc_next_event(const NgMmc *m)
{
    return m->done_at ? m->done_at : ~(u64)0;
}

int ng_mmc_line(const NgMmc *m, int id)
{
    switch (id) {
    case NG_MMC_SRC_DATA_IDLE:
        return !(m->status & ST_DATA_BUSY);
    case NG_MMC_SRC_CMD_IDLE:
        return !(m->status & ST_CMD_BUSY);
    case NG_MMC_SRC_CMD_RDY:
        return (m->status & ST_RESP) != 0;
    default:
        return 0;
    }
}
