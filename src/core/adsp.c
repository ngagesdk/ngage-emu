#include "adsp.h"

#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ADSP_GPIO_PULLUPS 0x0003u /* GPIO0, GPIO1 */

#define LINK_PORT 1 /* McBSP1: the link to the main processor */

/* The version string, UTF-16 big-endian: "ENOS<x>-ADSP<y>-HH<z>" [IMG]. */
static int find_version(const u8 *file, size_t size, char *out, size_t cap)
{
    static const char tag[] = "ENOS";
    size_t i, k, n;
    for (i = 0; i + 2 * (sizeof tag - 1) <= size; i += 2) {
        for (k = 0; k < sizeof tag - 1; k++) {
            if (file[i + 2 * k] != 0 || file[i + 2 * k + 1] != (u8)tag[k]) {
                break;
            }
        }
        if (k < sizeof tag - 1) {
            continue;
        }
        for (n = 0; n + 1 < cap && i + 2 * n + 1 < size; n++) {
            u8 hi = file[i + 2 * n], lo = file[i + 2 * n + 1];
            if (hi != 0 || lo <= 0x20 || lo >= 0x7F) {
                break;
            }
            out[n] = (char)lo;
        }
        out[n] = 0;
        if (strstr(out, "-ADSP")) {
            return 1;
        }
    }
    return 0;
}

int ng_adsp_check(const u8 *file, size_t size, NgAdspInfo *info, char *err, int errlen)
{
    memset(info, 0, sizeof *info);
    if (size == 0 || size > NG_ADSP_FLASH_SIZE) {
        snprintf(err, (size_t)errlen, "%lu bytes do not fit the audio DSP's 16 Mbit flash",
                 (unsigned long)size);
        return 0;
    }
    if (!find_version(file, size, info->version, sizeof info->version)) {
        snprintf(err, (size_t)errlen, "no audio DSP version string (ENOS...-ADSP...) in it");
        return 0;
    }
    return 1;
}

int ng_adsp_load(NgAdsp *d, const u8 *file, size_t size)
{
    ng_adsp_free(d);
    d->flash = (u8 *)malloc(NG_ADSP_FLASH_SIZE);
    if (!d->flash) {
        return 0;
    }
    memset(d->flash, 0xFF, NG_ADSP_FLASH_SIZE);
    memcpy(d->flash, file, size < NG_ADSP_FLASH_SIZE ? size : NG_ADSP_FLASH_SIZE);
    return 1;
}

void ng_adsp_free(NgAdsp *d)
{
    free(d->flash);
    free(d->ram);
    free(d->io);
    c55x_fast_free(d->fast);
    d->fast = NULL;
    d->flash = NULL;
    d->ram = NULL;
    d->io = NULL;
}

static u32 be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* ---- I/O space ---- */

static void discovered(NgAdsp *d, u16 port, int write)
{
    NgAdspDiscovery *x = d->discover;
    if (!x->first[port]) {
        x->first[port] = d->cpu.cycles + 1;
    }
    if (write) {
        x->writes[port]++;
    } else {
        x->reads[port]++;
    }
}

/* The peripherals first; with discovery on, a port they do not have, or
 * an access whose effect is not modelled, goes on as plain storage. */
static void io_logged(NgAdsp *d, const char *dir, u16 port, u16 v)
{
    const char *n = c5509_name(port);
    ng_log(NG_LOG_INFO, "adsp %10llu %06X %s %04X %-12s %04X", (unsigned long long)d->cpu.cycles,
           (unsigned)d->cpu.insn_pc, dir, (unsigned)port, n ? n : "?", (unsigned)v);
}

static int io_read(void *ctx, u16 port, u16 *v)
{
    NgAdsp *d = (NgAdsp *)ctx;
    int r = c5509_read(d->io, port, d->cpu.cycles, v, d->cpu.io_why, (int)sizeof d->cpu.io_why);
    if (d->io_log) {
        io_logged(d, "rd", port, *v);
    }
    if (d->discover) {
        discovered(d, port, 0);
        if (r == C5509_NO_REGISTER) {
            *v = d->discover->value[port];
        }
        return 1;
    }
    return r == C5509_OK;
}

