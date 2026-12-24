/* ngage-emu: the Bluetooth module's processor, see btcpu.h.
 *
 * Memory map, from the firmware's start-up code [IMG]:
 *   0x00000000  flash. The firmware is linked at 0x8010: its exception
 *               handlers' addresses (0x81A8-0x81C0 set r4 to 1-4 for
 *               undefined instruction, SWI, prefetch and data abort) and
 *               its table of 7 task stacks at 0x35024 only fit there. The
 *               first 32 KB are not in Nokia's files: [HYP] the module's
 *               boot block, which starts the firmware and passes it the
 *               exception vectors; 0x8000-0x800F [HYP] a header. The boot
 *               block's stand-in here: at 0x00 + 4n a branch to the
 *               firmware's vector at 0x8010 + 4n.
 *   0x00040000  RAM, 32 KB: the start-up code copies its data to
 *               0x40040-0x408C8, clears 0x408C8-0x46FA0, fills the stacks
 *               (0x46F50-0x46FA0) with AAAAAAAA and stops if the data would
 *               pass 0x48000. It copies its vector table (0x38 bytes of
 *               ldr pc, ... and their addresses, from 0x8030) to 0x40000,
 *               where its own exception vectors branch (vector n to
 *               0x40000 + 4 (n - 1)).
 *   0x00060000  registers, 16-bit. The start-up code writes 0x11 to
 *               0x60700, 3 to 0x607DC, 0 to 0x607D6, 0x607D4 and 0x60704.
 *
 * Registers are kept as storage and logged until their meaning is known:
 * a read gives what was last written [HYP]. */
#include "btcpu.h"

#include "log.h"

#include <string.h>

/* [HYP] 0x60240: the Bluetooth clock, running from reset (the firmware
 * waits on it before its start-up writes 1 to +00h). +02h counts
 * microseconds up to +12h (311: 312 us, a Bluetooth clock tick of
 * 312.5 us) and wraps; each wrap steps the 28-bit native clock at +14h
 * (low) and +16h (high). +18h/+1Ah read the native clock plus +20h/+22h
 * [HYP: the piconet clock and its offset]. The firmware reads each pair
 * until two reads agree, and its start-up waits for an odd tick with the
 * count under 100. */
static void clk_update(NgBtCpu *b)
{
    u16 *r = b->io + 0x240 / 2;
    {
        u32 period = r[0x12 / 2] + 1u;
        u64 us = b->cpu.cycles * 1000000u / NG_BTCPU_HZ;
        u32 clkn = (u32)(us / period) & 0x0FFFFFFFu;
        u32 clk = (clkn + ((u32)r[0x22 / 2] << 16 | r[0x20 / 2])) & 0x0FFFFFFFu;
        r[0x02 / 2] = (u16)(us % period);
        r[0x14 / 2] = (u16)clkn;
        r[0x16 / 2] = (u16)(clkn >> 16);
        r[0x18 / 2] = (u16)clk;
        r[0x1A / 2] = (u16)(clk >> 16);
    }
}

/* --- interrupts and the link to the phone [HYP] -------------------------
 *
 * Interrupt controller 0x607C0: +00h latches link and DMA sources (a
 * write clears the bits written), +02h masks them (1 = masked); +12h
 * reads the sources, bit 4 being any unmasked +00h source; +16h enables
 * +12h sources onto the core's IRQ. 0x607DC bits 0 and 1 mask IRQ and FIQ
 * (the firmware's handlers also check them on entry).
 *
 * Link 0x60640, as the firmware's handlers use it: +00h header, read the
 * phone's (bit 15 set: 8000h|n wants to send n, C000h|n has sent n),
 * write one to the phone (its reg 8); +02h the reset reason for the
 * phone's reg 9; +04h the phone's wake word (8000h); +0Ch events to the
 * phone: bit 0 message waiting (its status bit 4, length and data from
 * the send DMA), bit 1 event (status bit 8), bit 2 header (bit 6), bit 3
 * reset done (bit 7); +08h the phone's requests, bit 1 a header, bit 5
 * a wake, each taken by reading +00h or +04h.
 * 0x60600: sources (a write clears the bits written) under the mask at
 * +02h, all on bit 5 of 0x607D2: bit 13 any link request, bit 5 the
 * receive DMA's mark.
 * Receive DMA 0x60760: +10h start and +16h next byte, as offsets into
 * the RAM, +1Ah 0Ch on, +1Ch a mark (0x60600 bit 5). Each data
 * word the phone writes lands there high byte first.
 * Send DMA 0x60780: +04h next byte (RAM offset), +08h bit 3 on, +18h
 * bytes left, read by the phone as the length; the phone's data reads
 * take two bytes each; the last latches +00h bit 14. */
#define LK_HDR    0x0002u /* 0x60648 */
#define LK_WAKE   0x0020u
#define IC_TXDONE 0x4000u /* 0x607C0 +00h */
#define R(off)    b->io[(off) / 2]

static void irq_update(NgBtCpu *b)
{
    u16 src = (u16)(R(0x7D2) & ~0x00B0u);
    if (R(0x7EA) & ~R(0x7E8)) {
        src |= 0x0080u;
    }
    R(0x600) = (u16)((R(0x600) & ~0x2000u) | (R(0x648) ? 0x2000u : 0u));
    if (R(0x7C0) & ~R(0x7C2)) {
        src |= 0x0010u;
    }
    if (R(0x600) & ~R(0x602)) {
        src |= 0x0020u;
    }
    R(0x7D2) = src;
    arm_set_fiq(&b->cpu, (R(0x7D0) & R(0x7D4)) != 0 && !(R(0x7DC) & 2u));
    arm_set_irq(&b->cpu, (src & R(0x7D6)) != 0 && !(R(0x7DC) & 1u));
}

/* --- timers 0x607E0 ------------------------------------------------------
 *
 * Three down counters, +00h, +02h and +04h: writing a count starts one,
 * writing 0 stops it, +06h reads what is left of the third. One that runs
 * out sets its bit in +0Ah, which reading clears [HYP: the firmware reads it
 * to drop old ones and never writes it]; +08h masks them [HYP]; together
 * they are bit 7 of 0x607D2. The second is written 1 to run queued calls
 * from the interrupt (0xEAF4), the third drives the software timers
 * (0xF94C). A count is a microsecond [HYP: the watch started at 0xD220
 * is 1800000000 long, 30 minutes]. */
#define TMR_CYCLES (NG_BTCPU_HZ / 1000000u)

static void tmr_write(NgBtCpu *b, int n, u16 v)
{
    b->tmr_at[n] = v ? b->cpu.cycles + (u64)v * TMR_CYCLES : 0;
    /* have ng_btcpu_run look at the new time */
    if (v && b->cpu.stop == ARM_STOP_NONE) {
        b->cpu.stop = ARM_STOP_BUDGET;
    }
}

static u16 tmr_left(const NgBtCpu *b)
{
    u64 at = b->tmr_at[2];
    return at > b->cpu.cycles ? (u16)((at - b->cpu.cycles + TMR_CYCLES - 1u) / TMR_CYCLES) : 0u;
}

/* --- the slot interrupt [HYP] -------------------------------------------
 *
 * The baseband's events come as FIQ: sources at 0x607D0, enabled by 0x607D4,
 * dropped by reading them (0xECC4 reads until none is left) or by writing
 * their bits to 0x607DA. Bit 10 is the slot's start (0x12F50 sets up the
 * next slot's buffers): the code it runs between radio slots waits, before
 * it returns, for the clock to be back in the same half slot and at most
 * 50 us into it, and drops bits 10 and 11 that came meanwhile (0x10D4C).
 * So it is raised here as each slot starts, every second clock tick, while
 * 0x602A0 bit 0 has the baseband on. Bit 11 (0x13D04) also comes with the
 * slots, but where in them is not known, so it is left out, and so are
 * the others (13 to 15: packets), which need the radio. */