static int io_write(void *ctx, u16 port, u16 v)
{
    NgAdsp *d = (NgAdsp *)ctx;
    int r = c5509_write(d->io, port, v, d->cpu.cycles, d->cpu.io_why, (int)sizeof d->cpu.io_why);
    if (d->io_log) {
        io_logged(d, "wr", port, v);
    }
    d->cpu.yield = 1; /* the next peripheral event may have moved */
    if (d->discover) {
        discovered(d, port, 1);
        d->discover->value[port] = v;
        return 1;
    }
    return r == C5509_OK;
}

/* ---- external data space: the flash on CE1 ---- */

/* The flash (ST M28W160BT on the board) is on CE1, byte 0x400000 [SPRS205K
 * Figure 3-1], data word 0x200000. Its commands are the Intel-style ones
 * the image's flash driver names. Modelled: read array (FFh); read
 * electronic signature (90h): manufacturer 0020h at word 0, device 0090h
 * at word 1, the M28W160BT's entry in the driver's part table (file offset
 * 0x6A8B8) [IMG], the other signature words not modelled; word program
 * (40h or 10h, then the data), which clears bits and leaves the chip
 * reading its status register, as Intel-style parts do; read status (70h)
 * and clear status (50h), which leaves the read mode as it is. A program
 * is done at once, so the status reads ready (bit 7, on DQ0-DQ7) with no
 * error bits [HYP: no program time]. Erase is not modelled. */
#define FLASH_MAKER  0x0020u
#define FLASH_DEVICE 0x0090u
#define FLASH_WORD   (C55X_FLASH_BYTE / 2)

static int in_flash(u32 w)
{
    return w >= FLASH_WORD && w - FLASH_WORD < NG_ADSP_FLASH_SIZE / 2;
}

static int ext_read(void *ctx, u32 w, u16 *v)
{
    NgAdsp *d = (NgAdsp *)ctx;
    if (!in_flash(w)) {
        return 0;
    }
    d->flash_reads++;
    if (d->flash_cmd == 0x90 && (w == FLASH_WORD || w == FLASH_WORD + 1)) {
        *v = (u16)(w == FLASH_WORD ? FLASH_MAKER : FLASH_DEVICE);
        return 1;
    }
    if (d->flash_cmd == 0x70) {
        *v = 0x0080u; /* status: ready, no error bits */
        return 1;
    }
    if (d->flash_cmd != 0xFF) {
        snprintf(d->cpu.io_why, sizeof d->cpu.io_why, "flash read in mode %02X not modelled",
                 (unsigned)d->flash_cmd);
        return 0;
    }
    *v = (u16)((d->flash[(w - FLASH_WORD) * 2] << 8) | d->flash[(w - FLASH_WORD) * 2 + 1]);
    return 1;
}

static int ext_write(void *ctx, u32 w, u16 v)
{
    NgAdsp *d = (NgAdsp *)ctx;
    if (!in_flash(w)) {
        return 0;
    }
    d->flash_writes++;
    if (d->flash_cmd == 0x40) {
        /* the word to program: flash bits only go from 1 to 0 */
        u32 o = (w - FLASH_WORD) * 2u;
        d->flash[o] &= (u8)(v >> 8);
        d->flash[o + 1u] &= (u8)v;
        c55x_code_changed(&d->cpu, C55X_FLASH_BYTE + o);
        d->flash_cmd = 0x70;
        return 1;
    }
    if ((v & 0xFF) == 0x40 || (v & 0xFF) == 0x10) {
        d->flash_cmd = 0x40; /* program set-up */
        return 1;
    }
    if ((v & 0xFF) == 0x50) {
        return 1; /* clear status: there are no error bits to clear */
    }
    if ((v & 0xFF) == 0xFF || (v & 0xFF) == 0x90 || (v & 0xFF) == 0x70) {
        d->flash_cmd = v & 0xFF;
        return 1;
    }
    snprintf(d->cpu.io_why, sizeof d->cpu.io_why, "flash command %02X not modelled",
             (unsigned)(v & 0xFF));
    return 0;
}

/* ---- the DMA controller's view of data space ---- */

static int dma_mem_read(void *ctx, u32 w, u16 *v)
{
    return c55x_read(&((NgAdsp *)ctx)->cpu, w, v);
}

/* The audio codec on the DSP's I2C bus, address 1Ah: [HYP] a TI
 * TLV320AIC23 (its address with CS low; the firmware writes it two bytes
 * at a time, the AIC23's 7-bit register and 9-bit value) [SPEC: TI
 * SLWS106]. Writing 0 to register 15 resets it to its defaults (Table
 * 3-1).
 *
 * As master (register 7 MS) with its interface active (register 9 ACT)
 * and powered (register 6 OFF clear) it drives McBSP0's
 * bit clock and frame syncs: in USB mode (register 8 bit 0) the bit clock
 * is MCLK, 12 MHz [HYP: the board's clock, as USB mode needs it] (halved
 * with CLKIN), and the DAC's frame sync comes every MCLK / fs bit clocks,
 * from SR and BOSR (section 3.3.2.1; the firmware sets 44.117 kHz:
 * 272 bit clocks). The ADC's frame sync is taken to be the same [HYP];
 * normal mode is not modelled. In DSP format (register 7 FOR = 11) a
 * frame sync is followed by the left and then the right word: McBSP0's
 * frames of two 16-bit words, as the firmware sets them up.
 * Register 6 CLK and OSC do not stop these clocks: the firmware sets both
 * (066h) while it plays and waits for McBSP0 [IMG]; CLK is taken to be the
 * CLKOUT pin's.
 *
 * The DAC plays each frame's two words, mixed to one channel, when it is
 * selected (register 4 DAC), powered (register 6 DAC and OUT clear) and
 * not muted (register 5 DACM); otherwise silence [HYP: the level before
 * the headphone volume, registers 2-3, which the phone leaves muted; the
 * loudspeaker's path is not known]. */
#define CODEC_ADDR    0x1Au
#define CODEC_MCLK_HZ 12000000u

static const u16 codec_defaults[10] = { 0x097, 0x097, 0x0F9, 0x0F9, 0x01A,
                                        0x008, 0x007, 0x001, 0x020, 0x000 };

/* MCLK / fs of the DAC in USB mode, by SR (bits 5-2) and BOSR (bit 1)
 * of register 8; 0 for none in the table. */
static u32 codec_usb_divisor(u16 r8)
{
    switch ((r8 >> 1) & 0x1F) {
    case 0x00: /* SR 0000, BOSR 0: 48 kHz */
    case 0x04: /* SR 0010: ADC 8, DAC 48 kHz */
        return 250;
    case 0x11: /* SR 1000, BOSR 1: 44.1 kHz */
    case 0x15: /* SR 1010: ADC 8.021, DAC 44.1 kHz */
        return 272;
    case 0x0C: /* SR 0110: 32 kHz */
        return 375;
    case 0x06: /* SR 0011: 8 kHz */
    case 0x02: /* SR 0001: ADC 48, DAC 8 kHz */
        return 1500;
    case 0x17: /* SR 1011: 8.021 kHz */
    case 0x13: /* SR 1001: ADC 44.1, DAC 8.021 kHz */
        return 1496;
    case 0x0E: /* SR 0111: 96 kHz */
        return 125;
    case 0x1F: /* SR 1111: 88.2 kHz */
        return 136;
    default:
        return 0;
    }
}

/* After a register write: start, change or stop the clock and frame
 * syncs it drives. */
static void codec_clocks(NgAdsp *d)
{
    const u16 *r = d->codec;
    u32 bclk = 0, bclks = 0;
    if ((r[9] & 1) && (r[7] & 0x40) && !(r[6] & 0x80)) {
        if (!(r[8] & 1)) {
            ng_log(NG_LOG_WARN, "adsp: the codec in normal clock mode is not modelled");
        } else if (!codec_usb_divisor(r[8])) {
            ng_log(NG_LOG_WARN, "adsp: codec sample rate setting %03X not modelled", (unsigned)r[8]);
        } else {
            bclk = (r[8] & 0x40) ? CODEC_MCLK_HZ / 2u : CODEC_MCLK_HZ;
            bclks = codec_usb_divisor(r[8]);
        }
        if (bclk && (r[7] & 0x0F) != 0x03) {
            ng_log(NG_LOG_WARN, "adsp: codec interface format %03X not modelled", (unsigned)r[7]);
        }
    }
    if (bclk == d->codec_bclk_hz && bclks == d->codec_bclks) {
        return;
    }
    d->codec_bclk_hz = bclk;
    d->codec_bclks = bclks;
    c5509_mcbsp_frames(d->io, 0, bclk, bclks, d->cpu.cycles);
    if (bclks) {
        ng_log(NG_LOG_DEBUG, "adsp: the codec clocks McBSP0, frames at %u Hz",
               (unsigned)(bclk / bclks));
    }
}