static void slot_plan(NgBtCpu *b)
{
    u64 tick = (u64)(R(0x252) + 1u) * TMR_CYCLES;
    b->slot_at = (R(0x2A0) & 1u) ? (b->cpu.cycles / (2u * tick) + 1u) * 2u * tick : 0;
}

static void tmr_expire(NgBtCpu *b)
{
    int n;
    for (n = 0; n < 3; n++) {
        if (b->tmr_at[n] && b->cpu.cycles >= b->tmr_at[n]) {
            b->tmr_at[n] = 0;
            R(0x7EA) |= (u16)(1u << n);
        }
    }
    if (b->slot_at && b->cpu.cycles >= b->slot_at) {
        R(0x7D0) |= 0x0400u;
        slot_plan(b);
    }
    irq_update(b);
}

static u64 tmr_next(const NgBtCpu *b)
{
    u64 best = b->slot_at ? b->slot_at : ~(u64)0;
    int n;
    for (n = 0; n < 3; n++) {
        if (b->tmr_at[n] && b->tmr_at[n] < best) {
            best = b->tmr_at[n];
        }
    }
    return best;
}

static void ic_latch(NgBtCpu *b, u16 bits)
{
    R(0x7C0) |= bits;
    irq_update(b);
}

u16 ng_btcpu_link_read(NgBtCpu *b, u32 reg)
{
    u16 v = 0;
    switch (reg) {
    case 0:
        if (R(0x788) & 8u && R(0x798)) {
            u32 a = R(0x784) & (NG_BTCPU_RAM_SIZE - 1u);
            v = (u16)(b->ram[a] << 8 | b->ram[(a + 1u) & (NG_BTCPU_RAM_SIZE - 1u)]);
            R(0x784) = (u16)(R(0x784) + 2u);
            R(0x798) = R(0x798) > 2u ? (u16)(R(0x798) - 2u) : 0u;
            if (!R(0x798)) {
                b->ph_status = (u16)(b->ph_status & ~0x0010u);
                ic_latch(b, IC_TXDONE);
            }
        }
        break;
    case 1:
        v = R(0x798);
        break;
    case 6:
        v = b->ph_status;
        b->ph_status = (u16)(v & ~((v & 0x0100u) ? 0x0100u : 0x0004u));
        break;
    case 8:
        v = b->ph_hdr;
        b->ph_status = (u16)(b->ph_status & ~0x0040u);
        break;
    case 9:
        v = b->ph_reason;
        b->ph_status = (u16)(b->ph_status & ~0x0080u);
        break;
    default:
        break;
    }
    return v;
}

void ng_btcpu_link_write(NgBtCpu *b, u32 reg, u16 v)
{
    switch (reg) {
    case 0:
        if (R(0x77A) & 8u) {
            u32 a = R(0x776) & (NG_BTCPU_RAM_SIZE - 1u);
            b->ram[a] = (u8)(v >> 8);
            b->ram[(a + 1u) & (NG_BTCPU_RAM_SIZE - 1u)] = (u8)v;
            R(0x776) = (u16)(R(0x776) + 2u);
            if (R(0x77C) && (R(0x776) & 0x7FFFu) >= R(0x77C)) {
                R(0x600) |= 0x0020u;
                irq_update(b);
            }
        }
        break;
    case 8:
        b->ph_hdr_in = v;
        R(0x640) = v;
        R(0x648) |= LK_HDR;
        irq_update(b);
        break;
    case 10:
        R(0x644) = v;
        R(0x648) |= LK_WAKE;
        irq_update(b);
        break;
    default:
        break;
    }
}