static void codec_reset(NgAdsp *d)
{
    memset(d->codec, 0, sizeof d->codec);
    memcpy(d->codec, codec_defaults, sizeof codec_defaults);
}

/* A word McBSP0 has sent: slot 0 the left one, 1 the right one. */
static void codec_dac(NgAdsp *d, int slot, u32 w)
{
    const u16 *r = d->codec;
    s32 v;
    d->dac_words++;
    if (!d->codec_bclks) {
        return;
    }
    if (slot == 0) {
        d->dac_left = (s16)(u16)w;
        return;
    }
    if (slot != 1) {
        return;
    }
    v = ((s32)d->dac_left + (s32)(s16)(u16)w) / 2;
    if (!(r[4] & 0x10) || (r[6] & 0x18) || (r[5] & 0x08)) {
        v = 0;
    }
    ng_pcm_put(&d->dac, (s16)v, (d->codec_bclk_hz + d->codec_bclks / 2u) / d->codec_bclks);
}

/* A command MMC controller n sends: only MMC/SD2's pins reach the memory
 * card slot [SCH: NEM-4 schematics, ADSP and FLASH: MMC2_CMD, MMC2_CLK,
 * MMC2_DAT0 on the McBSP2 pins; Card and USB Interface: through a level
 * shifter to the slot the main processor's controller uses too]. */
static int card_command(void *ctx, int n, unsigned idx, u32 arg, u8 resp[17])
{
    NgAdsp *d = (NgAdsp *)ctx;
    if (n != 1 || !d->card) {
        return 0;
    }
    return ng_mmc_card_command(d->card, idx, arg, resp, d->card_now);
}

/* The read data the card sends MMC controller n. */
static int card_data(void *ctx, int n, u8 *buf, int len)
{
    NgAdsp *d = (NgAdsp *)ctx;
    if (n != 1 || !d->card) {
        return 0;
    }
    return ng_mmc_card_read(d->card, buf, len);
}

static int codec_byte(void *ctx, u16 sar, int byte)
{
    NgAdsp *d = (NgAdsp *)ctx;
    if (sar != CODEC_ADDR) {
        return 0;
    }
    if (byte < 0) {
        d->codec_n = 0;
        return 1;
    }
    if (d->codec_n++ == 0) {
        d->codec_b0 = (u8)byte;
    } else if (d->codec_n == 2) {
        u32 reg = d->codec_b0 >> 1;
        u16 v = (u16)(((d->codec_b0 & 1u) << 8) | (u8)byte);
        if ((reg & 15) == 15 && v == 0) {
            codec_reset(d);
        } else {
            d->codec[reg & 15] = v;
        }
        ng_log(NG_LOG_DEBUG, "adsp: codec register %u = %03X", (unsigned)reg, (unsigned)v);
        codec_clocks(d);
    }
    return 1;
}

static int dma_mem_write(void *ctx, u32 w, u16 v)
{
    return c55x_write(&((NgAdsp *)ctx)->cpu, w, v);
}

int ng_adsp_boot(NgAdsp *d, char *err, int errlen)
{
    u32 at = NG_ADSP_TABLE, vec = 0xFFFFFFFFu;
    if (!d->flash) {
        snprintf(err, (size_t)errlen, "no audio DSP image");
        return 0;
    }
    if (!d->ram) {
        d->ram = (u16 *)malloc(C55X_RAM_WORDS * sizeof *d->ram);
        if (!d->ram) {
            snprintf(err, (size_t)errlen, "out of memory");
            return 0;
        }
    }
    if (!d->io) {
        d->io = (NgC5509 *)malloc(sizeof *d->io);
        if (!d->io) {
            snprintf(err, (size_t)errlen, "out of memory");
            return 0;
        }
    }
    c5509_reset(d->io);
    d->io->mem_read = dma_mem_read;
    d->io->mem_write = dma_mem_write;
    d->io->mem_ctx = d;
    d->io->i2c_byte = codec_byte;
    d->io->mmc_cmd = card_command;
    d->io->mmc_data = card_data;
    /* [SCH: NEM-4 schematics, ADSP and FLASH] GPIO0 and GPIO1 have 100k
     * pull-ups to VAUX2, GPIO4 a pull-down; GPIO7 is "ADSP USB detect",
     * high while a USB cable brings VBUS (Card and USB Interface sheet): low,
     * no cable. The others read low [HYP]. */
    d->io->gpio_pins = ADSP_GPIO_PULLUPS;
    codec_reset(d);
    d->codec_n = 0;
    d->codec_bclk_hz = d->codec_bclks = 0;
    memset(&d->dac, 0, sizeof d->dac);
    d->link_out_head = d->link_out_n = 0;
    memset(d->ram, 0, C55X_RAM_WORDS * sizeof *d->ram); /* [HYP] RAM reads 0 */
    c55x_init(&d->cpu, d->ram, d->flash, NG_ADSP_FLASH_SIZE);
    d->cpu.io_read = io_read;
    d->cpu.io_write = io_write;
    d->cpu.io_ctx = d;
    d->cpu.ext_read = ext_read;
    d->cpu.ext_write = ext_write;
    d->flash_cmd = 0xFF;
    d->link_free_at = 0;
    d->link_warned = 0;
    for (;;) {
        u32 addr, count, k;
        if (at + 8 > NG_ADSP_FLASH_SIZE) {
            snprintf(err, (size_t)errlen, "the load table runs off the flash");
            return 0;
        }
        addr = be32(d->flash + at);
        count = be32(d->flash + at + 4);
        if (addr == 0xFFFFFFFFu) {
            break; /* erased flash ends it */
        }
        if (count > C55X_RAM_WORDS || addr > C55X_RAM_WORDS - count || addr < C55X_MMRS ||
            at + 8 + count * 2 > NG_ADSP_FLASH_SIZE) {
            snprintf(err, (size_t)errlen, "load table block at %X (%X words to %X) is not in RAM",
                     (unsigned)at, (unsigned)count, (unsigned)addr);
            return 0;
        }
        if (vec == 0xFFFFFFFFu) {
            vec = addr * 2; /* the first block: the vector table */
        }
        for (k = 0; k < count; k++) {
            const u8 *p = d->flash + at + 8 + k * 2;
            d->ram[addr + k] = (u16)((p[0] << 8) | p[1]);
        }
        at += 8 + count * 2;
    }
    if (vec == 0xFFFFFFFFu) {
        snprintf(err, (size_t)errlen, "the load table is empty");
        return 0;
    }
    d->fast = c55x_fast(&d->cpu, d->fast);
    if (!c55x_reset_to(&d->cpu, vec)) {
        snprintf(err, (size_t)errlen, "%s", d->cpu.why);
        return 0;
    }
    return 1;
}

static void link_word(NgAdsp *d, u32 w);

/* The words the McBSPs have sent: McBSP0's to the codec, McBSP1's to the
 * main processor. */
static void drain_mcbsp(NgAdsp *d)
{
    int port, slot;
    u32 w;
    while (c5509_mcbsp_take(d->io, &port, &w, &slot)) {
        if (port == 0) {
            codec_dac(d, slot, w);
        } else if (port == LINK_PORT) {
            link_word(d, w);
        }
    }
}

C55xStop ng_adsp_run(NgAdsp *d, u64 budget)
{
    C55x *c = &d->cpu;
    u64 end = c->cycles + budget;
    while (!c->stopped && c->cycles < end) {
        u64 next = c5509_sync(d->io, c->cycles);
        u32 irq = c5509_take_irqs(d->io);
        int k;
        if (d->io->failed) {
            c->stopped = C55X_STOP_UNMODELLED;
            snprintf(c->why, sizeof c->why, "cycle %llu: %.131s", (unsigned long long)c->cycles,
                     d->io->why);
            break;
        }
        for (k = 0; irq; k++, irq >>= 1) {
            if (irq & 1) {
                c55x_raise(c, k);
            }
        }
        if (next > end - c->cycles) {
            next = end - c->cycles;
        }
        if (c55x_run(c, next ? next : 1) != C55X_STOP_BUDGET) {
            break;
        }
        drain_mcbsp(d);
    }
    drain_mcbsp(d);
    return c->stopped ? (C55xStop)c->stopped : C55X_STOP_BUDGET;
}