static void link_events(NgBtCpu *b, u16 ev)
{
    if (ev & 1u) {
        b->ph_status |= 0x0010u;
    }
    if (ev & 2u) {
        b->ph_status |= 0x0100u;
    }
    if (ev & 4u) {
        b->ph_status |= 0x0040u;
    }
    if (ev & 8u) {
        b->ph_reason = R(0x642);
        b->ph_status |= 0x0080u;
    }
    /* each event interrupts the phone, also one whose bit is still set */
    b->ph_new |= (u16)((ev & 1u ? 0x0010u : 0u) | (ev & 2u ? 0x0100u : 0u) | (ev & 4u ? 0x0040u : 0u) |
                       (ev & 8u ? 0x0080u : 0u));
}

static u32 io_read(void *ctx, u32 off, int size)
{
    NgBtCpu *b = (NgBtCpu *)ctx;
    u32 i = (off & (NG_BTCPU_IO_SIZE - 1u)) >> 1;
    u32 v;
    if (off >= 0x240u && off < 0x260u) {
        clk_update(b);
    }
    if (off == 0x7E6u) {
        R(0x7E6) = tmr_left(b);
    }
    v = b->io[i];
    if (off == 0x7EAu) {
        R(0x7EA) = 0;
        irq_update(b);
    } else if (off == 0x7D0u) {
        R(0x7D0) = 0;
        irq_update(b);
    }
    /* [HYP] reading the phone's header or wake word takes its source */
    if (off == 0x640u || off == 0x644u) {
        b->io[0x648 / 2] &= (u16) ~(off == 0x640u ? LK_HDR : LK_WAKE);
        irq_update(b);
    }
    if (size == 4 && i + 1u < NG_BTCPU_IO_SIZE / 2) {
        v |= (u32)b->io[i + 1] << 16;
    } else if (size == 1) {
        v = (off & 1u) ? v >> 8 : v & 0xFFu;
    }
    b->io_reads[i]++;
    if (b->log_io) {
        ng_log(NG_LOG_INFO, "btcpu: pc %08X read  %05X (%d) = %X", b->cpu.pc, NG_BTCPU_IO_BASE + off, size, v);
    }
    return v;
}

static void io_write(void *ctx, u32 off, u32 v, int size)
{
    NgBtCpu *b = (NgBtCpu *)ctx;
    u32 i = (off & (NG_BTCPU_IO_SIZE - 1u)) >> 1;
    u16 prev = b->io[i];
    if (size == 1) {
        b->io[i] = (u16)((off & 1u) ? (b->io[i] & 0x00FFu) | (v & 0xFFu) << 8 : (b->io[i] & 0xFF00u) | (v & 0xFFu));
    } else {
        b->io[i] = (u16)v;
        if (size == 4 && i + 1u < NG_BTCPU_IO_SIZE / 2) {
            b->io[i + 1] = (u16)(v >> 16);
        }
    }
    b->io_writes[i]++;
    /* [HYP] the serial link at 0x608C0 (the radio's?): writing +16h
     * starts a transfer, bit 0 there is busy; it finishes at once */
    if (off == 0x8D6u) {
        b->io[i] = (u16)(b->io[i] & ~1u);
    }
    /* [HYP] 0x60500 bit 5: the firmware's software reset (its fatal
     * handler 0xEFE0, which HCI_Reset also goes through, and 0xD4D8) */
    if (off == 0x500u && (v & 0x20u)) {
        b->cpu.stop = ARM_STOP_RESET;
    }
    if (off == 0x7E0u || off == 0x7E2u || off == 0x7E4u) {
        tmr_write(b, (int)(off - 0x7E0u) / 2, b->io[i]);
    }
    if (off == 0x2A0u || off == 0x252u) {
        slot_plan(b);
        if (b->cpu.stop == ARM_STOP_NONE) {
            b->cpu.stop = ARM_STOP_BUDGET;
        }
    }
    if (off == 0x7DAu) {
        R(0x7D0) &= (u16)~v;
        irq_update(b);
    }
    if (off == 0x64Cu) {
        link_events(b, (u16)v);
    } else if (off == 0x640u) {
        /* the module's header for the phone; +00h reads the phone's */
        b->ph_hdr = (u16)v;
        b->io[i] = b->ph_hdr_in;
    } else if (off == 0x7C0u) {
        b->io[i] = (u16)(prev & ~v);
        irq_update(b);
    } else if (off == 0x600u) {
        b->io[i] = (u16)(prev & ~v);
        irq_update(b);
    } else if (off == 0x7C2u || off == 0x7D4u || off == 0x7D6u || off == 0x7E8u || off == 0x7DCu || off == 0x602u) {
        irq_update(b);
    }
    if (b->log_io) {
        ng_log(NG_LOG_INFO, "btcpu: pc %08X write %05X (%d) = %X", b->cpu.pc, NG_BTCPU_IO_BASE + off, size, v);
    }
}

/* --- the module's flash: ST M28R400CB ---------------------------------
 *
 * 4 Mbit, 16-bit, bottom boot blocks; ST's command set (the firmware's
 * dev_flash.c tells the part by it): FFh read array, 90h read electronic
 * signature (manufacturer 0020h, device 882Bh: the code the firmware takes
 * for its ST part [IMG]), 98h CFI query, 70h read status, 50h clear status, 40h or
 * 10h then the word to program, 20h then D0h to erase the block. The
 * firmware asks with 98h and reads the signature words at 0 and 2, so in
 * query mode those read as the signature [IMG]. The firmware's other
 * probe, AMD's unlock cycles (AAAAh/5554h) and 90h, reads the same here.
 * Program and erase finish at once [HYP]; status 80h is ready. Blocks:
 * [HYP] eight of 8 KB at the bottom, then 64 KB, as ST's bottom-boot
 * parts of the time. */
#define FL_READ   0
#define FL_ID     1
#define FL_STATUS 2
#define FL_PROG   3
#define FL_ERASE  4

static u32 fl_block_size(u32 off)
{
    return off < 0x10000u ? 0x2000u : 0x10000u;
}

static const u8 *flash_direct(void *ctx, u32 off, u32 *avail)
{
    NgBtCpu *b = (NgBtCpu *)ctx;
    if (b->fl_mode != FL_READ) {
        return NULL;
    }
    *avail = NG_BTCPU_FLASH_SIZE - off;
    return b->flash + off;
}

static u32 flash_read(void *ctx, u32 off, int size)
{
    NgBtCpu *b = (NgBtCpu *)ctx;
    u32 v;
    switch (b->fl_mode) {
    case FL_ID:
        v = (off & ~1u) == 0 ? 0x0020u : (off & ~1u) == 2 ? 0x882Bu
                                                          : 0u;
        break;
    case FL_STATUS:
    case FL_PROG:
    case FL_ERASE:
        v = b->fl_status;
        break;
    default:
        v = b->flash[off] | (u32)b->flash[off + 1] << 8;
        if (size == 4) {
            v |= (u32)(b->flash[off + 2] | b->flash[off + 3] << 8) << 16;
        }
        return size == 1 ? v & 0xFFu : v;
    }
    return size == 1 ? ((off & 1u) ? v >> 8 : v & 0xFFu) : v;
}

static void flash_mode(NgBtCpu *b, int mode)
{
    if (b->fl_mode != mode) {
        b->fl_mode = mode;
        ng_bus_changed(&b->bus);
    }
}