/* ---- the link to the main processor (McBSP1) ---- */

void ng_adsp_link_clock(NgAdsp *d, u32 hz)
{
    if (d->io) {
        d->io->clkx_hz[LINK_PORT] = hz;
    }
}

/* Receiving [IMG: the decoder at program 0x00465E]: the start bit is the
 * frame sync (FSR1 from the line), then RFRLEN1 + 1 words of samples at
 * the receive clock, RDATDLY clocks after it: word k holds data bit k (LSB
 * first), the rest the stop bit. As in the other direction the line
 * carries pulses, IrDA SIR's way: a 0 bit is a pulse, which the decoder
 * finds in the word's middle samples (mask 1FF8h), a 1 bit none
 * [IMG: it sets bit k for a word without one]. The pulse is taken to fill
 * the bit [HYP: its width is not known]. The DSP samples at its own rate,
 * whatever the sender's: the bits arrive as sent [HYP]. */
void ng_adsp_link_send(NgAdsp *d, u8 byte, u64 at)
{
    NgC5509 *p = d->io;
    u32 clk = p ? c5509_mcbsp_rclk(p, LINK_PORT) : 0, words, k;
    u16 b = 0x2C00;
    if (!clk) {
        /* A receiver in reset drops what arrives, as the chip does; the
         * phone sends a byte or so before the DSP's firmware listens. */
        if (!d->link_warned) {
            ng_log(NG_LOG_DEBUG, "adsp: McBSP1 does not receive yet: byte %02X from the phone lost",
                   (unsigned)byte);
            d->link_warned = 1;
        }
        return;
    }
    if (at < d->link_free_at) {
        at = d->link_free_at;
    }
    words = ((p->reg[b + 7] >> 8) & 0x7Fu) + 1u;
    for (k = 0; k < words; k++) {
        u64 when = at + (u64)clk * ((p->reg[b + 6] & 3u) + 16u * (k + 1u));
        int bit = k < 8 ? (byte >> k) & 1 : 1;
        if (!c5509_mcbsp_receive(p, LINK_PORT, when, (u16)(bit ? 0x0000 : 0xFFFF))) {
            ng_log(NG_LOG_WARN, "adsp: McBSP1's receive queue is full: byte %02X cut",
                   (unsigned)byte);
            break;
        }
        d->link_free_at = when;
    }
}

/* Sending [IMG: the encoder at program 0x03FC68]: one 32-bit word a byte,
 * MSB first: 14 idle bits, a start pulse (bits 17-16: 10), then per data
 * bit (LSB first) two bits: 10 (a pulse) for 0, 00 for 1. A word with no
 * start pulse (the DMA's last element, 0) leaves the line idle. */
static void link_word(NgAdsp *d, u32 w)
{
    u8 v = 0;
    int i;
    if (!(w & 0xFFFF0000u)) {
        return;
    }
    if ((w >> 16) != 2u || (w & 0x5555u)) {
        if (!d->link_warned) {
            ng_log(NG_LOG_WARN, "adsp: McBSP1 sent %08X, not a byte as the encoder makes them",
                   (unsigned)w);
            d->link_warned = 1;
        }
    }
    for (i = 0; i < 8; i++) {
        if (!((w >> (15 - 2 * i)) & 1u)) {
            v |= (u8)(1u << i);
        }
    }
    if (d->link_out_n < sizeof d->link_out) {
        d->link_out[(d->link_out_head + d->link_out_n++) % sizeof d->link_out] = v;
    }
}

int ng_adsp_link_take(NgAdsp *d, u8 *byte)
{
    if (!d->link_out_n) {
        return 0;
    }
    *byte = d->link_out[d->link_out_head];
    d->link_out_head = (u16)((d->link_out_head + 1u) % sizeof d->link_out);
    d->link_out_n--;
    return 1;
}

int ng_adsp_audio(NgAdsp *d, s16 *out, int max)
{
    return ng_pcm_take(&d->dac, out, max);
}