static void flash_write(void *ctx, u32 off, u32 v, int size)
{
    NgBtCpu *b = (NgBtCpu *)ctx;
    u16 w = (u16)v;
    (void)size;
    if (b->fl_cmd == 0x40u || b->fl_cmd == 0x10u) {
        b->flash[off & ~1u] &= (u8)w;
        b->flash[(off & ~1u) + 1] &= (u8)(w >> 8);
        b->fl_cmd = 0;
        b->fl_status = 0x80u;
        flash_mode(b, FL_STATUS);
        return;
    }
    if (b->fl_cmd == 0x20u) {
        b->fl_cmd = 0;
        if ((w & 0xFFu) == 0xD0u) {
            u32 bs = fl_block_size(off);
            memset(b->flash + (off & ~(bs - 1u)), 0xFF, bs);
            b->fl_status = 0x80u;
        } else {
            b->fl_status = 0xB0u; /* command sequence error */
        }
        flash_mode(b, FL_STATUS);
        return;
    }
    switch (w & 0xFFu) {
    case 0xFF:
    case 0xF0: /* AMD's reset, from the firmware's other probe */
        flash_mode(b, FL_READ);
        break;
    case 0x90:
    case 0x98:
        flash_mode(b, FL_ID);
        break;
    case 0x70:
        flash_mode(b, FL_STATUS);
        break;
    case 0x50:
        b->fl_status = 0x80u;
        break;
    case 0x40:
    case 0x10:
    case 0x20:
        b->fl_cmd = (u8)w;
        flash_mode(b, FL_STATUS);
        break;
    default:
        /* AMD's unlock cycles (AAh, 55h) and anything unknown */
        if (b->log_io) {
            ng_log(NG_LOG_INFO, "btcpu: flash write %05X = %04X", off, w);
        }
        break;
    }
}

/* Puts the chip's registers and processor as after a reset with cause
 * cause in 0x60508; RAM, flash and the phone's side of the link stay. */
static void chip_reset(NgBtCpu *b, u16 cause)
{
    memset(b->io, 0, sizeof b->io);
    memset(b->tmr_at, 0, sizeof b->tmr_at);
    b->slot_at = 0;
    b->io[0x252 / 2] = 0x137; /* [HYP] as the firmware sets it */
    b->io[0x508 / 2] = cause;
    arm_reset(&b->cpu);
    arm_set_clock(&b->cpu, 1);
    arm_write_pc(&b->cpu, 0);
}

void ng_btcpu_reset(NgBtCpu *b)
{
    memset(b->ram, 0, sizeof b->ram);
    b->fl_mode = FL_READ;
    b->fl_cmd = 0;
    b->fl_status = 0x80u;
    b->ph_status = b->ph_hdr = b->ph_hdr_in = b->ph_reason = b->ph_new = 0;
    /* [HYP] the reset cause the firmware reads at start-up: 8, its value
     * that the phone's driver takes for a normal start */
    chip_reset(b, 8);
}

int ng_btcpu_init(NgBtCpu *b, const u8 *fw, u32 size)
{
    u32 n;
    if (size > NG_BTCPU_FLASH_SIZE - NG_BTCPU_APP_BASE) {
        return 0;
    }
    memset(b, 0, sizeof *b);
    memset(b->flash, 0xFF, sizeof b->flash);
    memcpy(b->flash + NG_BTCPU_APP_BASE, fw, size);
    /* the boot block's stand-in: B 0x8010 + 4n at 4n [HYP] */
    for (n = 0; n < 8; n++) {
        u32 insn = 0xEA000000u | (((NG_BTCPU_APP_BASE - 8u) >> 2) & 0x00FFFFFFu);
        b->flash[4 * n] = (u8)insn;
        b->flash[4 * n + 1] = (u8)(insn >> 8);
        b->flash[4 * n + 2] = (u8)(insn >> 16);
        b->flash[4 * n + 3] = (u8)(insn >> 24);
    }
    /* 55FFh at 0x8000: the mark the firmware itself programs once its image
     * is loaded (0xD63A), and checks before it reports its reset done */
    b->flash[NG_BTCPU_APP_BASE - 0x10u] = 0xFF;
    b->flash[NG_BTCPU_APP_BASE - 0x0Fu] = 0x55;
    /* The image's length and the exclusive or of its words, which the
     * firmware's self-test checks it against (0xBA18). The MCU file carries
     * both in the 0x25 block's header for the flashing tool [IMG]. */
    {
        u32 x = 0;
        for (n = 0; n + 4u <= size; n += 4u) {
            x ^= ng_rd32le(fw + n);
        }
        ng_wr32le(b->flash + NG_BTCPU_APP_BASE - 8u, size);
        ng_wr32le(b->flash + NG_BTCPU_APP_BASE - 4u, x);
    }
    ng_bus_init(&b->bus);
    /* [HYP] the flash is seen up to the RAM; all timings are guesses */
    {
        NgRegion *r = ng_bus_map_io(&b->bus, "bt flash", 0, NG_BTCPU_RAM_BASE, flash_read, flash_write, b, 2, 2);
        r->io_direct = flash_direct;
    }
    ng_bus_map(&b->bus, "bt ram", NG_BTCPU_RAM_BASE, NG_BTCPU_RAM_SIZE, b->ram, 1, 1, 1);
    ng_bus_map_io(&b->bus, "bt registers", NG_BTCPU_IO_BASE, NG_BTCPU_IO_SIZE, io_read, io_write, b, 2, 2);
    arm_init(&b->cpu, &b->bus);
    b->cpu.strict = 1;
    b->cpu.block_a1 = 1;
    b->cpu.idle_pc = 0;
    ng_btcpu_reset(b);
    return 1;
}

static void put16(u8 *p, u16 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

void ng_btcpu_format_eeprom(NgBtCpu *b)
{
    u8 *a = b->flash + NG_BTCPU_EE_BASE;
    u8 *s = a + NG_BTCPU_EE_SIZE;
    memset(a, 0xFF, 2 * NG_BTCPU_EE_SIZE);
    /* the block in use: marker, state FFF8h, 0001h, erase count 1, and
     * 0001h at +18h, as the start-up code looks for them */
    put16(a, 0xF0F0u);
    put16(a + 2, 0xFFF8u);
    put16(a + 4, 0x0001u);
    put16(a + 0xC, 1);
    put16(a + 0xE, 0);
    put16(a + 0x18, 0x0001u);
    /* the spare: formatted, state FFFEh */
    put16(s, 0xF0F0u);
    put16(s + 2, 0xFFFEu);
    put16(s + 0xC, 1);
    put16(s + 0xE, 0);
}

/* The first record after the block's header (0x9870 reads them): a header
 * word of length << 10 and the data's checksum, bits 9 and 8 clear once it
 * is complete; the EEPROM offset; the data, filled up to a word. EEPROM
 * bytes 0 to 5 are the address, first byte first, and byte 6 is 0Fh once
 * one was given (0xB4C0) [IMG]. */
void ng_btcpu_set_address(NgBtCpu *b, const u8 addr[6])
{
    u8 *r = b->flash + NG_BTCPU_EE_BASE + 0x20u;
    u8 sum = 0;
    int i;
    memcpy(r + 4, addr, 6);
    r[10] = 0x0F;
    for (i = 0; i < 7; i++) {
        sum = (u8)(sum + r[4 + i]);
    }
    put16(r, (u16)(7u << 10 | sum));
    put16(r + 2, 0);
}

ArmStop ng_btcpu_run(NgBtCpu *b, u64 cycles)
{
    u64 end = b->cpu.cycles + cycles;
    ArmStop st;
    for (;;) {
        u64 next = tmr_next(b);
        if (next <= b->cpu.cycles) {
            tmr_expire(b);
            continue;
        }
        if (b->cpu.cycles >= end) {
            return ARM_STOP_BUDGET;
        }
        st = arm_run(&b->cpu, (next < end ? next : end) - b->cpu.cycles);
        if (st == ARM_STOP_NONE || st == ARM_STOP_BUDGET) {
            continue;
        }
        if (st != ARM_STOP_RESET) {
            return st;
        }
        /* [HYP] cause 2 after the software reset: the one start-up
         * (0xF090) neither clears the fatal code at 46FC9 nor takes as a
         * power-on, so an HCI_Reset is answered once the firmware is back
         * (0x1D164, from the flag at 46FCA) */
        ng_log(NG_LOG_DEBUG, "btcpu: software reset, code %02X", b->ram[0x6FC9]);
        chip_reset(b, 2);
    }
}
