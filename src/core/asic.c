/* ngage-emu: the N-Gage's Nokia ASIC.
 *
 * Register map, as established from the NEM-4 ROM (kernel variant code
 * around 0x50313000 and the bootstrap at 0x798):
 *
 *   Memory controller, PA 0x08000000
 *     +00 +04 +08 +10..+1C   written once by the bootstrap      [ROM]
 *
 *   Peripheral window, PA 0x0C000000 (virtual 0x58000000)
 *     +000000..+00FFFF       2 KB on-chip RAM and an unknown on-chip
 *                            ROM (see asic.h)                  [DEV]
 *     +010000..+0FFFFF       DSP memory [ROM]: a kernel driver (flash
 *                            0xC1C30) sets up +142000 and +14B000, then
 *                            copies the DSP code from flash 0xA000 (the
 *                            area the MCU file codes) to +06FF00 and
 *                            +030100, swapping the halfwords of each
 *                            word, and writes 500 to +14B004.
 *                            [HYP] the DSP's memory, open to the ARM
 *                            while the DSP is held; plain RAM here, as
 *                            the DSP is not emulated yet.
 *     +100000..+11FFFF       MCU-DSP shared memory (MDI) [ROM]: ENOS
 *                            Hw_mdi.c's descriptor (flash 0x2E76FC) has
 *                            base +100000, mailbox words at +1001F4 and
 *                            +1003E8-+1003F4, +100418, +10042A, +10043E,
 *                            +100650/2 and +110000, and interrupts 0x405,
 *                            0x406, 0x426, 0x427 of the interrupt groups.
 *                            The firmware's references reach +11F000.
 *                            [HYP] RAM both sides see; a stand-in plays
 *                            the DSP's side of the mailboxes (see "DSP
 *                            stand-in" below).
 *     (PA 0x0DE00000 is described at dbgport_write below.)
 *     +120004                clock control: the bootstrap     [ROM]
 *                            writes 0C, then (after the DPLL
 *                            locks) 03, each time waiting for a
 *                            bit of +120020
 *     +120008                written 1, then 2, at the memory [ROM]
 *                            interface set-up
 *     +120020                status: bit 26 is awaited after  [ROM]
 *                            0C, bit 27 after 03; the kernel
 *                            (flash 0xA5B60) writes 40, then 20,
 *                            and waits for bit 25, then writes 10.
 *                            A running phone reads 0x3E103FF4
 *                            (bits 25-29 set)                  [DEV]
 *                            [HYP] each bit acknowledges its
 *                            request at once and stays set:
 *                            bit 27 = bits 0-1 written together,
 *                            bit 26 = bits 2-3, bit 25 = bit 5
 *     +120034, +120038       written 8 then 3, and 0C         [ROM]
 *     +120014, +120018       written as a pair by one kernel    [ROM]
 *                            routine; the registers Pulse
 *                            changes to overclock (see PULSE.md)
 *     +120100 + 0x40*b       IRQ bank b (0..2), 32 sources each [ROM]
 *         +04  read: the enabled sources (a running phone reads
 *              02000001, 00114000, 00000800: what the kernel enabled)
 *                                                               [DEV]
 *         +08  write 1s: enable those sources
 *         +0C  write 1s: disable those sources
 *         +14  read: number of the pending enabled source plus 1, or 0
 *              if none [ROM]: the kernel's IRQ dispatcher (0x50322880)
 *              reads +14 of each bank, runs handler 92 + 32*b + value,
 *              and reads again until all three give 0. Its handlers do
 *              not touch the controller, so [HYP] the read acknowledges
 *              the source it returns, and the lowest number wins.
 *              Timer n is source n (bootstrap: timer0 is bit 0; kernel:
 *              value 5 is its timer4 handler).
 *     +1201C0 + 0x40*b       FIQ bank b, same layout            [ROM]
 *     +121200                display interface (the bootstrap    [ROM]
 *                            clears the 176 x 208 screen through it,
 *                            code at 0x6448):
 *         +00  write: configuration words (0x64F4: 49200000, 4F300000)
 *         +04  write: 2, then 1 (0x6538); read: bit 2 is polled before
 *              every data word (0x6724) [HYP] transmitter idle
 *         +08  write: one word to the display; the bootstrap sends
 *              command bytes through 0x6D44 and parameters/pixels as
 *              words. The command values (15, 75, 5C, BC, C6 ...) are
 *              those of an Epson S1D15G-class controller [HYP]
 *              Words are counted and dropped: the display itself is not
 *              modelled yet, and transfers finish at once [CAL].
 *     +150112 (16 bit)       frame counter [DEV] (a phone, four dumps
 *                            within 0.5 s): +112 counts down from +114
 *                            to 0 and starts again; +116 counts up by one
 *                            each time. +114 read 0x9F and +116 rose
 *                            about 202 times a second, so the counter
 *                            runs at about 32 kHz: [HYP] the 32768 Hz
 *                            sleep clock. The kernel (flash 0xC19FC)
 *                            reads +114 and +112 to calibrate its delay
 *                            loop. +114 is not written by the ARM before
 *                            that read, so it starts at the phone's 0x9F
 *                            [HYP] (the DSP side may set it).
 *         +118 written by the kernel (flash 0xAE168) with the previous
 *              value plus a period; the phone read 0x9076 while +116 rose
 *              from 0x8EFE to 0x8F50, so it is a compare value for +116,
 *              the time of the next sleep-clock event [DEV][HYP]. ENOS's
 *              Os_upp.c binds interrupt 17, then acknowledges and enables
 *              bit 8 of interrupt group 2 (flash 0xADD30); its handler
 *              (0xAE270) reads +118 - +116 and acknowledges bit 8. So
 *              [HYP] +116 reaching +118 sets group 2 bit 8, and group 2
 *              is wired to INTC source 17. Group 2 bit 7 is enabled at
 *              the same time; its handler (0xAE1F4) runs ENOS's timers and
 *              reprograms +118, so [HYP] it is raised each time +116
 *              counts: the per-frame tick (about 205 Hz).
 *     +150002 (16 bit)       clock mode [ROM]: bits 3-6 hold ENOS's
 *                            "system type" (flash 0xC1698 sets bit 6 for
 *                            types 1 and 5, 5 for 2, 4 for 3 and 6, 3 for
 *                            4 with a read-modify-write that clears the
 *                            others; 0xC1604 reads them back and
 *                            hw_mbus_bitrate_set() asserts when none is
 *                            set). Symbian sets type 1 at 283M cycles; the
 *                            ENOS hardware init (0xC138C) later writes a
 *                            plain 2 after switching the clock. With a
 *                            plain register that write loses the type and
 *                            the MBUS start-up asserts, which a phone does
 *                            not do. Modelled [HYP]: a write that sets none
 *                            of bits 3-6 leaves them as they are. A phone
 *                            reads 0x000A [DEV], which a later set to type
 *                            4 over 0x0042 would also give.
 *     +150030/+150032 (16 bit) set / clear of one latch [ROM]: ENOS
 *                            (flash 0x2178EC) writes bit 7 to one or the
 *                            other by its argument and always bit 9 to
 *                            +32; the 0x150800 block's start-up (flash
 *                            0x21777C) writes bit 9 to +30 first. Read
 *                            back as the latch from both [HYP]. Looks like
 *                            enables or resets for the 0x150800 block.
 *     +150034/+150036 (16 bit) a second set / clear pair [ROM], only ever
 *                            written: the bootstrap (0x3A98) writes 0x20,
 *                            then 4 to +34; ENOS writes bit 4 or bit 10
 *                            to one or the other by its argument (flash
 *                            0x1BDF7C, 0x1BDFA8); its audio driver
 *                            (Hw_audio.c) writes bit 4 to +36 before it
 *                            sets up +15043A (0x254B30) and to +34 (0x254B24),
 *                            and bit 7 to both around its use of the block
 *                            at +150B00 (0x29CC36-0x29CD56). [HYP] one latch
 *                            like +30/+32: +34 sets, +36 clears, both read
 *                            it back. Looks like clock or reset controls of
 *                            those blocks.
 *     +150500..+15057F       FBUS, the serial service port on the
 *                            system connector [ROM: ENOS Hw_fbus.c,
 *                            flash 0x1BB5E4 and 0x1BDC00-0x1BE200, sets it
 *                            to 115200 bit/s]. Nothing is attached, so it
 *                            is modelled as storage, except:
 *         +04  read: line status. The driver's sleep path waits for
 *              bits 7-8 (and checks bits 6-8) to be set, its error path
 *              reads bits 4, 5, 7 and 8. Reads 0x1C0 [HYP: transmitter
 *              empty and the line idle]; writes are kept apart.
 *         +14  events [ROM]: euart1.pdd, the Symbian serial driver
 *              on this port, empties the transmit FIFO (waits until
 *              the two nibbles of +5C match) and then waits, with
 *              interrupts off, for bit 2 here; its interrupt handler
 *              tests bit 4 and writes 0x10 back. [HYP] Bit 2 =
 *              transmission finished, written 1 clears a bit. Nothing
 *              is sent anywhere, so bit 2 always reads 1.
 *     second-level interrupt groups (16 bit) [ROM]: ENOS's two interrupt
 *     tables (flash 0x312AD4 and 0x2CDDF8, 20-byte entries: pending,
 *     disable, enable, bit, width) give seven groups, each laid out like
 *     an INTC bank:
 *         group 0: pending +1500B8, disable +150008, enable +15000A
 *         group 1: pending +1500BA, disable +15000C, enable +15000E
 *         group 2: pending +150100, disable +150010, enable +150012
 *         group 3: pending +150102, disable +150014, enable +150016
 *         group 4: pending +150104, disable +150018, enable +15001A
 *         group 5: pending +150106, disable +15001C, enable +15001E
 *         group 6: pending +150108, disable +150020, enable +150022
 *     (ENOS numbers groups 2-6 as interrupts 0x400-0x442; the second
 *     table goes on with IRQ bank 0 as +120110, +12010C, +120108, which
 *     matches how that bank is modelled.) ENOS acknowledges by writing the
 *     bit to pending (flash 0xC08BC), enables through "enable" (0xC0924),
 *     disables through "disable" (0xC098C). Pending is write-1-to-clear;
 *     disable and enable read the enable mask [HYP]. A phone reads
 *     pending as 0x0220, 0x0001, 0x0002, 0x2011, 0x0400 for groups 2-6
 *     [DEV]. Which INTC source each group drives is not known; no device
 *     raises a group source yet.
 *     +150200 (16 bit)       GENIO ports A (pins 0-15) and B (16-31) [ROM]
 *                            from ENOS's pin table (Hw_io.c, flash
 *                            0x2E6610: set, clear, input, direction,
 *                            config and mask for every pin):
 *         +02/+06  A/B set: writing ORs into the output latch; reads
 *                  the latch [DEV] (phone: 0x1018 / 0x0007)
 *         +04/+08  A/B clear: writing clears latch bits; reads the
 *                  latch inverted [DEV] (phone: 0xEFE7 / 0xFFF8)
 *         +0A/+0C  A/B input levels. Read on a phone at run time
 *                  [DEV]: 0x3C56 / 0x119F; the rocker lines (GENIO 1, 2,
 *                  10, 11, 13) and the music key (GENIO 28) read 1, so
 *                  the keys are active low. The emulator returns these
 *                  idle levels [CAL]; which pins follow the latch is
 *                  not known yet.
 *         +0E/+10  A/B direction, +12/+14 A/B configuration: storage
 *                  (phone: 0xD371 / 0xEE37, 0xD3F1 / 0xEFFF)
 *         +00      written by the MBUS and self-test code below: storage
 *     +15021C..+150239       MBUS, Nokia's one-wire accessory bus [ROM:
 *                            ENOS Hw_mbus.c, flash 0x1B9C80-0x1BA020; its
 *                            interrupt is bit 5 of interrupt group 2]
 *         +1C      control: bit 9 drives the line. Bit 15 starts a
 *                  reset or bit-rate load: hw_mbus_bitrate_set() writes it
 *                  after +46 and waits for it to read 0 (flash 0x1B9FEA).
 *                  It completes at once here [HYP: its duration is not
 *                  known]; a phone reads it as 0.
 *         +1E      line: bit 7 is the level driven, bit 6 the level
 *                  sensed. ENOS self-tests the loop (flash 0x2A6624): it
 *                  drives bit 7 high, then low, and expects bit 6 to
 *                  follow, else it reports 2. A phone reads +1C 0x100F,
 *                  +1E 0x0050 [DEV]: not driven, bit 6 = 1. Modelled as a
 *                  pulled-up wire with nothing attached [HYP]: bit 6 reads
 *                  bit 7 while +1C bit 9 is set, else 1.
 *         +20, +22, +38  configuration and data (+20 gets bits 1-2 set,
 *                  +22 and +38 are read-modify-written): storage
 *     +150420 (16 bit)       serial bus to the companion chips   [ROM]
 *                            (bootstrap 0x360C, 0x3694; kernel 0x50382D08):
 *         +20  frame length in bits - 1 (15 for 16-bit registers, 7 for
 *              8-bit ones; the bootstrap sets bit 7 for one write)
 *         +22  register address: bits 0-7 and 9; bit 8 set for a read.
 *              A read starts when this is written; bit 10 reads 1 when
 *              the transfer has finished
 *         +24  data bits 16-31, for frames longer than 16 bits
 *         +26  data bits 0-15; for a write, writing it starts the
 *              transfer (both the bootstrap and the kernel write the
 *              address first and the data after)
 *              [HYP] Nokia's CBUS to the UEM power and audio chip. The
 *              chips are not modelled: each register keeps what was last
 *              written (the kernel checks that with 0xAAAA in register
 *              0x36), others read 0, and transfers finish at once [CAL].
 *     +120A00 + 0x20*n       timer n (0..5)                     [ROM]
 *         +04  mode (the kernel writes it 6 times, reading it
 *              back in between, before relying on it)
 *         +08  served: software's own flag (the bootstrap's interrupt
 *              handler sets it, its wait loop at 0x3268 polls it)
 *         +0C  prescaler (0 in all six on a running phone)
 *         +10  counter, counting down
 *         +18  reload
 *              [DEV] Timer 0 is mode 2 with reload 406250. Five paired
 *              Timer0/Timer5 intervals, using timer 5's nominal 32768 Hz
 *              rate, strongly support a 26 MHz timer-0 input: predictions
 *              match within 689 cycles (less than one timer-5 tick, about
 *              793 timer-0 cycles). This supersedes the earlier ~0.8 MHz
 *              estimate based on coarse wall-clock intervals. Timer 5's
 *              rate is consistent with 32768 Hz [DEV].
 *              [HYP] Other mode-1 timers use that rate; other mode-2 timers
 *              use 26 MHz. Reaching zero raises interrupt source n and
 *              reloads; writing a counter of 0 leaves it idle.
 *              [ROM] The timer-event code (flash 0x50322A64-0x50322B74)
 *              configures timer selector 0x20 in mode 1, schedules deadlines
 *              in its counter, and scales milliseconds by 26000. [DEV] Five
 *              snapshots during a pending 5-second RTimer request still showed
 *              timer 1 mode 0; its counter was non-monotonic, so no rate was
 *              derived. [HYP] The ROM scale suggests 26 MHz, but the live
 *              mode-1 rate and the path that activates it remain unverified.
 *     +120C00                general-purpose pins [ROM]:
 *         +04  read: pin levels
 *         +0C  write: set output bits (1 = set)
 *         +10  write: clear output bits (1 = clear)
 *         +14  direction, 1 = input [ROM: sit.dll (0x503F3200) makes
 *              pin 0 an input and drives pins 1 and 18; adspctrl.ldd
 *              reads pin 0 and drives pin 1; ekeyb.dll switches pin 19
 *              between input and driven low, the open-drain way]
 *         +18  read-modify-write by the kernel (flash 0xA5704, mask
 *              077472F4) [HYP] pin function or pull set-up; stored
 *              An output pin reads back its own level [HYP]; inputs read
 *              gpio_in, 0 until the chip on the other end is modelled,
 *              except pin 0, the audio DSP's answer (see gpio_levels).
 *              Pin 9 is the USB cable [ROM: adspctrl.ldd samples it every
 *              millisecond (0x510E9DFC, "IrqGPIO9High"/"Low"), takes 50
 *              equal samples as its level and answers control 7 with 0
 *              while it is high (0x510E99E8); adspserver.exe then sets
 *              the System Agent state 0x101F5CE1 to 1 (0x510EAFC8), which
 *              shows the USB icon and leaves the memory card to the USB
 *              side, unmounted] [SCH: VBUS drives "WD2 USB detect" high,
 *              pulled down without a cable]. No cable is modelled: low.
 *     +14B000 (16 bit)       read: 0082 on a phone [DEV]; the kernel
 *                            (flash 0xBF3E4) compares it with 107F to
 *                            pick a hardware variant: [HYP] a chip
 *                            revision, read-only. (+14B002/+14B004 are
 *                            written by the DSP loader, stored.)
 *     +148000, +14A000       two more DPLLs [ROM]: one kernel driver
 *                            (flash 0x1B7E90) accepts exactly these
 *                            three bases and writes 2000 (bit 13
 *                            only: [HYP] TI "IOB", PLL off) to +148000.
 *                            Same model; they do not set the CPU clock
 *                            (what they clock is unknown, [HYP] DSP and
 *                            peripherals).
 *     +149000                DPLL control. [ROM] the bootstrap
 *                            writes 2210 and waits for bit 0.
 *                            [HYP] the TI DPLL layout this value
 *                            fits: bit 0 lock, bit 4 enable,
 *                            bits 5-6 divider - 1, bits 7-11
 *                            multiplier; 2210 = 26 MHz x 4 =
 *                            104 MHz, the CPU's top speed (service
 *                            manual). Locks at once [CAL].
 *     +150004 (16 bit)       bootstrap writes 0x80; role unknown [ROM]
 *
 * Chip id (serial bus register 0x80, read as command 0x180) [ROM]: the
 * kernel (0x50383038) needs bits 8-15 to read 0x04, else it faults.
 * [HYP] 0x0400 until a phone's value is read.
 *
 * UEM ADC (serial bus) [ROM]: the bootstrap (0x3138) writes 0x6800 to
 * register 0x239, waits, and reads a 10-bit result from 0x3A: the
 * battery's BSI resistor. Above 0x3DD (no battery) it stops; 5-93 is a
 * factory test jig, which skips the start-up timer wait (0x3268). The
 * Symbian kernel makes the same measurement (0x503831E0) and turns it
 * into the start-up reason ENOS reads: 5-49 LOCAL mode (factory), 50-93
 * TEST mode, 380-590 a Nokia battery, anything else "other". A phone in
 * LOCAL mode never starts its user interface. [HYP] 0x1E0, inside the
 * battery band, for every channel until the ADC channels are modelled. */
#include "asic.h"

#include <string.h>

#include "keys.h"
#include "log.h"

/* [CAL] Wait states of the ASIC register bus, in CPU cycles. */
#define ASIC_COST_N 4
#define ASIC_COST_S 4

/* [CAL] On-chip RAM access cost. */
#define ISRAM_COST 1

#define INTC_IRQ   0x120100u
#define INTC_FIQ   0x1201C0u
#define INTC_STEP  0x40u
#define TIMER_BASE 0x120A00u
#define TIMER_STEP 0x20u
#define DPLL_BASE  0x148000u /* three DPLLs, 0x1000 apart */
#define DPLL_CPU   1         /* the one at 0x149000 */
#define GPIO       0x120C00u
#define LCD_IF     0x121200u
/* MMC host controller and card, see mmc.h. */
#define MMC             0x120600u
#define LCD_IDLE        0x4u
#define LCD_CFG_PIXELS  0x80000000u /* +00 bit 31: +08 carries picture data */
#define LCD_CFG_MODE(c) (((c) >> 16) & 0xFFFu)
#define LCD_MODE_CMD    0x920u
#define LCD_RAMWR       0x5Cu
#define DMA_CFG         0x120060u
#define DMA_BASE        0x120300u
#define DMA_STEP        0x40u
#define DMA_SRC0        6    /* bank 0 interrupt source of channel 0 */
#define DMA_WORD_NS     150u /* [HYP] time per 32-bit word moved */
static void dma_finish(NgAsic *a, int ch);
#define CHIP_REV       0x14B000u
#define CHIP_REV_VALUE 0x0082u
#define FRAME          0x150112u
#define GENIO          0x150200u
static const u32 grp_pending[NG_IRQ_GROUPS] = {
    0x1500B8u, 0x1500BAu, 0x150100u, 0x150102u, 0x150104u, 0x150106u, 0x150108u
};
static const u32 grp_disable[NG_IRQ_GROUPS] = {
    0x150008u, 0x15000Cu, 0x150010u, 0x150014u, 0x150018u, 0x15001Cu, 0x150020u
};
static const u32 grp_enable[NG_IRQ_GROUPS] = {
    0x15000Au, 0x15000Eu, 0x150012u, 0x150016u, 0x15001Au, 0x15001Eu, 0x150022u
};
#define SETCLR             0x150030u
#define SETCLR2            0x150034u
#define CLKMODE            0x150002u
#define CLKMODE_TYPE       0x0078u /* bits 3-6, the system type */
#define FBUS               0x150500u
#define FRAME_CMP_BIT      0x0100u /* group 2, see the frame counter */
#define FRAME_TICK_BIT     0x0080u
#define FBUS_STATUS_IDLE   0x01C0u /* [HYP] see the FBUS notes above */
#define FBUS_EVENTS        0x14u   /* event register, see the FBUS notes */
#define FBUS_TX_DONE       0x0004u
#define RESET_CTRL         0x150000u
#define RESET_REQ          0x000Cu /* bits written to reset the phone */
#define RESET_REASON       0x428Eu /* on-chip RAM byte with the reason (mirrored) */
#define FRAME_RELOAD_RESET 0x9Fu
#define SBUS               0x150420u
#define SBUS_READ          0x0100u
#define SBUS_DONE          0x0400u

/* [ROM] UEM register 0x3F: when the bootstrap's power-on timer expires
 * (flash 0x3090) it goes on only if bit 1 is set; otherwise, unless a
 * charger or alarm started the phone (UEM 0x35 bits 3-4, 0x2ECC), it
 * switches the phone off (0x2F60). [HYP] bit 1 is the power key, held
 * down for the first 1.5 s after power-on: the press that switched the
 * phone on. */
#define UEM_STATUS     0x3Fu
#define UEM_POWER_KEY  0x0002u
#define POWER_KEY_HOLD (3u * 32768u / 2u)

/* UEM ADC [ROM]: software writes the channel to bits 11-15 of register
 * 0x39 (or 0x139: the bootstrap and the Symbian kernel use that one) and
 * reads the 10-bit result from 0x3A. Channels seen: 13 the battery's BSI
 * resistor (bootstrap 0x3138, kernel 0x503831E0), 25 read eight times in
 * a row by ENOS's battery check, 3, 5, 12 and 23 by the kernel at start-up.
 * [HYP] values of a phone on a charged Nokia battery, no charger: */
#define UEM_ADC_CTRL 0x39u
#define ADC_CH_BSI   13u
#define ADC_CH_VBAT  25u

static u32 uem_adc(const NgAsic *a)
{
    switch ((unsigned)(a->adc_sel >> 11)) {
    case ADC_CH_BSI:
        return NG_UEM_ADC_BATTERY;
    case ADC_CH_VBAT:
        return 0x28A; /* 3.9 V: ENOS reads 6.0 mV a step [ROM] */
    default:
        return 0;
    }
}

/* UEM loop-backs for ENOS's power-on self-tests [ROM: St_func.c, flash
 * 0x2A6380-0x2A6900; the pins come from the Hw_io.c pin table]. With a
 * loop bit set in a UEM register, a GENIO output comes back on a GENIO
 * input; the tests drive 1 and 0 and fail on any other reading. UEM
 * addresses as the CBUS driver sends them (its field 0x24 goes to 0x1B):
 *   AUX_DA   A0 -> A1  UEM 0x0A bit 3
 *   EAR_DATA A2 -> A3  UEM 0x1B bit 10
 *   TX_IQ_DP and SIM_CLK  B0 -> B1  UEM 0x0C bit 5, only while
 *            B2 is high: the SIM clock test also checks that the loop
 *            opens with B2 low.
 * What the lines read with a loop open is the idle level [DEV]. */
#define UEM_REG(n) (0x20u + (n))

static u16 loop_bit(u16 in, unsigned to, unsigned from, u16 latch)
{
    return (u16)((in & ~(1u << to)) | (((latch >> from) & 1u) << to));
}

/* --- keypad ----------------------------------------------------------
 *
 * [ROM: ekeyb.dll at 0x50418DD0] The keys are switches between pins. The
 * number keys and most others form a matrix between pin port D (0x150400)
 * and pin port E (0x15040C); the rocker pulls GENIO pins to ground; the
 * power key is UEM register 0x1F bit 1 (see UEM_POWER_KEY).
 *
 * Ports D and E: +0 data (read: the pin levels, bit n = pin n), then four
 * set/clear registers at +2, +4, +8 and +A: writing sets the bits of the
 * low byte and clears those of the high byte (ekeyb.dll's pin modes 2-9,
 * 0x5041A3CC; it changes one pin at a time). +2 drives the pins (mode 2;
 * with data 0 a pin pulls low), +4 enables the keypad interrupt for them
 * (mode 4). [HYP] They read back their state in the low byte.
 *
 * ekeyb.dll reads the lines in 0x5041AA0C (low = active) and decodes them
 * in 0x50419D14 with its key tables (0x5041B10C, 0x5041B11C):
 *          D0     D1     D2     D3     D4     GPIO 19
 *   E0     LSK    Menu
 *   E1     C      [0xB6, not one of our keys]
 *   E2                   RSK    *      #      Edit
 *   E3                   1      2      3      0
 *   E4                   4      5      6      Send
 *   E5                   7      8      9      End
 * When idle it drives D0-D4 and GPIO 19 low and waits with interrupts
 * enabled on rows E0-E5 and the rocker (0x504195xx); its handler for
 * IrqCTSI_IRQ (interrupt 25, 0x5041927C) looks at bit 2 of interrupt
 * group 2 (the matrix) and bits 0xEE of group 3 (the rocker and GENIO 28),
 * then finds the keys by driving one line at a time (0x5041A140) and
 * polling until all are released. A pressed key joins its two lines, so a
 * line reads low when it is driven low or joined to a low line through
 * pressed keys: several keys together ghost as on the phone.
 * Rocker [ROM: 0x50419770 and the group 3 enables at 0x5041A760]: up
 * GENIO 1, right 2, down 10, select 11, left 13 (all port A), active low,
 * and their group 3 bits 5, 7, 1, 2 and 3. [HYP] Interrupts are raised
 * when a line goes low: the matrix one when an enabled row does. */
#define KP_D(n)      (1u << (n))        /* port D pin n */
#define KP_E(n)      (1u << (5u + (n))) /* port E pin n */
#define KP_G19       (1u << 11)
#define KP_ROWS      0x07E0u
#define KP_PORT_D    0x150400u
#define KP_PORT_E    0x15040Cu
#define KP_PIN_COL   0x00080000u /* GPIO 19 */
#define KP_GROUP     2
#define KP_GROUP_BIT 0x0004u
#define ROCKER_GROUP 3

static const struct
{
    u8 key;
    u16 row, col;
} kp_matrix[] = {
    { NG_KEY_LSOFT, KP_E(0), KP_D(0) },
    { NG_KEY_MENU, KP_E(0), KP_D(1) },
    { NG_KEY_CLEAR, KP_E(1), KP_D(0) },
    { NG_KEY_RSOFT, KP_E(2), KP_D(2) },
    { NG_KEY_STAR, KP_E(2), KP_D(3) },
    { NG_KEY_HASH, KP_E(2), KP_D(4) },
    { NG_KEY_EDIT, KP_E(2), KP_G19 },
    { NG_KEY_1, KP_E(3), KP_D(2) },
    { NG_KEY_2, KP_E(3), KP_D(3) },
    { NG_KEY_3, KP_E(3), KP_D(4) },
    { NG_KEY_0, KP_E(3), KP_G19 },
    { NG_KEY_4, KP_E(4), KP_D(2) },
    { NG_KEY_5, KP_E(4), KP_D(3) },
    { NG_KEY_6, KP_E(4), KP_D(4) },
    { NG_KEY_SEND, KP_E(4), KP_G19 },
    { NG_KEY_7, KP_E(5), KP_D(2) },
    { NG_KEY_8, KP_E(5), KP_D(3) },
    { NG_KEY_9, KP_E(5), KP_D(4) },
    { NG_KEY_END, KP_E(5), KP_G19 },
};

static const struct
{
    u8 key;
    u16 genio; /* port A pin */
    u16 bit;   /* in interrupt group 3 */
} kp_rocker[] = {
    { NG_KEY_UP, 1u << 1, 0x20u },
    { NG_KEY_RIGHT, 1u << 2, 0x80u },
    { NG_KEY_DOWN, 1u << 10, 0x02u },
    { NG_KEY_SELECT, 1u << 11, 0x04u },
    { NG_KEY_LEFT, 1u << 13, 0x08u },
};

static void grp_raise(NgAsic *a, int g, u16 bits);

/* Key lines driven low by the phone (KP_ bits). */
static u32 kp_driven_low(const NgAsic *a)
{
    u32 low = 0;
    int p, n;
    for (p = 0; p < 2; p++) {
        for (n = 0; n < (p ? 6 : 5); n++) {
            if ((a->port_mode[p][0] >> n) & 1u && !((a->port_data[p] >> n) & 1u)) {
                low |= p ? KP_E(n) : KP_D(n);
            }
        }
    }
    if (!(a->gpio_input & KP_PIN_COL) && !(a->gpio_out & KP_PIN_COL)) {
        low |= KP_G19;
    }
    return low;
}

/* Key lines that read low: driven low, or joined to a low one by keys. */
static u32 kp_lines_low(const NgAsic *a)
{
    u32 low = kp_driven_low(a), before;
    size_t i;
    do {
        before = low;
        for (i = 0; i < sizeof kp_matrix / sizeof kp_matrix[0]; i++) {
            if ((a->keys & NG_KEY_BIT(kp_matrix[i].key)) && (low & (kp_matrix[i].row | kp_matrix[i].col))) {
                low |= kp_matrix[i].row | kp_matrix[i].col;
            }
        }
    } while (low != before);
    return low;
}

/* Port D or E pin levels: driven pins read their data, the others are
 * pulled up [HYP] unless a key pulls them low. */
static u16 kp_port_levels(const NgAsic *a, int p)
{
    u32 low = kp_lines_low(a);
    u16 drive = a->port_mode[p][0];
    u16 lv = (u16)((a->port_data[p] & drive) | (0xFFu & ~drive));
    int n;
    for (n = 0; n < (p ? 6 : 5); n++) {
        if (low & (p ? KP_E(n) : KP_D(n))) {
            lv &= (u16) ~(1u << n);
        }
    }
    return (u16)((a->port_data[p] & 0xFF00u) | lv);
}

/* After the keys or the pins changed: raise the matrix interrupt when an
 * enabled row has gone low. */
static void kp_update(NgAsic *a)
{
    u32 low = kp_lines_low(a), fell = low & ~(u32)a->kp_low, enabled = 0;
    int n;
    for (n = 0; n < 6; n++) {
        if ((a->port_mode[1][1] >> n) & 1u) {
            enabled |= KP_E(n);
        }
    }
    a->kp_low = (u16)low;
    if (fell & KP_ROWS & enabled) {
        grp_raise(a, KP_GROUP, KP_GROUP_BIT);
    }
}

void ng_asic_set_keys(NgAsic *a, u32 keys)
{
    u32 pressed = keys & ~a->keys;
    u16 bits = 0;
    size_t i;
    a->keys = keys;
    for (i = 0; i < sizeof kp_rocker / sizeof kp_rocker[0]; i++) {
        if (pressed & NG_KEY_BIT(kp_rocker[i].key)) {
            bits |= kp_rocker[i].bit;
        }
    }
    if (bits) {
        grp_raise(a, ROCKER_GROUP, bits);
    }
    kp_update(a);
}

static u32 kp_read(const NgAsic *a, u32 off)
{
    int p = off >= KP_PORT_E;
    u32 r = off - (p ? KP_PORT_E : KP_PORT_D);
    if (r == 0) {
        return kp_port_levels(a, p);
    }
    return a->port_mode[p][r == 2 ? 0 : r == 4 ? 1
                                    : r == 8   ? 2
                                               : 3];
}

static void kp_write(NgAsic *a, u32 off, u16 v)
{
    int p = off >= KP_PORT_E;
    u32 r = off - (p ? KP_PORT_E : KP_PORT_D);
    if (r == 0) {
        a->port_data[p] = v;
    } else {
        u8 *m = &a->port_mode[p][r == 2 ? 0 : r == 4 ? 1
                                          : r == 8   ? 2
                                                     : 3];
        *m = (u8)((*m | (v & 0xFFu)) & ~(v >> 8));
    }
    kp_update(a);
}

static int kp_reg(u32 off)
{
    u32 r;
    if (off >= KP_PORT_D && off < KP_PORT_D + 0xC) {
        r = off - KP_PORT_D;
    } else if (off >= KP_PORT_E && off < KP_PORT_E + 0xC) {
        r = off - KP_PORT_E;
    } else {
        return 0;
    }
    return r == 0 || r == 2 || r == 4 || r == 8 || r == 0xA;
}

static u16 genio_input(const NgAsic *a, int port)
{
    u16 in = a->genio_in[port], latch = a->genio_latch[port];
    size_t i;
    if (port == 0) {
        for (i = 0; i < sizeof kp_rocker / sizeof kp_rocker[0]; i++) {
            if (a->keys & NG_KEY_BIT(kp_rocker[i].key)) {
                in = (u16)(in & ~kp_rocker[i].genio);
            }
        }
    }
    if (port == 0) {
        if (a->sbus_regs[UEM_REG(0x0A)] & 0x0008u) {
            in = loop_bit(in, 1, 0, latch);
        }
        if (a->sbus_regs[UEM_REG(0x1B)] & 0x0400u) {
            in = loop_bit(in, 3, 2, latch);
        }
    } else if ((a->sbus_regs[UEM_REG(0x0C)] & 0x0020u) && (latch & 0x4u)) {
        in = loop_bit(in, 1, 0, latch);
    }
    return in;
}

static u32 sbus_index(u16 cmd)
{
    return (cmd & 0xFFu) | ((cmd >> 1) & 0x100u);
}

static u32 sbus_mask(const NgAsic *a)
{
    u32 bits = (a->sbus_len & 31u) + 1;
    return bits >= 32 ? ~0u : (1u << bits) - 1;
}

static u16 lprf_read(NgAsic *a, u32 reg);
static void lprf_write(NgAsic *a, u32 reg, u16 v);
#define LPRF_BASE 0xA0u /* serial bus device 5: registers 0xA0-0xBF */

/* Zocus, the current sensor, is serial bus device 4 (registers 0x80-0x9F;
 * cbus.dll's table at 0x50383574 gives ENOS's logical registers 0x2D-0x45
 * as device 4 registers 0-0x18) [ROM]. Register 0x80 is its chip id (see
 * NG_SBUS_ID). ENOS's current measurement (0x51653CA4, answering the
 * start-up self-test ST_CURRENT_CONS_TEST through resource 0x17) reads:
 *     0x8F  a reference count; outside 1140-2650 it reports error 32765
 *     0x95  the current sample (signed); 0 gives error 32766
 *     0x8E  for the other measurement mode; must be 1 to 0xFFFF - 0x8F
 * and turns them into the current with 0.5, 2200 and 1.0742: about
 * (0x95 / 0x8F - 0.5) x 2200 mA (a sample of 64 gave -1037). The self-test
 * fails when both of its two measurements are an error.
 * [HYP] No sensor is modelled: these registers read fixed values, about
 * -100 mA, until a phone's values are read. */
#define ZOCUS_REF        0x8Fu
#define ZOCUS_SAMPLE     0x95u
#define ZOCUS_REF_VALUE  2200u /* [HYP] mid-range, the constant ENOS uses */
#define ZOCUS_SAMPLE_VAL 1000u /* [HYP] */

/* UEM real-time clock [ROM: rtc.dll at 0x5034DE20]. rtc.dll reads the
 * time of day from UEM registers 0x11 (seconds, 6 bits), 0x12 (minutes,
 * 6 bits) and 0x13 (hours, 5 bits), cbus.dll's logical registers 32-34,
 * then the seconds again until they hold still (0x5034F374). UEM register
 * 1 (8 bits) counts days: it adds them to a date it keeps itself
 * (0x5034F728). Registers 2 and 3 are the alarm (minutes; hours with
 * bit 7 set to enable it), 0x15 and 0x16 control registers. 0x12 and
 * 0x13 written are other, write-only registers (cbus.dll logical 0x12 and
 * 0x13): writes keep going to storage. The clock runs on the 32 kHz
 * sleep clock and keeps running through a reset; the host sets where it
 * starts (rtc_start), which a phone's battery-backed clock would hold.
 * UEM register 4 says whether the clock was set: at start-up rtc.dll
 * treats the clock as never set (and the phone asks for the time) when it
 * reads 0 or the day counter reads 255 (0x5034E0DC); once the time is set
 * it writes 0xC0 to bits 6-7 (0x5034ED6C). The battery keeps registers 2-4
 * through a reset. [HYP] They power on as on a phone whose battery kept
 * its clock running: no alarm, register 4 0xC0. */
#define UEM_RTC_DAY       0x21u
#define UEM_RTC_SET       0x24u
#define UEM_RTC_SET_VALUE 0xC0u
#define UEM_RTC_SEC       0x31u
#define UEM_RTC_MIN       0x32u
#define UEM_RTC_HOUR      0x33u

static u64 rtc_seconds(const NgAsic *a)
{
    return a->rtc_start + a->clock32k / 32768u;
}

static void sbus_command(NgAsic *a, u16 cmd)
{
    if (cmd & SBUS_READ) {
        u32 v = a->sbus_regs[sbus_index(cmd)];
        if (sbus_index(cmd) == UEM_STATUS && (a->clock32k < POWER_KEY_HOLD || (a->keys & NG_KEY_BIT(NG_KEY_POWER)))) {
            v |= UEM_POWER_KEY;
        }
        if (sbus_index(cmd) == NG_UEM_ADC_RESULT) {
            v = uem_adc(a);
        }
        if ((sbus_index(cmd) & 0x1E0u) == LPRF_BASE) {
            v = lprf_read(a, sbus_index(cmd) & 0x1Fu);
        }
        if (sbus_index(cmd) == ZOCUS_REF) {
            v = ZOCUS_REF_VALUE;
        }
        if (sbus_index(cmd) == ZOCUS_SAMPLE) {
            v = ZOCUS_SAMPLE_VAL;
        }
        switch (sbus_index(cmd)) {
        case UEM_RTC_SEC:
            v = (u32)(rtc_seconds(a) % 60u);
            break;
        case UEM_RTC_MIN:
            v = (u32)(rtc_seconds(a) / 60u % 60u);
            break;
        case UEM_RTC_HOUR:
            v = (u32)(rtc_seconds(a) / 3600u % 24u);
            break;
        case UEM_RTC_DAY:
            v = (u32)(rtc_seconds(a) / 86400u % 256u);
            break;
        default:
            break;
        }
        v &= sbus_mask(a);
        a->sbus_data = (u16)v;
        a->sbus_data_hi = (u16)(v >> 16);
        a->sbus_cmd = (u16)(cmd | SBUS_DONE);
    } else {
        a->sbus_cmd = (u16)(cmd & ~SBUS_DONE); /* waits for its data */
    }
}

static void sim_uem(NgAsic *a, u32 v);
static void adsp_power(NgAsic *a);
#define UEM_ADSP     0x10u /* UEM register of the audio DSP, see adsp_power */
#define UEM_ADSP_RUN 0x0020u

static void sbus_write_data(NgAsic *a, u16 lo)
{
    a->sbus_data = lo;
    if (a->sbus_cmd & (SBUS_READ | SBUS_DONE)) {
        return;
    }
    a->sbus_regs[sbus_index(a->sbus_cmd)] = (((u32)a->sbus_data_hi << 16) | lo) & sbus_mask(a);
    if ((sbus_index(a->sbus_cmd) & 0xFFu) == UEM_ADC_CTRL) {
        a->adc_sel = (u16)a->sbus_regs[sbus_index(a->sbus_cmd)];
    }
    if (sbus_index(a->sbus_cmd) == 0x28u) {
        sim_uem(a, a->sbus_regs[0x28]);
    }
    if (sbus_index(a->sbus_cmd) == UEM_REG(UEM_ADSP)) {
        adsp_power(a);
    }
    if ((sbus_index(a->sbus_cmd) & 0x1E0u) == LPRF_BASE) {
        lprf_write(a, sbus_index(a->sbus_cmd) & 0x1Fu, lo);
    }
    a->sbus_cmd |= SBUS_DONE;
}
#define SYSCLK_HZ     26000000u
#define TIMER_SLOW_HZ 32768u    /* timer 5 nominal rate [DEV]; other mode 1 timers [HYP] */
#define TIMER_FAST_HZ SYSCLK_HZ /* timer 0 [DEV]; other mode 2 timers [HYP] */

/* Registers the ROM only writes or read-modify-writes, so far: modelled as
 * storage that reads back what was written (reset value 0 [HYP]) until
 * their role is known. Each entry says where the ROM uses it. */
typedef struct
{
    u32 off;  /* from the start of the peripheral window */
    int size; /* access width in bytes */
    const char *use;
} PlainReg;

static const PlainReg plain_regs[] = {
    { 0x14F008, 2, "[ROM] bootstrap 0x617C sets bit 1 (read-modify-write, IRQs off)" },
    { 0x14F010, 2, "[ROM] bootstrap 0x61F0 sets bits 4 and 6 (read-modify-write, IRQs off)" },
    { 0x150000, 2, "[ROM] bootstrap 0x2EA0 tests bits 1-3; when any is set it runs the SDRAM pattern test (0x60BC) [HYP] reset causes other than power-on, so 0 after power-on. ENOS's reset routine (0x514C1138) and the Symbian kernel's restart (0x50324240) store a reason byte at 0x0C00428E, write 4 here (ENOS: 8 for its reason 12) and loop: [HYP] a reset request, see RESET_REQ" },
    { 0x15021A, 2, "[ROM] kernel 0x50382E64 read-modify-write (mask 0xFFF9, value 6)" },
    { 0x150216, 2, "[ROM] kernel 0x50382E74 sets bits 4-5 (read-modify-write)" },
    { 0x14F00A, 2, "[ROM] kernel 0x503F3278 and 0x503F3288 set bits 10-11 and 0-3 (read-modify-write)" },
    { 0x14F000, 2, "[ROM] kernel, called from 50348C28: configuration (read-modify-write or write)" },
    { 0x14F006, 2, "[ROM] kernel, called from 50348C64: configuration (read-modify-write or write)" },
    { 0x14F004, 2, "[ROM] kernel, called from 50348C84: configuration (read-modify-write or write)" },
    { 0x120074, 4, "[ROM] kernel, called from 5032272C: configuration (read-modify-write or write)" },
    { 0x150024, 2, "[ROM] kernel, called from 50322738: configuration (read-modify-write or write)" },
    { 0x150028, 2, "[ROM] kernel, called from 50322744: configuration (read-modify-write or write)" },
    { 0x120044, 4, "[ROM] kernel, called from 503227AC: configuration (read-modify-write or write)" },
    { 0x14D000, 2, "[ROM] kernel, called from 50324334: configuration (write, or read-modify-write)" },
    { 0x14D002, 2, "[ROM] kernel, called from 50324340: configuration (write, or read-modify-write)" },
    { 0x14D004, 2, "[ROM] kernel, called from 5032434C: configuration (write, or read-modify-write)" },
    { 0x14D008, 2, "[ROM] kernel, called from 50324358: configuration (write, or read-modify-write)" },
    { 0x14D00E, 2, "[ROM] kernel, called from 50324360: configuration (write, or read-modify-write)" },
    { 0x14D010, 2, "[ROM] kernel, called from 50324368: configuration (write, or read-modify-write)" },
    { 0x14F012, 2, "[ROM] kernel, called from 514A5718: configuration (write, or read-modify-write)" },
    { 0x14F018, 2, "[ROM] kernel, called from 514A5728: configuration (write, or read-modify-write)" },
    { 0x14F00E, 2, "[ROM] flash driver 0x5167FA8C clears bits 12-13 (read-modify-write, IRQs off); a phone reads 0 [DEV]" },
    { 0x15004A, 2, "[ROM] FBUS code (flash 0x1BDEEA) reads it; 0x1BB6A0 writes 0x10" },
    { 0x15004C, 2, "[ROM] FBUS code (flash 0x1BB5CC) writes 0x10" },
    { 0x150046, 2, "[ROM] MBUS bit-rate divisor: hw_mbus_bitrate_set() (flash 0x1B9F20) writes a divisor chosen by the system type (0xA8 for type 1)" },
    { 0x15011A, 2, "[ROM] MBUS code (flash 0x1BA028) writes 0x62, 0x2E or another value by its argument; a phone reads 0x0062 [DEV]" },
    { 0x15002C, 2, "[ROM] SIM driver (flash 0x217A08) writes its argument (8), halved for some clock settings [HYP] the SIM clock divider" },
    { 0x150006, 2, "[ROM] ENOS (flash 0xC1104) writes 0x28 when bit 0 of its argument is set; its power-down path (0xC10B4) writes 0xFF" },
    { 0x150406, 2, "[ROM] between the port D/E registers of ENOS's pin table; storage [HYP]" },
    { 0x150412, 2, "[ROM] between the port D/E registers of ENOS's pin table; storage [HYP]" },
    { 0x150218, 2, "[ROM] Symbian driver at kernel flash 0x41A1F4 (with +216 and ports D/E: the keypad? [HYP]) read-modify-writes it; a phone reads 0x1360 [DEV]" },
    { 0x150418, 2, "[ROM] the same Symbian driver writes 0 (kernel flash 0x41A2AC)" },
    { 0x15043A, 2, "[ROM] ENOS Hw_audio.c (flash 0x254B30) writes 0x3C00 after writing bit 4 to +150036 and waiting; its only access [HYP] audio interface set-up" },
    { 0x14F01A, 2, "[ROM] ENOS Hw_st.c (flash 0x2A6DC4): on/off switches 0-11 of its 15 \"ST connections\" (table at flash 0x30CD30); a phone reads 0 [DEV]" },
    { 0x14F01C, 2, "[ROM] ENOS Hw_st.c: ST connections 12-14 in bits 0-2; a phone reads 0 [DEV]" },
    { 0x150114, 2, "[ROM] kernel, called from 514C1A0D: configuration (write, or read-modify-write)" },
    { 0x150112, 2, "[ROM] kernel, called from 514C1A0D: configuration (write, or read-modify-write)" },
    { 0x142002, 2, "[ROM] kernel or driver (pc 514C1C36, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x142006, 2, "[ROM] kernel or driver (pc 514C1C3E, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x142008, 2, "[ROM] kernel or driver (pc 514C1C40, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x14200A, 2, "[ROM] kernel or driver (pc 514C1C42, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x14200C, 2, "[ROM] kernel or driver (pc 514C1C44, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x14B002, 2, "[ROM] kernel or driver (pc 514C1C4A, lr 514A6AD0): configuration (write, or read-modify-write)" },
    { 0x14B004, 2, "[ROM] kernel or driver (pc 514C1C4E, lr 514A6AD0): configuration (write, or read-modify-write)" },
};
#define PLAIN_COUNT ((int)(sizeof plain_regs / sizeof plain_regs[0]))
/* C99 compile-time check: the table must fit NgAsic.plain. */
typedef char plain_regs_fit[PLAIN_COUNT <= NG_PLAIN_REGS ? 1 : -1];

static int plain_find(u32 off, int size)
{
    int i;
    for (i = 0; i < PLAIN_COUNT; i++) {
        if (plain_regs[i].off == off && plain_regs[i].size == size) {
            return i;
        }
    }
    return -1;
}

static int dpll_index(u32 off)
{
    if (off < DPLL_BASE || off >= DPLL_BASE + NG_DPLLS * 0x1000u || (off & 0xFFFu)) {
        return -1;
    }
    return (int)((off - DPLL_BASE) >> 12);
}

static u64 rescale_phase(u64 phase, u32 old_hz, u32 new_hz)
{
    return (phase * new_hz + old_hz / 2u) / old_hz;
}

static void dpll_write(NgAsic *a, int n, u32 v)
{
    u32 mult = (v >> 7) & 0x1F, div = ((v >> 5) & 3) + 1, hz = SYSCLK_HZ;
    v &= 0xFFFFu;
    if ((v & 0x10) && mult >= 2) {
        a->dpll[n] = v | 1; /* locked */
        hz = (u32)((u64)SYSCLK_HZ * mult / div);
    } else {
        a->dpll[n] = v & ~1u; /* bypass */
    }
    if (n == DPLL_CPU && hz != a->cpu_hz) {
        u32 old_hz = a->cpu_hz;
        int i;
        ng_asic_advance(a, a->cpu->cycles);
        ng_tone_run(&a->tone, a->cpu->cycles, old_hz);
        a->frame_frac = rescale_phase(a->frame_frac, old_hz, hz);
        for (i = 0; i < NG_TIMERS; i++) {
            a->timer[i].frac = rescale_phase(a->timer[i].frac, old_hz, hz);
        }
        a->cpu_hz = hz;
    }
}

static void clk_request(NgAsic *a, u32 v)
{
    a->clk_ctrl = v;
    if ((v & 0x3) == 0x3) {
        a->clk_ack |= 1u << 27;
    }
    if ((v & 0xC) == 0xC) {
        a->clk_ack |= 1u << 26;
    }
    if (v & 0x20) {
        a->clk_ack |= 1u << 25;
    }
}

static void update_lines(NgAsic *a)
{
    int b, irq = 0, fiq = 0;
    for (b = 0; b < NG_INTC_BANKS; b++) {
        if ((a->source[b] | a->level[b]) & a->irq_enable[b]) {
            irq = 1;
        }
        if ((a->source[b] | a->level[b]) & a->fiq_enable[b]) {
            fiq = 1;
        }
    }
    a->cpu->irq_line = irq;
    a->cpu->fiq_line = fiq;
}

/* Reads of +14: the lowest pending source among `enable`, plus 1; 0 if
 * none, a read that changes nothing (so the CPU's idle skip can count the
 * idle loop's passes). A latched source (a timer) is acknowledged by the
 * read; a source
 * held by an interrupt group stays until the group's handler clears it,
 * since ENOS's idle loop (flash 0xAF5C8) polls +14 of every bank with
 * interrupts masked and then expects them to be taken [ROM]. */
static u32 intc_take(NgAsic *a, int b, u32 enable)
{
    u32 p = (a->source[b] | a->level[b]) & enable;
    int n = 0;
    if (!p) {
        ng_bus_no_effect(a->bus);
        return 0;
    }
    while (!(p & (1u << n))) {
        n++;
    }
    a->source[b] &= ~(1u << n);
    update_lines(a);
    return (u32)n + 1;
}

/* Second-level interrupt groups (see the register map): a group with an
 * enabled pending bit holds its INTC source. */
/* [HYP] Groups 0 and 1 drive source 26, which the kernel enables as an FIQ:
 * ENOS binds its group 0/1 interrupts (ids 0x07-0x16, dispatcher at flash
 * 0xC0A6C) to one kernel interrupt object, and each such binding (308.2M
 * cycles; the SIM's, id 8, at 337.4M) comes with an FIQ enable of source 26
 * and nothing else. Groups 2-6 (dispatcher 0xC06D8) go to source 25. */
static const int grp_source[NG_IRQ_GROUPS] = { 26, 26, 25, 25, 25, 25, 25 };

/* [ROM] Group 2 bits 13 and 14 are ENOS's software interrupts (ids 12
 * and 13, bound at flash 0xA5470): to run its deferred calls ENOS only
 * sets the enable bit (0xA5594, 0xA56A0), and the handler clears the
 * enable bit once its queue is empty (0xA5450); nothing writes their
 * pending bits. [HYP] So they read as always pending. Bit 12 (id 0x403)
 * works the same way [ROM]: 0x514A2724 queues a call and enables it, its
 * handler 0x514A2608 runs the queue and disables it again. The Symbian
 * helper driver's requests to ENOS (EStart's start-up query) go through
 * that queue, so without it the boot stops in EStart. */
static const u16 grp_soft[NG_IRQ_GROUPS] = { 0, 0, 0x7000u, 0, 0, 0, 0 };

/* A group holds its source while it has an enabled pending bit [HYP]. */
static void grp_update(NgAsic *a, int g)
{
    int id = grp_source[g], h, on = 0;
    u32 bit;
    if (id < 0) {
        return;
    }
    for (h = 0; h < NG_IRQ_GROUPS; h++) {
        if (grp_source[h] == id && ((a->grp_pend[h] | grp_soft[h]) & a->grp_en[h])) {
            on = 1;
        }
    }
    bit = 1u << (id & 31);
    if (on) {
        a->level[id >> 5] |= bit;
    } else {
        a->level[id >> 5] &= ~bit;
    }
    update_lines(a);
}

static void grp_raise(NgAsic *a, int g, u16 bits)
{
    a->grp_pend[g] |= bits;
    grp_update(a, g);
}

/* The MMC controller's interrupt lines (bank 0 sources 21-24) are levels. */
static void dma_card_wake(NgAsic *a);

static void mmc_lines(NgAsic *a)
{
    int id;
    for (id = NG_MMC_SRC_DATA_IDLE; id <= NG_MMC_SRC_CMD_RDY; id++) {
        u32 bit = 1u << (id & 31);
        if (ng_mmc_line(&a->mmc, id)) {
            a->level[id >> 5] |= bit;
        } else {
            a->level[id >> 5] &= ~bit;
        }
    }
    update_lines(a);
    dma_card_wake(a);
}

void ng_asic_set_source(NgAsic *a, int id, int level)
{
    u32 bit;
    if (id < 0 || id >= NG_INTC_BANKS * 32) {
        return;
    }
    bit = 1u << (id & 31);
    if (level) {
        a->source[id >> 5] |= bit;
    } else {
        a->source[id >> 5] &= ~bit;
    }
    update_lines(a);
}

/* --- DSP stand-in ------------------------------------------------------
 *
 * The DSP is not emulated yet. ENOS talks to it through two rings of
 * 16-bit words in the MDI shared memory [ROM] (Hw_mdi.c, descriptor at
 * flash 0x2E76FC; Mdi_t.c reads and writes them):
 *
 *   MCU to DSP  ring +000, 250 words; MCU write index +3E8, DSP read +3EA
 *   DSP to MCU  ring +1F4, 250 words; DSP write index +3EC, MCU read +3EE
 *
 * Each message is a PhoNet frame as a byte stream (media, receiver
 * device, sender device, resource, 16-bit big-endian length, then the
 * length's bytes), padded to whole words, two bytes to a word with the
 * first in the high half (Hw_mdi.c swaps each word's bytes). ENOS signals the DSP with
 * group 2 bit 9 (interrupt 0x406) and takes the DSP's messages on
 * group 2 bit 10 (interrupt 0x405) [ROM].
 *
 * ENOS's start-up (MTC server, Mtc_srv.c) waits for PhoNet device 0x7C
 * to be known to the router (Pn_reg_host.c table at 0x800107B0) and
 * resets the phone when it is not [ROM]. The router learns a device from
 * any message it sends; device registration (resource 0xD0, message 4)
 * is the one meant for it [ROM]. The ENOS DSP loader (flash 0xC1C30)
 * releases the DSP with 500 written to +14B004, after copying its code.
 *
 * [HYP] Device 0x7C is the DSP, and its first message is a registration
 * request, sent DSP_HELLO_DELAY_US after release but not before ENOS has
 * set up the mailboxes (Hw_mdi.c clears the ring indices at 308M cycles,
 * after the release at 284M) and enabled their interrupt. Messages ENOS
 * sends to the DSP are taken and logged; the link check below is
 * answered, and layer 1's messages (resource 0xF0) go to the simulated
 * GSM cell (cell.h), whose answers are dropped when the ring is full.
 *
 * Link check [ROM]: ENOS's MDI receive task (0x514C4970) counts its
 * wake-ups, one for every batch of DSP messages. A supervisor
 * (0x514C4C74, run from 0x514C6738) looks at that count now and then:
 * when the DSP has been quiet it sends it resource 0xDA, message 0
 * (frame 12 7C 00 DA 00 04 00 00 00 00, built at 0x514BD0CC), and when
 * the DSP is still quiet at the next look it resets the phone with
 * reason 9 (0x514C4C9A). [HYP] The DSP answers with the same frame
 * turned around, message id + 1.
 *
 * Tones: for a key tone ENOS sends resource 0xF3, message 0x29, two
 * sub-blocks (frame bytes 8-9, 0 and 1) in two frames, once when the key
 * goes down and once when it goes up [IMG, run with the phone]. In
 * sub-block 0, bytes 10-11 are flags, 00E1h on the press and 00E0h on
 * the release, and bytes 14-17 are the two frequencies of the key's
 * DTMF pair in quarter hertz: key 5 sends 14E0h and 0C08h, 4 x 1336 and
 * 4 x 770 Hz, the pair ENOS's table at flash 0x2DF3DC gives key 5 in
 * hertz (keys 0-9, *, #, A-D); key 1 sends 4 x 1209 and 4 x 697, key #
 * 4 x 1477 and 4 x 941. Other beeps are one tone, the second frequency
 * 0 (1B80h, 1760 Hz, during start-up). [HYP] Flag bit 0 starts the tone and its
 * clearing stops it; bytes 12-13 (5FFFh) are its amplitude, Q15; the
 * rest of sub-block 0, and sub-block 1, are not understood (sub-block 1
 * bytes 12-15 are 0507 0022h on the press and 0504 0020h on the
 * release, perhaps the audio path). The stand-in plays the pair itself
 * (tone.h).
 *
 * DevSound's samples (ring tones, MIDI, digital sounds) [run with the
 * phone]: Symbian's SoundDevice.mda builds its requests with isimsg.dll
 * (builders at 0x503542D2-0x50354928, resource 0xE8: messages 0x19,
 * 0x1C, 0x1E, 0x20, 0x23, 0x27, 0x28, 0x2A) and ENOS's proxies pass them
 * to the DSP's object 1. Seen when a MIDI tone is previewed:
 *   0x20  opens the stream: bytes 14-17 are the sample buffer's physical
 *         address (0x0A061000, in SDRAM); the rest (82 02 15 E0, a
 *         second address 0x0A063BC0, 00 46) is not understood.
 *   0x23  starts it: byte 11 a buffer index (2), bytes 12-13 the samples
 *         a request gets (0x0780).
 *   0x26  (from the DSP) asks for samples; the phone writes them to the
 *         buffer, 16-bit little-endian (the next words correlate only
 *         that way), and answers 0x27 with the index and the count.
 *   0x22, 0x25 (from the DSP) make the phone close the stream (0x2A).
 * MiniBAE.dll mixes MIDI at its rate setting 3, 16000 Hz (0x50B22E00),
 * and the samples' pitches sit on the equal-tempered scale at that rate.
 * [HYP] the DSP plays the stream at 16000 Hz; it answers each request
 * with the message id + 1 and a zero status (0x21 and 0x24 keep the
 * phone going), 0x27 with nothing; it asks for the next samples when
 * one request's worth is left, so two are queued.
 *
 * Volume [run with the phone]: ENOS's Audio_control.c (0x5165947C) sends
 * resource 0xF3 sub-block 1 (frame bytes 8-9, 0 and 1) when a sound
 * starts and when its volume changes. Bytes 12-13 follow the profile's
 * ringing volume: level 3 sends 02 04, 4 sends 03 06, 5 sends 04 08,
 * 7 sends 06 0A; 05 09 (level 6) comes first with every stream, 05 07
 * and 05 04 with key tones, 00 00 at start-up. How the DSP turns them
 * into gain is in its own code. [HYP] byte 12 is the level less one,
 * 0-9; the stand-in plays the stream 3 dB lower (ds_gain) for each level
 * below 10, and not at all when byte 13 is 0. The audio path (ENOS's
 * audio server, resource 0x0B) is not applied.
 */
#define DSP_RELEASE        0x14B004u
#define DSP_RELEASE_RUN    0x0500u
#define DSP_HELLO_DELAY_US 5000u
#define MDI_M2D_RING       0x000u
#define MDI_D2M_RING       0x1F4u
#define MDI_RING_WORDS     250u
#define MDI_M2D_WRITE      0x3E8u
#define MDI_M2D_READ       0x3EAu
#define MDI_D2M_WRITE      0x3ECu
#define MDI_D2M_READ       0x3EEu
#define MDI_D2M_BIT        0x0400u /* group 2 bit 10, interrupt 0x405 */
#define MDI_M2D_TAKEN_BIT  0x0200u /* group 2 bit 9, interrupt 0x406 */
#define PN_DEV_DSP         0x7Cu
#define PN_RES_ROUTER      0xD0u
#define PN_REGISTER_REQ    0x04u
#define PN_RES_LINK_CHECK  0xDAu
#define PN_RES_TONE        0xF3u
#define DSP_MSG_TONE       0x29u
#define PN_RES_DEVSOUND    0xE8u
#define PN_RES_CELL        0xF0u /* layer 1, cell.h */
#define DS_OPEN            0x20u
#define DS_START           0x23u
#define DS_DATA_REQ        0x26u
#define DS_DATA            0x27u
#define DS_STOP            0x28u
#define DS_CLOSE           0x2Au
#define DS_HZ              16000u
#define DS_MAX_LEN         4096u /* samples one request may bring */
#define DS_LEVELS          10u   /* volume levels; the top one is full scale */
#define DS_MUTE            0xFFu /* pcm_cut: silent */

static u16 mdi_get(const NgAsic *a, u32 off)
{
    return (u16)(a->mdi[off] | (a->mdi[off + 1] << 8));
}

static void mdi_put(NgAsic *a, u32 off, u16 v)
{
    a->mdi[off] = (u8)v;
    a->mdi[off + 1] = (u8)(v >> 8);
}

/* Puts a PhoNet frame (bytes, even count) in the DSP-to-MCU ring and
 * raises the MCU's interrupt. */
static void dsp_send(NgAsic *a, const u8 *msg, u32 len)
{
    u32 w = mdi_get(a, MDI_D2M_WRITE), i;
    if (w >= MDI_RING_WORDS) {
        w = 0;
    }
    for (i = 0; i + 1 < len; i += 2) {
        mdi_put(a, MDI_D2M_RING + 2 * w, (u16)((msg[i] << 8) | msg[i + 1]));
        if (++w == MDI_RING_WORDS) {
            w = 0;
        }
    }
    mdi_put(a, MDI_D2M_WRITE, (u16)w);
    grp_raise(a, 2, MDI_D2M_BIT);
}

/* Free words in the DSP-to-MCU ring (one is kept empty). */
static u32 dsp_room(const NgAsic *a)
{
    u32 w = mdi_get(a, MDI_D2M_WRITE), r = mdi_get(a, MDI_D2M_READ);
    if (w >= MDI_RING_WORDS || r >= MDI_RING_WORDS) {
        return 0;
    }
    return (r + MDI_RING_WORDS - w - 1u) % MDI_RING_WORDS;
}

/* NgCellSend: an F0 message from the DSP, dropped when ENOS has left no
 * room for it, as a DSP would have to. */
static void cell_send(void *ctx, u8 id, const u8 *pl, u32 n)
{
    NgAsic *a = (NgAsic *)ctx;
    u8 m[10 + 64] = { 0x12, 0x00, PN_DEV_DSP, PN_RES_CELL, 0, 0, 0x03, 0x01, 0x00, 0 };
    u32 len = 4u + n;
    if (n > sizeof m - 10u) {
        return;
    }
    m[4] = (u8)(len >> 8);
    m[5] = (u8)len;
    m[9] = id;
    memcpy(m + 10, pl, n);
    len = (len + 1u) & ~1u;
    if (dsp_room(a) < (6u + len) / 2u) {
        a->cell_dropped++;
        return;
    }
    dsp_send(a, m, 6u + len);
}

/* The stream's gain, Q15, for each 3 dB step below full scale [HYP]. */
static const u16 ds_gain[DS_LEVELS] = { 32767, 23197, 16423, 11627, 8231,
                                        5827, 4125, 2920, 2067, 1464 };

/* The volume frame (resource 0xF3, sub-block 1): bytes 12-13. */
static void ds_volume(NgAsic *a, u8 level, u8 fine)
{
    a->pcm_cut = !fine ? DS_MUTE : level >= DS_LEVELS - 1u ? 0
                                                           : (u8)(DS_LEVELS - 1u - level);
}

/* Sends the stream's owner a DevSound message with a two-byte payload. */
static void ds_send(NgAsic *a, u8 trans, u8 id, u8 p0, u8 p1)
{
    u8 m[12] = { 0x12, 0x00, PN_DEV_DSP, PN_RES_DEVSOUND, 0x00, 0x06, 0, 0, 0, 0, 0, 0 };
    m[6] = a->pcm_obj;
    m[7] = a->pcm_dsp_obj;
    m[8] = trans;
    m[9] = id;
    m[10] = p0;
    m[11] = p1;
    dsp_send(a, m, sizeof m);
}

static void ds_request(NgAsic *a)
{
    a->pcm_asked = 1;
    ds_send(a, 0, DS_DATA_REQ, 0, 0);
}

/* A DevSound request from the phone (frame b, n bytes). */
static void ds_take(NgAsic *a, const u8 *b, u32 n)
{
    u8 id = b[9];
    if (n < 10) {
        return;
    }
    a->pcm_obj = b[7];
    a->pcm_dsp_obj = b[6];
    switch (id) {
    case DS_OPEN:
        if (n >= 18) {
            a->pcm_buf = (u32)b[14] << 24 | (u32)b[15] << 16 | (u32)b[16] << 8 | b[17];
        }
        a->pcm_open = 1;
        ng_log(NG_LOG_DEBUG, "dsp: sample stream opened, buffer %08X", (unsigned)a->pcm_buf);
        break;
    case DS_START:
        if (n >= 14) {
            a->pcm_len = (u32)(b[12] << 8 | b[13]);
        }
        if (a->pcm_len > DS_MAX_LEN) {
            a->pcm_len = DS_MAX_LEN;
        }
        a->pcm_run = a->pcm_open && a->pcm_len;
        break;
    case DS_DATA:
        if (n >= 14 && a->pcm_run) {
            s16 v[DS_MAX_LEN];
            u32 k, len = (u32)(b[12] << 8 | b[13]);
            int cyc;
            if (len > DS_MAX_LEN) {
                len = DS_MAX_LEN;
            }
            for (k = 0; k < len; k++) {
                s32 x = (s16)ng_bus_read(a->bus, a->pcm_buf + 2 * k, 2, &cyc);
                v[k] = a->pcm_cut == DS_MUTE ? 0 : (s16)((x * ds_gain[a->pcm_cut]) >> 15);
            }
            ng_tone_run(&a->tone, a->cpu->cycles, a->cpu_hz);
            ng_tone_stream(&a->tone, v, (int)len, DS_HZ);
            a->pcm_asked = 0;
            a->pcm_check_at = a->cpu->cycles;
        }
        return; /* no answer [HYP] */
    case DS_STOP:
    case DS_CLOSE:
        a->pcm_run = a->pcm_asked = 0;
        a->pcm_open = id == DS_STOP && a->pcm_open;
        break;
    default:
        break;
    }
    ds_send(a, b[8], (u8)(id + 1u), 0, 0);
    if (id == DS_START && a->pcm_run) {
        ds_request(a);
    }
}

/* Asks for more samples once one request's worth is left to play. */
static void ds_advance(NgAsic *a, u64 now)
{
    u32 level;
    if (!a->pcm_run || a->pcm_asked || now < a->pcm_check_at) {
        return;
    }
    ng_tone_run(&a->tone, now, a->cpu_hz);
    level = ng_tone_stream_level(&a->tone);
    if (level <= a->pcm_len) {
        ds_request(a);
    } else {
        a->pcm_check_at = now + (u64)(level - a->pcm_len) * a->cpu_hz / DS_HZ;
    }
}

/* Takes what ENOS has put in the MCU-to-DSP ring, logging each frame. */
static void dsp_take(NgAsic *a)
{
    u32 w = mdi_get(a, MDI_M2D_WRITE), r = mdi_get(a, MDI_M2D_READ);
    if (w >= MDI_RING_WORDS || r >= MDI_RING_WORDS) {
        return;
    }
    while (r != w) {
        u8 b[64];
        u32 n = 0, words, len, i;
        u32 avail = (w + MDI_RING_WORDS - r) % MDI_RING_WORDS;
        for (i = 0; i < 3 && i < avail; i++) {
            u16 v = mdi_get(a, MDI_M2D_RING + 2 * ((r + i) % MDI_RING_WORDS));
            b[n++] = (u8)(v >> 8);
            b[n++] = (u8)v;
        }
        len = n == 6 ? (u32)((b[4] << 8) | b[5]) : 0;
        words = 3 + (len + 1) / 2;
        if (words > avail) {
            words = avail;
        }
        for (i = 3; i < words && n < sizeof b; i++) {
            u16 v = mdi_get(a, MDI_M2D_RING + 2 * ((r + i) % MDI_RING_WORDS));
            b[n++] = (u8)(v >> 8);
            b[n++] = (u8)v;
        }
        {
            char hex[3 * sizeof b + 1];
            for (i = 0; i < n; i++) {
                static const char d[] = "0123456789ABCDEF";
                hex[3 * i] = d[b[i] >> 4];
                hex[3 * i + 1] = d[b[i] & 15];
                hex[3 * i + 2] = ' ';
            }
            hex[n ? 3 * n - 1 : 0] = 0;
            ng_log(NG_LOG_DEBUG, "dsp: from MCU (%u bytes): %s", (unsigned)(len + 6), hex);
        }
        a->dsp_m2d_msgs++;
        r = (r + words) % MDI_RING_WORDS;
        if (n >= 18 && b[3] == PN_RES_TONE && b[7] == DSP_MSG_TONE && b[8] == 0 && b[9] == 0) {
            u32 f1 = (u32)(b[14] << 8 | b[15]), f2 = (u32)(b[16] << 8 | b[17]);
            int on = b[11] & 1;
            ng_tone_set(&a->tone, a->cpu->cycles, a->cpu_hz, on, (u16)(b[12] << 8 | b[13]), f1, f2);
            ng_log(NG_LOG_DEBUG, "dsp: tone %s, %u.%02u Hz + %u.%02u Hz", on ? "on" : "off",
                   (unsigned)(f1 / 4), (unsigned)(f1 % 4 * 25), (unsigned)(f2 / 4),
                   (unsigned)(f2 % 4 * 25));
        }
        if (n >= 14 && b[3] == PN_RES_TONE && b[7] == DSP_MSG_TONE && b[8] == 0 && b[9] == 1) {
            ds_volume(a, b[12], b[13]);
        }
        if (b[3] == PN_RES_DEVSOUND) {
            ds_take(a, b, n);
        }
        if (n >= 10 && b[3] == PN_RES_CELL && len >= 4) {
            u32 pn = len - 4u < n - 10u ? len - 4u : n - 10u;
            ng_cell_command(&a->cell, a->cpu->cycles, a->cpu_hz, b[9], b + 10, pn, cell_send, a);
        }
        if (n >= 10 && b[3] == PN_RES_LINK_CHECK && len == 4) {
            u8 reply[10];
            memcpy(reply, b, sizeof reply);
            reply[1] = b[2];
            reply[2] = b[1];
            reply[7] = (u8)(b[7] + 1u);
            dsp_send(a, reply, sizeof reply);
        }
    }
    mdi_put(a, MDI_M2D_READ, (u16)r);
    grp_raise(a, 2, MDI_M2D_TAKEN_BIT);
}

static void dsp_release(NgAsic *a)
{
    a->dsp_hello_at = a->cpu->cycles + (u64)a->cpu_hz / 1000000u * DSP_HELLO_DELAY_US;
    a->pcm_open = a->pcm_run = a->pcm_asked = 0;
    a->tone.pcm_n = 0;
    ng_cell_start(&a->cell, a->cpu->cycles, a->cpu_hz);
}

static void dsp_advance(NgAsic *a, u64 now)
{
    if (a->dsp_hello_at && now >= a->dsp_hello_at && (a->grp_en[2] & MDI_D2M_BIT)) {
        static const u8 hello[8] = {
            0x00, 0x00, PN_DEV_DSP, PN_RES_ROUTER, 0x00, 0x02, PN_REGISTER_REQ, 0x00
        };
        a->dsp_hello_at = 0;
        ng_log(NG_LOG_INFO, "dsp: registers as PhoNet device %02X (stand-in)", PN_DEV_DSP);
        dsp_send(a, hello, sizeof hello);
    }
    if (mdi_get(a, MDI_M2D_WRITE) != mdi_get(a, MDI_M2D_READ)) {
        dsp_take(a);
    }
    ds_advance(a, now);
    if ((a->grp_en[2] & MDI_D2M_BIT) && now >= ng_cell_next(&a->cell)) {
        ng_cell_run(&a->cell, now, a->cpu_hz, cell_send, a);
    }
}

/* --- audio DSP stand-in -------------------------------------------------
 *
 * Besides the DSP behind the MDI mailboxes, the phone has an audio DSP, a
 * TI TMS320DA250 ("ADSP") with a program of its own, which is not
 * emulated. Symbian's adspserver.exe talks to it over the serial port at
 * +150500 (euart1.pdd, "ADSPComm"; 57600 bit/s, 0x510ED752) [ROM]:
 *     +5A  write: bytes put in the transmit FIFO, minus one; +54 write:
 *          each byte to send, in bits 8-15 (0x510E8BE8).
 *     +56  read: next received byte in bits 8-15; +62 read: receive FIFO
 *          positions, write in bits 4-7, read in bits 0-3. The interrupt
 *          handler (0x510E8D58) reads +56 until the two match.
 *     Group 1 (+1500BA) bits 3 and 5 are the receive interrupt: the
 *     handler empties the FIFO on either and acknowledges both; the port
 *     enables them when it opens (0x510E87DC). Bit 4 is the transmit one:
 *     after writing the bytes the driver enables it and waits for it to
 *     refill the FIFO or, with nothing left, to finish the write.
 *     [HYP] It is raised when the bytes put in the FIFO have gone out.
 * The frames are PhoNet ones: media, receiver, sender, resource, length
 * (big-endian), the payload, a 0 byte if the length is odd, and two check
 * bytes, the XOR of the even- and of the odd-numbered bytes before them
 * (0x510EE3FC). The payload's last two bytes are a fragment count and a
 * sequence byte: bits 0-2 its number, bit 6 set on a message's first
 * fragment (the count byte then counts the fragments down to 1), bit 7 clear
 * when the sender wants an acknowledgement. An acknowledgement is
 * resource 0x7F with the acknowledged resource and sequence number as its
 * payload (0x510EDD1C). The server starts its frames with two 0x55 bytes;
 * frames from the DSP have none and must start with media 0x20, which the
 * receiver looks for (0x510EEE18). The server reads frames
 * of resources 0x82, 0xD0 and 0x7F there. It runs
 * the audio DSP through the UEM, register 0x10 bit 5 set and register
 * 0x0F bits 4-7 clear (0x510ED370, through adspctrl.ldd controls 4 and
 * 5), and then waits for resource 0xD0 message 4 from it, which it
 * answers with message 5 (0x510ECBB0).
 * (GPIO pin 9, which adspctrl.ldd watches, is the USB cable, not the
 * audio DSP: see the general-purpose pins.)
 * Requests to the DSP's program (resource 0x82) carry the receiving and
 * the sending object in bytes 6 and 7 of the payload, a transaction id
 * and the message id; ENOS's start-up self-test sends ST_ADSP_RUN_REQ
 * (0x2B) this way and expects ST_ADSP_RUN_RESP (0x8B) [ROM] whose
 * halfword at message offset 6 (after the transaction id, the message id
 * and two halfwords; frame bytes 14-15) is the result, 0 = passed
 * (St_product.c, 0x516A629A); the request leaves that halfword unset.
 * [HYP] The stand-in sends message 4 10 ms after the audio DSP is let
 * run, acknowledges every frame that asks for it, and answers each first
 * fragment of a resource 0x82 request with the same body, the objects
 * swapped and message id + 0x60, the offset of the answers the server
 * itself expects (0x4B -> 0xAB, 0x17 -> 0x77, 0x1C -> 0x7C). Only ids
 * below 0x60 are requests [HYP]: the phone also sends 0xE5 (to object 0,
 * after its 0x1F requests), and answering that with 0x45 made the phone
 * pass the 0x45 on to object 0x3C, whose answer it answered in turn, without
 * end, keeping the serial line and the CPU busy. Device 0x10 is a guess;
 * the server copies the devices into its answers.
 */
#define UART_TX_DATA    0x54u
#define UART_RX_DATA    0x56u
#define UART_RX_POS     0x62u
#define UART_TX_COUNT   0x5Au
#define UART_RX_EVENT   0x0020u /* group 1 */
#define UART_TX_EVENT   0x0010u
#define UART_BYTE_NS    173611u /* 10 bits at 57600 bit/s */
#define ADSP_BOOT_US    10000u
#define PN_MEDIA_ADSP   0x20u
#define PN_DEV_HOST     0x00u
#define PN_DEV_ADSP     0x10u /* [HYP] */
#define PN_RES_ACK      0x7Fu
#define PN_RES_ADSP     0xD0u
#define PN_RES_ADSP_ISI 0x82u /* requests to the audio DSP's program */
#define ADSP_READY      0x04u /* message: the audio DSP has started */
#define ST_ADSP_RUN_REQ 0x2Bu /* ENOS's start-up self-test of the audio DSP */
#define ADSP_ANSWER     0x60u /* message ids from here on are not requests */

static u16 uart_rx_take(NgAsic *a)
{
    u8 c;
    if (a->uart_rx_rp == a->uart_rx_wp) {
        return 0;
    }
    c = a->uart_rx[a->uart_rx_rp];
    a->uart_rx_rp = (u8)((a->uart_rx_rp + 1u) & 15u);
    return (u16)(c << 8);
}

static void adsp_log(const char *what, const u8 *f, u32 n)
{
    static const char d[] = "0123456789ABCDEF";
    char hex[3 * 64 + 4];
    u32 i, m = n < 64 ? n : 64;
    for (i = 0; i < m; i++) {
        hex[3 * i] = d[f[i] >> 4];
        hex[3 * i + 1] = d[f[i] & 15];
        hex[3 * i + 2] = ' ';
    }
    hex[m ? 3 * m - 1 : 0] = 0;
    ng_log(NG_LOG_DEBUG, "adsp: %s (%u bytes): %s%s", what, (unsigned)n, hex, n > m ? " ..." : "");
}

/* Queues a frame from the audio DSP: header (6 bytes) and payload. */
static void adsp_send(NgAsic *a, const u8 *f, u32 n)
{
    u8 x[2] = { 0, 0 };
    u32 i, start;
    if (a->adsp_out_pos == a->adsp_out_len) {
        a->adsp_out_pos = a->adsp_out_len = 0;
    }
    if (a->adsp_out_len + n + 3u > sizeof a->adsp_out) {
        return;
    }
    start = a->adsp_out_len;
    memcpy(a->adsp_out + start, f, n);
    a->adsp_out_len = (u16)(start + n);
    if (n & 1u) {
        a->adsp_out[a->adsp_out_len++] = 0;
    }
    for (i = start; i < a->adsp_out_len; i++) {
        x[(i - start) & 1u] ^= a->adsp_out[i];
    }
    a->adsp_out[a->adsp_out_len++] = x[0];
    a->adsp_out[a->adsp_out_len++] = x[1];
    adsp_log("to the phone", a->adsp_out + start, a->adsp_out_len - start);
    if (!a->adsp_byte_at) {
        a->adsp_byte_at = a->cpu->cycles + 1u;
    }
}

/* A frame from the phone, without the leading 0x55 bytes. */
static void adsp_frame(NgAsic *a, const u8 *f, u32 n)
{
    u32 len = (u32)((f[4] << 8) | f[5]), i;
    u8 x[2] = { 0, 0 };
    for (i = 0; i + 2 < n; i++) {
        x[i & 1u] ^= f[i];
    }
    adsp_log("from the phone", f, n);
    if (x[0] != f[n - 2] || x[1] != f[n - 1]) {
        ng_log(NG_LOG_WARN, "adsp: frame from the phone with a bad check sum, ignored");
        return;
    }
    if (f[3] == PN_RES_ACK || len < 2 || !a->adsp_on || a->adsp_real) {
        return;
    }
    if (!(f[6 + len - 1] & 0x80u)) {
        u8 ack[8];
        ack[0] = f[0];
        ack[1] = f[2];
        ack[2] = f[1];
        ack[3] = PN_RES_ACK;
        ack[4] = 0;
        ack[5] = 2;
        ack[6] = f[3];
        ack[7] = (u8)(f[6 + len - 1] & 7u);
        adsp_send(a, ack, sizeof ack);
    }
    if (f[3] == PN_RES_ADSP_ISI && len >= 6 && (f[6 + len - 1] & 0x40u) && f[6 + len - 2] == 1 &&
        f[9] < ADSP_ANSWER) {
        /* [HYP] A request: answered with the same body, its message id
         * plus 0x60 (ENOS's ST_ADSP_RUN_REQ 0x2B is answered by 0x8B,
         * and the server reads 0xAB for its 0x4B; 0x510ECE24). */
        u8 r[300];
        memcpy(r, f, 6 + len);
        r[1] = f[2];
        r[2] = f[1];
        r[6] = f[7]; /* the sender's object (task) */
        r[7] = f[6];
        r[9] = (u8)(f[9] + 0x60u);
        if (f[9] == ST_ADSP_RUN_REQ && len >= 10) {
            /* ENOS (0x516A629A) reads the result from message offset 6,
             * which its request leaves unset (0x5555). 0 = passed. */
            r[14] = 0;
            r[15] = 0;
        }
        r[6 + len - 2] = 1;
        r[6 + len - 1] = (u8)(0x40u | (a->adsp_seq++ & 7u));
        adsp_send(a, r, 6 + len);
    }
}

/* A byte the phone sends to the audio DSP. */
static void adsp_take_byte(NgAsic *a, u8 c)
{
    u32 need;
    if (a->adsp_real) {
        /* the line carries it to the real DSP, one byte time each */
        u64 t = a->cpu->cycles > a->link_free_at ? a->cpu->cycles : a->link_free_at;
        if (a->link_n < sizeof a->link_byte) {
            int i = (a->link_head + a->link_n++) & 63;
            a->link_byte[i] = c;
            a->link_at[i] = t;
        } else {
            ng_log(NG_LOG_WARN, "adsp: link to the audio DSP overflows, byte dropped");
        }
        a->link_free_at = t + (u64)a->cpu_hz / 1000000u * UART_BYTE_NS / 1000u;
    }
    if (a->adsp_sync < 2) { /* hunt for the two sync bytes */
        a->adsp_sync = c == 0x55u ? (u8)(a->adsp_sync + 1u) : 0;
        return;
    }
    if (!a->adsp_in_len && c == 0x55u) {
        return;
    }
    if (a->adsp_in_len < sizeof a->adsp_in) {
        a->adsp_in[a->adsp_in_len++] = c;
    }
    if (a->adsp_in_len < 6) {
        return;
    }
    need = (u32)((a->adsp_in[4] << 8) | a->adsp_in[5]);
    need = 6u + need + (need & 1u) + 2u;
    if (need > sizeof a->adsp_in) {
        ng_log(NG_LOG_WARN, "adsp: frame from the phone too long (%u bytes), dropped", (unsigned)need);
        a->adsp_in_len = 0;
        a->adsp_sync = 0;
        return;
    }
    if (a->adsp_in_len < need) {
        return;
    }
    adsp_frame(a, a->adsp_in, need);
    a->adsp_in_len = 0;
    a->adsp_sync = 0;
}

int ng_asic_link_take(NgAsic *a, u64 now, u8 *byte, u64 *at)
{
    if (!a->link_n || a->link_at[a->link_head] > now) {
        return 0;
    }
    *byte = a->link_byte[a->link_head];
    *at = a->link_at[a->link_head];
    a->link_head = (u8)((a->link_head + 1) & 63);
    a->link_n--;
    return 1;
}

/* Frames from the real DSP, for the log: after any 0x55 bytes, a frame
 * starts with media 0x20. */
static void adsp_watch(NgAsic *a, u8 c)
{
    u32 need;
    if (!a->adsp_dsp_in_len && c != PN_MEDIA_ADSP) {
        return;
    }
    if (a->adsp_dsp_in_len < sizeof a->adsp_dsp_in) {
        a->adsp_dsp_in[a->adsp_dsp_in_len++] = c;
    }
    if (a->adsp_dsp_in_len < 6) {
        return;
    }
    need = (u32)((a->adsp_dsp_in[4] << 8) | a->adsp_dsp_in[5]);
    need = 6u + need + (need & 1u) + 2u;
    if (a->adsp_dsp_in_len >= need || a->adsp_dsp_in_len == sizeof a->adsp_dsp_in) {
        adsp_log("from the audio DSP", a->adsp_dsp_in, a->adsp_dsp_in_len);
        a->adsp_dsp_in_len = 0;
    }
}

void ng_asic_link_put(NgAsic *a, u8 byte)
{
    if (a->adsp_out_pos == a->adsp_out_len) {
        a->adsp_out_pos = a->adsp_out_len = 0;
    }
    if (a->adsp_out_len >= sizeof a->adsp_out) {
        ng_log(NG_LOG_WARN, "adsp: bytes from the audio DSP overflow, dropped");
        return;
    }
    a->adsp_out[a->adsp_out_len++] = byte;
    adsp_watch(a, byte);
    if (!a->adsp_byte_at) {
        a->adsp_byte_at = a->cpu->cycles + 1u;
    }
}

/* The UEM register that runs the audio DSP was written. */
static void adsp_power(NgAsic *a)
{
    int run = (a->sbus_regs[UEM_REG(UEM_ADSP)] & UEM_ADSP_RUN) != 0;
    if (run && !a->adsp_on) {
        a->adsp_on = 1;
        if (!a->adsp_real) {
            a->adsp_boot_at = a->cpu->cycles + (u64)a->cpu_hz / 1000000u * ADSP_BOOT_US;
        }
    } else if (!run && a->adsp_on) {
        a->link_n = 0;
        a->adsp_dsp_in_len = 0;
        a->adsp_on = 0;
        a->adsp_boot_at = 0;
        a->adsp_byte_at = 0;
        a->adsp_out_len = a->adsp_out_pos = 0;
        ng_log(NG_LOG_INFO, "adsp: stopped");
    }
}

static void adsp_advance(NgAsic *a, u64 now)
{
    if (a->adsp_boot_at && now >= a->adsp_boot_at) {
        u8 ready[9];
        a->adsp_boot_at = 0;
        ready[0] = PN_MEDIA_ADSP;
        ready[1] = PN_DEV_HOST;
        ready[2] = PN_DEV_ADSP;
        ready[3] = PN_RES_ADSP;
        ready[4] = 0;
        ready[5] = 3;
        ready[6] = ADSP_READY;
        ready[7] = 1;                                  /* one fragment */
        ready[8] = (u8)(0x40u | (a->adsp_seq++ & 7u)); /* first fragment, acknowledgement wanted */
        ng_log(NG_LOG_INFO, "adsp: started (stand-in)");
        adsp_send(a, ready, sizeof ready);
    }
    if (a->uart_tx_done_at && now >= a->uart_tx_done_at) {
        a->uart_tx_done_at = 0;
        grp_raise(a, 1, UART_TX_EVENT);
    }
    while (a->adsp_byte_at && now >= a->adsp_byte_at) {
        u8 next = (u8)((a->uart_rx_wp + 1u) & 15u);
        if (a->adsp_out_pos == a->adsp_out_len) {
            a->adsp_byte_at = 0;
            break;
        }
        if (next == a->uart_rx_rp) { /* FIFO full: the DSP waits */
            a->adsp_byte_at = now + (u64)a->cpu_hz / 1000000u * UART_BYTE_NS / 1000u;
            break;
        }
        a->uart_rx[a->uart_rx_wp] = a->adsp_out[a->adsp_out_pos++];
        a->uart_rx_wp = next;
        grp_raise(a, 1, UART_RX_EVENT);
        a->adsp_byte_at += (u64)a->cpu_hz / 1000000u * UART_BYTE_NS / 1000u;
        if (a->adsp_out_pos == a->adsp_out_len) {
            a->adsp_byte_at = 0;
        }
    }
}

/* --- Bluetooth (LPRF) chip stand-in -------------------------------------
 *
 * The Bluetooth chip sits on serial bus device 5 (registers 0xA0-0xBF) and
 * raises interrupt group 3 bit 4. There is no chip model yet: this stand-in
 * answers just enough of the link and of HCI for the start-up self-tests,
 * so SelfTestServer's Bluetooth test no longer blocks ENOS's LCD test.
 * The chip's own firmware (NEM-4 folder) is for a real model later.
 *
 * Link, from btldd.ldd (0x503F0A50) and cbus.dll (logical registers
 * 0x25-0x2C at table 0x50383574) [ROM]:
 *     reg 0   data, 16-bit words, high byte first
 *     reg 1   length of the chip's message (read once per message)
 *     reg 6   host writes: 0 then 1 = release reset. Reads: status
 *             bit 2 write finished, bit 4 message waiting, bit 6 header
 *             in reg 8, bit 7 reset done (reason in reg 9), bit 8 event
 *     reg 8   header: bits 14-15 type, 0-13 length. Host writes
 *             0x8000|n (wants to send n), 0xC000|n (n bytes written);
 *             the chip answers type 0 (go ahead) and 0x4000|n (received)
 *     reg 9   reset reason, bit 3 = normal start
 *     reg 10  host writes 0x8000 to wake the chip
 * Exchange: reset release -> reset done; wake -> grant (type 0, length 0);
 * 0x8000|n -> header n; data words; 0xC000|n -> 0x4000|n. The chip sends a
 * message by setting status bit 4 with the length in reg 1.
 * Which read clears which status bit, and all timings, are [HYP].
 *
 * Messages both ways are [type][0x00][HCI packet], type 1 = command,
 * 4 = event (seen in the first command, 01 00 05 10 00) [ROM].
 * Nokia's test command 0xFC03 carries [0][id][...]; BTTestServer
 * (0x5036ED4A) expects a vendor event 0xFF with [0][0][id][result][...] and
 * reads the result for id 1 from byte 3 [ROM]. The stand-in reports every
 * test as passed [HYP]. */
#define LPRF_IRQ_GROUP  3
#define LPRF_IRQ_BIT    0x0010u
#define LPRF_ST_WRITTEN 0x0004u
#define LPRF_ST_MESSAGE 0x0010u
#define LPRF_ST_HEADER  0x0040u
#define LPRF_ST_RESET   0x0080u
#define LPRF_ST_EVENT   0x0100u
#define LPRF_RESET_US   2000u /* [HYP] */
#define LPRF_WAKE_US    1000u /* [HYP] */

static void lprf_raise(NgAsic *a, u16 status)
{
    a->lprf_status |= status;
    grp_raise(a, LPRF_IRQ_GROUP, LPRF_IRQ_BIT);
}

static u16 lprf_read(NgAsic *a, u32 reg)
{
    u16 v = (u16)a->sbus_regs[LPRF_BASE + reg];
    switch (reg) {
    case 0:
        v = 0;
        if (a->lprf_out_pos < a->lprf_out_len) {
            v = (u16)(a->lprf_out[a->lprf_out_pos] << 8);
        }
        a->lprf_out_pos++;
        if (a->lprf_out_pos < a->lprf_out_len) {
            v |= a->lprf_out[a->lprf_out_pos];
        }
        a->lprf_out_pos++;
        if (a->lprf_out_pos >= a->lprf_out_len) {
            a->lprf_status = (u16)(a->lprf_status & ~LPRF_ST_MESSAGE);
        }
        break;
    case 1:
        v = a->lprf_out_len;
        break;
    case 6:
        /* btldd reads the status twice for a finished write: once for
         * the event, once for the "written" bit [HYP]. */
        v = a->lprf_status;
        a->lprf_status &= (u16)((v & LPRF_ST_EVENT) ? ~LPRF_ST_EVENT : ~LPRF_ST_WRITTEN);
        break;
    case 8:
        v = a->lprf_hdr;
        a->lprf_status = (u16)(a->lprf_status & ~LPRF_ST_HEADER);
        break;
    case 9:
        v = a->lprf_reason;
        a->lprf_status = (u16)(a->lprf_status & ~LPRF_ST_RESET);
        break;
    default:
        break;
    }
    return v;
}

/* Queues a message for the host; appends while the last one is unread. */
static void lprf_send(NgAsic *a, const u8 *msg, unsigned len)
{
    if (a->lprf_out_pos < a->lprf_out_len) {
        if (a->lprf_out_len + len > sizeof a->lprf_out) {
            ng_log(NG_LOG_WARN, "lprf: message dropped, the host has not read the last one");
            return;
        }
    } else {
        a->lprf_out_len = a->lprf_out_pos = 0;
    }
    memcpy(a->lprf_out + a->lprf_out_len, msg, len);
    a->lprf_out_len = (u16)(a->lprf_out_len + len);
    lprf_raise(a, LPRF_ST_MESSAGE);
}

static void lprf_command(NgAsic *a, unsigned len)
{
    /* Return parameters of the commands BT start-up reads [HYP values]. */
    static const u8 version[] = { 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00 };
    static const u8 features[] = { 0xFF, 0xFF, 0x0F, 0x00, 0x08, 0x08, 0x00, 0x00 };
    static const u8 buffers[] = { 0x53, 0x01, 0x40, 0x08, 0x00, 0x08, 0x00 };
    static const u8 bdaddr[] = { 0x01, 0x00, 0x00, 0xE0, 0x00, 0x00 };
    const u8 *in = a->lprf_in;
    const u8 *ret = NULL;
    unsigned n = 0, op, i, ret_len = 0;
    u8 ev[64];

    if (len > a->lprf_in_len) {
        len = a->lprf_in_len;
    }
    if (len < 5 || in[0] != 0x01) {
        ng_log(NG_LOG_WARN, "lprf: unhandled message type %02X (%u bytes)", len ? in[0] : 0u, len);
        return;
    }
    op = in[2] | ((unsigned)in[3] << 8);
    ng_log(NG_LOG_DEBUG, "lprf: HCI command %04X", op);
    switch (op) {
    case 0x1001:
        ret = version;
        ret_len = sizeof version;
        break;
    case 0x1003:
        ret = features;
        ret_len = sizeof features;
        break;
    case 0x1005:
        ret = buffers;
        ret_len = sizeof buffers;
        break;
    case 0x1009:
        ret = bdaddr;
        ret_len = sizeof bdaddr;
        break;
    default:
        break;
    }
    /* Command Complete: one more command allowed, status 0. */
    ev[n++] = 0x04;
    ev[n++] = 0x00;
    ev[n++] = 0x0E;
    ev[n++] = 0;
    ev[n++] = 1;
    ev[n++] = (u8)op;
    ev[n++] = (u8)(op >> 8);
    ev[n++] = 0x00;
    if (ret) {
        memcpy(ev + n, ret, ret_len);
        n += ret_len;
    }
    ev[3] = (u8)(n - 4);
    lprf_send(a, ev, n);
    if (op == 0xFC03u && len >= 7) {
        n = 0;
        ev[n++] = 0x04;
        ev[n++] = 0x00;
        ev[n++] = 0xFF;
        ev[n++] = 0;
        ev[n++] = 0x00;
        ev[n++] = 0x00;
        ev[n++] = in[6];
        ev[n++] = 0x00; /* result: passed */
        for (i = 7; i < len && n < sizeof ev; i++) {
            ev[n++] = in[i];
        }
        ev[3] = (u8)(n - 4);
        lprf_send(a, ev, n);
    }
}

static void lprf_write(NgAsic *a, u32 reg, u16 v)
{
    switch (reg) {
    case 0:
        if (a->lprf_in_len + 2u <= sizeof a->lprf_in) {
            a->lprf_in[a->lprf_in_len++] = (u8)(v >> 8);
            a->lprf_in[a->lprf_in_len++] = (u8)v;
        }
        break;
    case 6:
        if (!(a->lprf_ctrl & 1u) && (v & 1u)) {
            a->lprf_reset_at = a->cpu->cycles + (u64)a->cpu_hz / 1000000u * LPRF_RESET_US;
        }
        a->lprf_ctrl = v;
        break;
    case 8:
        if ((v & 0xC000u) == 0x8000u) { /* the host wants to send */
            a->lprf_in_len = 0;
            a->lprf_hdr = (u16)(v & 0x3FFFu);
            lprf_raise(a, LPRF_ST_HEADER);
        } else if ((v & 0xC000u) == 0xC000u) { /* the host has sent */
            a->lprf_hdr = (u16)(0x4000u | (v & 0x3FFFu));
            lprf_raise(a, LPRF_ST_HEADER);
            lprf_command(a, v & 0x3FFFu);
            a->lprf_in_len = 0;
        }
        break;
    case 10:
        if (v & 0x8000u) {
            a->lprf_status = (u16)(a->lprf_status & ~LPRF_ST_RESET);
            a->lprf_wake_at = a->cpu->cycles + (u64)a->cpu_hz / 1000000u * LPRF_WAKE_US;
        }
        break;
    default:
        break;
    }
}

static void lprf_advance(NgAsic *a, u64 now)
{
    if (a->lprf_reset_at && now >= a->lprf_reset_at) {
        a->lprf_reset_at = 0;
        a->lprf_reason = 0x0008u;
        lprf_raise(a, LPRF_ST_RESET);
    }
    if (a->lprf_wake_at && now >= a->lprf_wake_at) {
        a->lprf_wake_at = 0;
        a->lprf_hdr = 0; /* go ahead */
        lprf_raise(a, LPRF_ST_HEADER);
    }
}

/* --- SIM interface -----------------------------------------------------
 *
 * The SIM card's UART at +150800 (16-bit registers) and the card behind it
 * (simcard.c). ENOS's SIM driver (Hw_sim_intrs.c and Sim_l2.c; code at
 * flash 0x124E00-0x125900, 0x217740-0x217C20, interrupt handler 0x235B88)
 * uses it as follows [ROM]:
 *     +00  status. The handler reads it and writes the value back, until
 *          group 0 bit 2 drops (0x235BEC), so it is write-1-to-clear and
 *          the group bit follows it. Bits: 0x23 errors, 0x04 transmit FIFO
 *          wants more (0x235E14 refills up to 16 bytes), 0x08 transmission
 *          finished (0x235D28 turns the line round to receive), 0x10 the
 *          receive count was reached (0x1250A0 reads that many bytes).
 *     +08  receive count minus one (0x217B48). The interrupt handler
 *          (0x235C20) reads that many bytes at the first event, then 16 at
 *          each further one without writing +08 again, until 31 or fewer
 *          remain; then it writes the rest minus one (0x235CC4). So [HYP]
 *          after the count is reached the receiver counts on in blocks of
 *          16 (a 16-byte FIFO's level) until +08 is written.
 *     +0C  write: next byte to send (0x217BA0); read: next byte received
 *          (0x217B90).
 *     +06  control: written 0x7C, 0xFC, 0x7E, 0x79, 0x0E; the driver then
 *          waits for bits 0x3A or 0x39 to read 0 (0x12520C, 0x235D76).
 *     +02, +0A, +0E, +10, +12, +14: written at start-up or compared; kept.
 *     The interrupt is ENOS interrupt 8: group 0 (+1500B8) bit 2.
 * The card is powered through the UEM: ENOS writes UEM register 0x28 with
 * 0x40, 0x42, 0x43 as it starts the card (at 348M cycles), so [HYP] bit 6
 * is the card's supply, bit 1 its clock and bit 0 its reset line. With all
 * three set the card answers with its ATR.
 * [HYP] status bits are raised as above: 0x04 when the last byte written
 * starts out on the line, 0x08 when it has gone out (with 0x04 again), a
 * character before the card's answer can arrive; +06 reads 0; +0E and +10 read 0
 * (the driver compares them for equality); bytes written while the card
 * is off are dropped. Timing: a 3.25 MHz card clock (26 MHz / 8, the
 * divider the driver writes to +15002C) and 372 clocks per bit, 12 bits
 * (ETUs) per character with the guard time [SPEC: ISO/IEC 7816-3 default
 * Fi/Di]. */
#define SIM            0x150800u
#define SIM_ST_TX_MORE 0x0004u
#define SIM_ST_TX_DONE 0x0008u
#define SIM_ST_RX      0x0010u
#define SIM_GROUP      0
#define SIM_GROUP_BIT  0x0004u
#define SIM_CLK_HZ     3250000u
#define SIM_CHAR_CLKS  (12u * 372u)
#define SIM_RX_BLOCK   16
#define UEM_SIM_CTRL   0x28u
#define UEM_SIM_CMD    0xC0u /* [HYP] bits 7-6 pick what the rest means */
#define UEM_SIM_PINS   0x40u /* [HYP] the card pins: */
#define UEM_SIM_ON     0x43u /* [HYP] clock (bit 1), reset released (bit 0) */

static u64 sim_char_cycles(const NgAsic *a)
{
    return (u64)a->cpu_hz * SIM_CHAR_CLKS / SIM_CLK_HZ;
}

static void sim_irq(NgAsic *a)
{
    if (a->sim_status) {
        grp_raise(a, SIM_GROUP, SIM_GROUP_BIT);
    } else {
        a->grp_pend[SIM_GROUP] = (u16)(a->grp_pend[SIM_GROUP] & ~SIM_GROUP_BIT);
        grp_update(a, SIM_GROUP);
    }
}

static void sim_schedule(NgAsic *a, u64 from)
{
    if (!a->sim_next_at && (a->sim_tx_n || a->sim_out_pos < a->sim_out_n)) {
        a->sim_next_at = from + sim_char_cycles(a);
    }
}

static void sim_rx_check(NgAsic *a)
{
    if (a->sim_rx_want && a->sim_rx_got >= a->sim_rx_want) {
        a->sim_rx_got -= a->sim_rx_want;
        a->sim_rx_want = SIM_RX_BLOCK;
        a->sim_status |= SIM_ST_RX;
        sim_irq(a);
    }
}

static void sim_uem(NgAsic *a, u32 v)
{
    int on;
    if ((v & UEM_SIM_CMD) != UEM_SIM_PINS) {
        return;
    }
    on = (v & UEM_SIM_ON) == UEM_SIM_ON;
    if (on == a->sim_on) {
        return;
    }
    a->sim_on = on;
    a->sim_tx_n = a->sim_rx_n = a->sim_rx_pos = a->sim_rx_got = 0;
    a->sim_out_n = a->sim_out_pos = 0;
    a->sim_next_at = 0;
    if (!on) {
        return;
    }
    a->sim_out_n = ng_simcard_reset(&a->sim, a->sim_out);
    ng_log(NG_LOG_DEBUG, "sim: card powered, sends its ATR");
    sim_schedule(a, a->cpu->cycles);
}

static void sim_advance(NgAsic *a, u64 now)
{
    while (a->sim_next_at && now >= a->sim_next_at) {
        u64 at = a->sim_next_at;
        a->sim_next_at = 0;
        if (a->sim_tx_n) { /* a byte to the card */
            u8 b = a->sim_tx[0];
            int n;
            memmove(a->sim_tx, a->sim_tx + 1, (size_t)--a->sim_tx_n);
            if (a->sim_out_pos == a->sim_out_n) {
                a->sim_out_n = a->sim_out_pos = 0;
            }
            n = ng_simcard_byte(&a->sim, b, a->sim_out + a->sim_out_n);
            a->sim_out_n += n;
            if (a->sim_tx_n == 1) {
                /* The last byte written starts out on the line: the FIFO
                   wants more, with a character's time to refill it. */
                a->sim_status |= SIM_ST_TX_MORE;
                sim_irq(a);
            } else if (!a->sim_tx_n) {
                /* The last character, guard time included, has gone out:
                   the transmission is finished, a character before the
                   card's answer can arrive. Reporting it later lets the
                   answer's first byte reach a receive count of 1 (a
                   one-byte UPDATE BINARY) before the driver has turned the
                   line round, and the driver falls out of step with the
                   card. */
                a->sim_status |= SIM_ST_TX_MORE | SIM_ST_TX_DONE;
                sim_irq(a);
            }
        } else if (a->sim_out_pos < a->sim_out_n) { /* a byte from the card */
            if (a->sim_rx_pos + a->sim_rx_n < (int)sizeof a->sim_rx) {
                a->sim_rx[a->sim_rx_pos + a->sim_rx_n++] = a->sim_out[a->sim_out_pos];
            }
            a->sim_rx_got++;
            a->sim_out_pos++;
            sim_rx_check(a);
        }
        sim_schedule(a, at);
    }
}

static int sim_read(NgAsic *a, u32 r, u32 *v)
{
    switch (r) {
    case 0x00:
        *v = a->sim_status;
        return 1;
    case 0x06:
    case 0x0E:
    case 0x10:
        *v = 0;
        return 1;
    case 0x0C:
        if (a->sim_rx_n) {
            *v = a->sim_rx[a->sim_rx_pos++];
            if (!--a->sim_rx_n) {
                a->sim_rx_pos = 0;
            }
        } else {
            *v = 0;
        }
        return 1;
    default:
        if (r < 2u * NG_SIM_REGS) {
            *v = a->sim_reg[r >> 1];
            return 1;
        }
        return 0;
    }
}

static int sim_write(NgAsic *a, u32 r, u16 v)
{
    if (r >= 2u * NG_SIM_REGS) {
        return 0;
    }
    a->sim_reg[r >> 1] = v;
    switch (r) {
    case 0x00:
        a->sim_status = (u16)(a->sim_status & ~v);
        sim_irq(a);
        break;
    case 0x08:
        a->sim_rx_want = v + 1;
        a->sim_rx_got = a->sim_rx_n; /* unread bytes count towards it */
        sim_rx_check(a);
        break;
    case 0x0C:
        if (!a->sim_on || a->sim_tx_n >= (int)sizeof a->sim_tx) {
            break;
        }
        a->sim_tx[a->sim_tx_n++] = (u8)v;
        sim_schedule(a, a->cpu->cycles);
        break;
    default:
        break;
    }
    return 1;
}

/* --- timers ----------------------------------------------------------- */

/* Timer rates. [ROM] The timer-0 interrupt handler (ekern 0x503225B0)
 * acknowledges the timer and increments the kernel tick count; the kernel
 * converts ticks to 15625 us (0x50323CC4). Timer 0 runs in mode 2 with reload
 * 406250 [DEV]. Five in-run phase intervals, timed against timer 5 at its
 * nominal 32768 Hz rate, support a 26 MHz timer-0 input within 689 cycles
 * (less than one timer-5 tick), giving a 64 Hz period at nominal rates.
 * [ROM] Timer-event code configures selector 0x20 in mode 1 and scales
 * milliseconds by 26000 (ekern 0x50322A64-0x50322B74). A pending 5-second
 * RTimer request left the live timer-1 mode at 0 in five snapshots [DEV], so
 * [HYP] its mode-1 input is 26 MHz; the activation path and rate are unverified.
 * Timer 5's rate is consistent with nominal 32768 Hz [DEV]; [HYP] other
 * mode-1 timers use the same rate. */
#define TIMER_MS_HZ SYSCLK_HZ

static u32 timer_hz(const NgAsic *a, const NgTimer *t)
{
    if (t->mode == 1) {
        return t == &a->timer[1] ? TIMER_MS_HZ : TIMER_SLOW_HZ;
    }
    if (t->mode == 2) {
        return TIMER_FAST_HZ;
    }
    return 0;
}

void ng_asic_advance(NgAsic *a, u64 now)
{
    u64 d = now > a->now ? now - a->now : 0;
    int n;
    a->now = now;
    dsp_advance(a, now);
    adsp_advance(a, now);
    lprf_advance(a, now);
    sim_advance(a, now);
    if (ng_mmc_next_event(&a->mmc) <= now) {
        ng_mmc_advance(&a->mmc, now);
        mmc_lines(a);
    }
    for (n = 0; n < NG_DMA_CHANNELS; n++) {
        if (a->dma_done_at[n] && now >= a->dma_done_at[n]) {
            dma_finish(a, n);
        }
    }
    if (!d) {
        return;
    }
    {
        u64 ticks;
        a->frame_frac += d * TIMER_SLOW_HZ;
        ticks = a->frame_frac / a->cpu_hz;
        a->frame_frac %= a->cpu_hz;
        a->clock32k += ticks;
        while (ticks) {
            if (ticks <= a->frame_count) {
                a->frame_count -= (u16)ticks;
                break;
            }
            ticks -= (u64)a->frame_count + 1;
            a->frame_count = a->frame_reload;
            a->frames++;
            grp_raise(a, 2, (u16)(FRAME_TICK_BIT | (a->frames == a->frame_cmp ? FRAME_CMP_BIT : 0u)));
        }
    }
    for (n = 0; n < NG_TIMERS; n++) {
        NgTimer *t = &a->timer[n];
        u32 hz = timer_hz(a, t);
        u64 ticks;
        if (!hz || (!t->counter && t->mode == 2)) {
            continue;
        }
        t->frac += d * hz;
        ticks = t->frac / a->cpu_hz;
        t->frac %= a->cpu_hz;
        if (t->mode == 1) {
            u32 old = t->counter;
            t->counter -= (u32)ticks;
            if ((s32)old >= 0 && ticks > (u64)old) {
                ng_asic_set_source(a, n, 1);
            }
            continue;
        }
        while (ticks && t->counter) {
            if (ticks < t->counter) {
                t->counter -= (u32)ticks;
                break;
            }
            ticks -= t->counter;
            t->counter = t->reload;
            ng_asic_set_source(a, n, 1);
        }
    }
}

u64 ng_asic_next_event(const NgAsic *a)
{
    u64 best = ~(u64)0;
    int n;
    for (n = 0; n < NG_TIMERS; n++) {
        const NgTimer *t = &a->timer[n];
        u64 need, at;
        if (t->mode == 1 && (s32)t->counter >= 0) {
            need = ((u64)t->counter + 1u) * a->cpu_hz;
            need = need > t->frac ? need - t->frac : 0;
            at = a->now + (need + timer_hz(a, t) - 1) / timer_hz(a, t);
            if (at < best) {
                best = at;
            }
            continue;
        }
        if (t->mode != 2 || !t->counter) {
            continue;
        }
        need = (u64)t->counter * a->cpu_hz; /* in tick*cpu_hz units */
        need = need > t->frac ? need - t->frac : 0;
        at = a->now + (need + timer_hz(a, t) - 1) / timer_hz(a, t);
        if (at < best) {
            best = at;
        }
    }
    {
        /* The frame counter's next count (the tick, group 2 bit 7) or,
         * with the tick disabled, its reaching the compare value. */
        u16 left = (a->grp_en[2] & FRAME_TICK_BIT) ? 1u : (u16)(a->frame_cmp - a->frames);
        u64 ticks, need, at;
        ticks = (u64)a->frame_count + 1u + (u64)(u16)(left - 1u) * ((u64)a->frame_reload + 1u);
        need = ticks * a->cpu_hz;
        need = need > a->frame_frac ? need - a->frame_frac : 0;
        at = a->now + (need + TIMER_SLOW_HZ - 1) / TIMER_SLOW_HZ;
        if (at < best) {
            best = at;
        }
    }
    if (a->dsp_hello_at && (a->grp_en[2] & MDI_D2M_BIT) && a->dsp_hello_at < best) {
        best = a->dsp_hello_at > a->now ? a->dsp_hello_at : a->now;
    }
    if (a->grp_en[2] & MDI_D2M_BIT) {
        u64 at = ng_cell_next(&a->cell);
        if (at < best) {
            best = at > a->now ? at : a->now;
        }
    }
    if (a->adsp_boot_at && a->adsp_boot_at < best) {
        best = a->adsp_boot_at;
    }
    if (a->lprf_reset_at && a->lprf_reset_at < best) {
        best = a->lprf_reset_at;
    }
    if (a->lprf_wake_at && a->lprf_wake_at < best) {
        best = a->lprf_wake_at;
    }
    if (a->adsp_byte_at && a->adsp_byte_at < best) {
        best = a->adsp_byte_at;
    }
    if (a->uart_tx_done_at && a->uart_tx_done_at < best) {
        best = a->uart_tx_done_at;
    }
    if (a->sim_next_at && a->sim_next_at < best) {
        best = a->sim_next_at;
    }
    if (ng_mmc_next_event(&a->mmc) < best) {
        best = ng_mmc_next_event(&a->mmc);
    }
    for (n = 0; n < NG_DMA_CHANNELS; n++) {
        if (a->dma_done_at[n] && a->dma_done_at[n] < best) {
            best = a->dma_done_at[n];
        }
    }
    return best;
}

/* --- general-purpose pins ---------------------------------------------
 *
 * [ROM] adspctrl.ldd starts the TI audio DSP (TMS320DA250) with a
 * handshake on two pins (0x510E9A14): it waits for pin 0 to read low,
 * sets pin 1, waits for pin 0 to read high, clears pin 1 and waits for
 * pin 0 to read low again; if pin 0 does not follow in time it gives up
 * with -33 (time-out). [HYP] Pin 0 is the audio DSP's acknowledge line
 * and follows the request on pin 1 whenever pin 1 is driven. The audio
 * DSP itself is not emulated; this only lets its driver start.
 */
#define GPIO_ADSP_ACK 0x00000001u
#define GPIO_ADSP_REQ 0x00000002u

static u32 gpio_levels(const NgAsic *a)
{
    u32 in = a->gpio_in | KP_PIN_COL; /* pulled up, see the keypad */
    if (!(a->gpio_input & GPIO_ADSP_REQ) && (a->gpio_out & GPIO_ADSP_REQ)) {
        in |= GPIO_ADSP_ACK;
    }
    if (kp_lines_low(a) & KP_G19) {
        in &= ~KP_PIN_COL;
    }
    return (a->gpio_out & ~a->gpio_input) | (in & a->gpio_input);
}

/* --- display panel ---------------------------------------------------- */

/* [ROM] lcd.ldd sends the panel a command with +00 = 0x0920xxxx and the
 * command byte in +08, its parameters with +00 = 0x0924nnnn (nnnn = bytes
 * minus one), and a picture with +00 = 0x8924nnnn followed by the pixels,
 * which DMA channel 1 moves from SDRAM to +08 as 32-bit words. The
 * command set looks like Epson's (0x15 column and 0x75 page address,
 * 0x5C write memory, 0x94 sleep out, 0xAF display on). The first picture
 * is 0xD680 bytes = 176 x 208 pixels of 12 bits, sent as 0x4780 words of
 * two 16-bit pixels. [EXT] (MiSTer core) the low 12 bits of each half are
 * one 4:4:4 pixel, low half first.
 * The column and page commands take one 4-byte parameter word, a 0 word
 * after it. Whole-screen pictures send columns 0x0B100002 and pages
 * 0x0D000000; updates of single rows send pages 0x00100000 or 0x06E0006D
 * with 88 words, of 20 rows 0x0D0000BC with 1760 words [ROM: runs]. [HYP]
 * So bits 20-31 are the end and bits 0-11 the start: pages from start up
 * to end - 1, columns from start to end with the panel's column 2 the
 * screen's first. Write memory starts at the window's top left and fills
 * it row by row. */
#define LCD_CASET   0x15u
#define NG_LCD_COLS 176u
#define LCD_PASET   0x75u
#define LCD_COL0    2u

static void lcd_window(NgAsic *a, u32 v)
{
    u32 lo = v & 0xFFFu, hi = v >> 20, rows = a->lcd_pixels / NG_LCD_COLS;
    if (a->lcd_cmd == LCD_CASET) {
        lo = lo >= LCD_COL0 ? lo - LCD_COL0 : 0;
        hi = hi >= LCD_COL0 ? hi - LCD_COL0 : 0;
        a->lcd_x0 = (u16)(lo < NG_LCD_COLS ? lo : NG_LCD_COLS - 1);
        a->lcd_x1 = (u16)(hi < NG_LCD_COLS ? hi : NG_LCD_COLS - 1);
    } else {
        hi = hi ? hi - 1 : 0;
        a->lcd_y0 = (u16)(lo < rows ? lo : rows - 1);
        a->lcd_y1 = (u16)(hi < rows ? hi : rows - 1);
    }
}

static void lcd_data(NgAsic *a, u32 v)
{
    a->lcd_data = v;
    a->lcd_words++;
    if (a->lcd_cfg & LCD_CFG_PIXELS) {
        int i;
        for (i = 0; i < 2 && a->lcd_fb && a->lcd_pixels; i++) {
            u32 at = (u32)a->lcd_y * NG_LCD_COLS + a->lcd_x;
            if (at < a->lcd_pixels) {
                a->lcd_fb[at] = (u16)((v >> (16 * i)) & 0x0FFFu);
            }
            if (a->lcd_x < a->lcd_x1) {
                a->lcd_x++;
            } else {
                a->lcd_x = a->lcd_x0;
                a->lcd_y = (u16)(a->lcd_y < a->lcd_y1 ? a->lcd_y + 1 : a->lcd_y0);
            }
        }
        return;
    }
    if (LCD_CFG_MODE(a->lcd_cfg) == LCD_MODE_CMD) {
        a->lcd_cmd = (u8)v;
        a->lcd_param = 0;
        if (a->lcd_cmd == LCD_RAMWR) {
            a->lcd_x = a->lcd_x0;
            a->lcd_y = a->lcd_y0;
        }
        return;
    }
    if ((a->lcd_cmd == LCD_CASET || a->lcd_cmd == LCD_PASET) && a->lcd_param++ == 0) {
        lcd_window(a, v);
    }
}

/* --- DMA controller ---------------------------------------------------- */

/* [ROM] Seven channels (ekern refuses a channel above 6, 0x50324BD4) of
 * 16 words at 0x120300 + 0x40 * n; the kernel's accessors (0x50324B8C-
 * 0x50324CF8) reach +04 to +2C. For the LCD picture lcd.ldd programs
 * channel 1 as: +04 = 1, +08 = 0, +18 = 4, +1C = 0x20, +20 = 0x10121208
 * (the LCD data port), +24 = 0, +28 = 0x20, +14 = 0x0A000020 (SDRAM),
 * +10 = 0, +2C = 0x477F, then +08 = 2. 0x120060 holds 4 bits per channel,
 * cleared through +68 and set through +64 (0x50324D04).
 * [EXT] (MiSTer core) +08 = 2 starts, 0 stops; +14 source, +20
 * destination, +2C count: 32-bit words minus one towards the LCD port,
 * but bytes minus one for the card port (0x10120624; epbus.dll reads a
 * block with +14 = the port, +18 = 0, +24 = 4, +2C = 511). Addresses
 * 0x10xxxxxx are the peripherals at 0x0Cxxxxxx.
 * [HYP] +18 / +24 are the source / destination step in bytes; when the
 * transfer ends +08 reads 0 and the channel's interrupt (bank 0 source
 * 6 + n, the kernel's DMA0-DMA6) is raised. */
static u32 dma_addr(u32 x)
{
    return (x >> 28) == 1u ? x - 0x04000000u : x;
}

/* [HYP] How often a channel waiting for the card checks again, cycles. */

/* Whether DMA address x is the card's data port. */
static int dma_card_port(u32 x)
{
    return dma_addr(x) == NG_PERIPH_PA + MMC + 0x24u;
}

/* The 32-bit words channel ch moves. */
static u32 dma_words(const NgAsic *a, int ch)
{
    const u32 *r = a->dma_reg[ch];
    if (dma_card_port(r[5]) || dma_card_port(r[8])) {
        return (r[11] + 1u + 3u) / 4u; /* bytes minus one */
    }
    return r[11] + 1u;
}

static void dma_finish(NgAsic *a, int ch)
{
    u32 *r = a->dma_reg[ch];
    u32 src = r[5], dst = r[8], n = dma_words(a, ch), i;
    int cyc = 0;
    if ((dma_card_port(src) && !ng_mmc_data_ready(&a->mmc, NG_MMC_READ)) ||
        (dma_card_port(dst) && !ng_mmc_data_ready(&a->mmc, NG_MMC_WRITE))) {
        /* [HYP] The card paces the channel: nothing moves until it has
           data for the port, or takes data, after its command. The
           channel waits for that without a deadline (dma_card_wake): the
           driver may leave one armed with no command to follow, as the
           phone does after reading the FAT, which must cost nothing. */
        a->dma_card_wait[ch] = 1;
        a->dma_done_at[ch] = 0;
        return;
    }
    a->dma_done_at[ch] = 0;
    for (i = 0; i < n; i++) {
        u32 w = ng_bus_read(a->bus, dma_addr(src), 4, &cyc);
        ng_bus_write(a->bus, dma_addr(dst), w, 4, &cyc);
        src += r[6];
        dst += r[9];
    }
    r[2] = 0;
    ng_asic_set_source(a, DMA_SRC0 + ch, 1);
}

/* Restarts the channels waiting for the card once it has data for the
 * port or takes data. */
static void dma_card_wake(NgAsic *a)
{
    int ch;
    for (ch = 0; ch < NG_DMA_CHANNELS; ch++) {
        const u32 *r = a->dma_reg[ch];
        if (a->dma_card_wait[ch] &&
            ((dma_card_port(r[5]) && ng_mmc_data_ready(&a->mmc, NG_MMC_READ)) ||
             (dma_card_port(r[8]) && ng_mmc_data_ready(&a->mmc, NG_MMC_WRITE)))) {
            u64 t = a->now > a->cpu->cycles ? a->now : a->cpu->cycles;
            a->dma_card_wait[ch] = 0;
            a->dma_done_at[ch] = t + 1u;
        }
    }
}

static void dma_write(NgAsic *a, u32 off, u32 v)
{
    int ch = (int)(off / DMA_STEP), reg = (int)((off % DMA_STEP) >> 2);
    a->dma_reg[ch][reg] = v;
    if (reg != 2) {
        return;
    }
    a->dma_card_wait[ch] = 0;
    if (v == 2u) {
        u64 words = dma_words(a, ch);
        a->dma_done_at[ch] = a->cpu->cycles + 1u + words * DMA_WORD_NS * a->cpu_hz / 1000000000u;
    } else if (v == 0u) {
        a->dma_done_at[ch] = 0;
    }
}

/* --- memory controller ------------------------------------------------ */

/* [ROM] Besides the chip-select setup at 0x00-0x1C the kernel uses three
 * more words: it reads 0x40 (0x50324E1C; ekern export 0x50321CE8 keeps
 * bits 1 and 7-9 of it, a reset-cause style value EStart asks for), reads
 * 0x44 and clears it with 0 (0x50324E24/0x50324E2C), and writes four
 * 6-bit fields minus one to 0x50 (0x50324E38). [HYP] All read 0 after
 * reset: no reset cause flagged, as after a plain power-on. */
static int memctl_known(u32 off)
{
    return off == 0x00 || off == 0x04 || off == 0x08 || (off >= 0x10 && off <= 0x1C) ||
           off == 0x40 || off == 0x44 || off == 0x50;
}

static u32 memctl_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    if (size != 4 || (off & 3) || !memctl_known(off)) {
        ng_bus_unhandled(a->bus, "memctl", NG_MEMCTL_PA + off, 0, size, 0);
        return 0;
    }
    return a->memctl[off >> 2];
}

static void memctl_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    if (size != 4 || (off & 3) || !memctl_known(off)) {
        ng_bus_unhandled(a->bus, "memctl", NG_MEMCTL_PA + off, 1, size, v);
        return;
    }
    /* Wait states will be derived from these once their fields are known. */
    a->memctl[off >> 2] = v;
}

/* --- peripheral window ------------------------------------------------ */

/* The register part of the window starts after the on-chip RAM; offsets
 * below are from the start of the whole window. */
static u32 periph_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int i;
    off += NG_REGS_PA - NG_PERIPH_PA;
    if (size == 2 && off >= SIM && off < SIM + 2u * NG_SIM_REGS) {
        u32 sv;
        if (sim_read(a, off - SIM, &sv)) {
            return sv;
        }
    }
    if (size == 4 && !(off & 3)) {
        if (off == 0x120014 || off == 0x120018) {
            return a->clock[(off - 0x120014) >> 2];
        }
        if (off == 0x120004) {
            return a->clk_ctrl;
        }
        /* [ROM] The kernel writes 2 at start-up (flash 0x3227A0) and its FIQ
         * dispatcher (0x32299C) reads it first: bits 0-2 set mean an event
         * of this block, written back to clear it, bit 1 counted as a tick.
         * [HYP] Write-1-to-clear status with nothing modelled behind it:
         * reads 0. */
        if (off == 0x120050) {
            return 0;
        }
        if (off == 0x120008) {
            return a->clk_08;
        }
        if (off == 0x120020) {
            return a->clk_ack;
        }
        if (off == 0x120034) {
            return a->clk_34;
        }
        if (off == 0x120038) {
            return a->clk_38;
        }
        if (off == GPIO + 0x04) {
            return gpio_levels(a);
        }
        if (off == GPIO + 0x14) {
            return a->gpio_input;
        }
        if (off == GPIO + 0x18) {
            return a->gpio_cfg;
        }
        if (off >= MMC && off < MMC + 4u * NG_MMC_REGS) {
            u32 v = ng_mmc_read(&a->mmc, off - MMC);
            mmc_lines(a);
            return v;
        }
        if (off == DMA_CFG) {
            return a->dma_cfg;
        }
        if (off >= DMA_BASE && off < DMA_BASE + NG_DMA_CHANNELS * DMA_STEP) {
            return a->dma_reg[(off - DMA_BASE) / DMA_STEP][((off - DMA_BASE) % DMA_STEP) >> 2];
        }
        if (off == LCD_IF) {
            return a->lcd_cfg;
        }
        if (off == LCD_IF + 4) {
            return (a->lcd_ctrl & ~LCD_IDLE) | LCD_IDLE;
        }
        /* [ROM] lcd.ldd reads the panel back after a command written with
         * cfg 0x0784xxxx or 0x0780xxxx: its stored setting (command 0x66,
         * 0x50400978, values above 127 mean "none, use 72") and a status byte
         * (0x504006CC). [HYP] No panel model yet: the bus reads 0xFF, which
         * gives the driver's own defaults. */
        if (off == LCD_IF + 8) {
            return 0xFFu;
        }
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x04) {
            return a->irq_enable[(off - INTC_IRQ) / INTC_STEP];
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x04) {
            return a->fiq_enable[(off - INTC_FIQ) / INTC_STEP];
        }
        /* +08/+0C (enable / disable sources): ENOS sets one bit with a
         * read-modify-write of either (flash 0x27FABC, 0x27FAE4), which
         * only works if they read as 0 [ROM]; read as 0 [HYP]. */
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP &&
            ((off & 0x3F) == 0x08 || (off & 0x3F) == 0x0C)) {
            return 0;
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP &&
            ((off & 0x3F) == 0x08 || (off & 0x3F) == 0x0C)) {
            return 0;
        }
        /* +10: pending status of the bank (asserted and enabled), read
         * without acknowledging. The kernel's flash driver polls it across
         * the three banks to see whether any interrupt is waiting. [ROM] */
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x10) {
            int b = (int)((off - INTC_IRQ) / INTC_STEP);
            ng_bus_no_effect(a->bus);
            return (a->source[b] | a->level[b]) & a->irq_enable[b];
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x10) {
            int b = (int)((off - INTC_FIQ) / INTC_STEP);
            ng_bus_no_effect(a->bus);
            return (a->source[b] | a->level[b]) & a->fiq_enable[b];
        }
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x14) {
            int b = (int)((off - INTC_IRQ) / INTC_STEP);
            return intc_take(a, b, a->irq_enable[b]);
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x14) {
            int b = (int)((off - INTC_FIQ) / INTC_STEP);
            return intc_take(a, b, a->fiq_enable[b]);
        }
        if (off >= TIMER_BASE && off < TIMER_BASE + NG_TIMERS * TIMER_STEP) {
            NgTimer *t = &a->timer[(off - TIMER_BASE) / TIMER_STEP];
            u32 r = (off - TIMER_BASE) % TIMER_STEP;
            ng_asic_advance(a, a->cpu->cycles);
            if (r == 0x04) {
                return t->mode;
            }
            if (r == 0x08) {
                return t->served;
            }
            if (r == 0x0C) {
                return t->prescaler;
            }
            if (r == 0x10) {
                return t->counter;
            }
            if (r == 0x18) {
                return t->reload;
            }
        }
    }
    if (size == 2 && off == 0x150004) {
        return a->reg_150004;
    }
    if ((size == 2 || size == 4) && (i = dpll_index(off)) >= 0) {
        return a->dpll[i];
    }
    if (size == 2 && off == CHIP_REV) {
        return CHIP_REV_VALUE;
    }
    if (size == 2 && off == CLKMODE) {
        return a->clkmode;
    }
    if (size == 2 && (off == SETCLR || off == SETCLR + 2)) {
        return a->setclr;
    }
    if (size == 2 && (off == SETCLR2 || off == SETCLR2 + 2)) {
        return a->setclr2;
    }
    if (size == 2 && off >= FBUS && off < FBUS + 2u * NG_FBUS_REGS) {
        if (off == FBUS + 4) {
            return FBUS_STATUS_IDLE;
        }
        if (off == FBUS + FBUS_EVENTS) {
            return (u16)(a->fbus[FBUS_EVENTS >> 1] | FBUS_TX_DONE);
        }
        if (off == FBUS + UART_RX_POS) {
            return (u16)(((a->uart_rx_wp & 15u) << 4) | (a->uart_rx_rp & 15u));
        }
        if (off == FBUS + UART_RX_DATA) {
            return uart_rx_take(a);
        }
        return a->fbus[(off - FBUS) >> 1];
    }
    if (size == 2) {
        int g;
        for (g = 0; g < NG_IRQ_GROUPS; g++) {
            if (off == grp_pending[g]) {
                return (u16)(a->grp_pend[g] | grp_soft[g]);
            }
            if (off == grp_disable[g] || off == grp_enable[g]) {
                return a->grp_en[g];
            }
        }
    }
    if (size == 2 && off == GENIO + 0x00) {
        return a->genio_ctl;
    }
    if (size == 2 && (off == GENIO + 0x20 || off == GENIO + 0x22 || off == GENIO + 0x38)) {
        return a->mbus[off == GENIO + 0x20 ? 0 : off == GENIO + 0x22 ? 1
                                                                     : 2];
    }
    if (size == 2 && off == GENIO + 0x1C) {
        return a->genio_drive;
    }
    if (size == 2 && off == GENIO + 0x1E) {
        u16 sense = (a->genio_drive & 0x200u) ? (u16)((a->genio_line >> 1) & 0x40u) : 0x40u;
        return (u16)((a->genio_line & ~0x40u) | sense);
    }
    if (size == 2 && off >= GENIO + 0x02 && off <= GENIO + 0x14) {
        switch (off - GENIO) {
        case 0x02:
            return a->genio_latch[0];
        case 0x06:
            return a->genio_latch[1];
        case 0x04:
            return (u16)~a->genio_latch[0];
        case 0x08:
            return (u16)~a->genio_latch[1];
        case 0x0A:
            return genio_input(a, 0);
        case 0x0C:
            return genio_input(a, 1);
        case 0x0E:
            return a->genio_dir[0];
        case 0x10:
            return a->genio_dir[1];
        case 0x12:
            return a->genio_cfg[0];
        case 0x14:
            return a->genio_cfg[1];
        default:
            break;
        }
    }
    if (size == 2 && off >= FRAME && off <= FRAME + 6) {
        ng_asic_advance(a, a->cpu->cycles);
        if (off == FRAME) {
            return a->frame_count;
        }
        if (off == FRAME + 2) {
            return a->frame_reload;
        }
        if (off == FRAME + 4) {
            return a->frames;
        }
        if (off == FRAME + 6) {
            return a->frame_cmp;
        }
    }
    if (size == 2 && off == SBUS + 0x00) {
        return a->sbus_len;
    }
    if (size == 2 && off == SBUS + 0x02) {
        return a->sbus_cmd;
    }
    if (size == 2 && off == SBUS + 0x04) {
        return a->sbus_data_hi;
    }
    if (size == 2 && off == SBUS + 0x06) {
        return a->sbus_data;
    }
    if (size == 2 && kp_reg(off)) {
        return kp_read(a, off);
    }
    if (!(off & (u32)(size - 1)) && (i = plain_find(off, size)) >= 0) {
        return a->plain[i];
    }
    ng_bus_unhandled(a->bus, "asic", NG_PERIPH_PA + off, 0, size, 0);
    return 0;
}

/* --- on-chip RAM and ROM (see asic.h) -------------------------------- */

static int sram_offset(u32 off)
{
    return (off & 0x4000u) ? (int)(off & (NG_SRAM_SIZE - 1)) : -1;
}

static u32 onchip_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int o = sram_offset(off), i;
    u32 v = 0;
    if (o < 0) {
        ng_bus_unhandled(a->bus, "on-chip ROM (contents unknown)", NG_ISRAM_PA + off, 0, size, 0);
        return 0xFFFFFFFFu;
    }
    for (i = size - 1; i >= 0; i--) {
        v = (v << 8) | a->sram[(o + i) & (NG_SRAM_SIZE - 1)];
    }
    return v;
}

static void onchip_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int o = sram_offset(off), i;
    if (o < 0) {
        ng_bus_unhandled(a->bus, "on-chip ROM (contents unknown)", NG_ISRAM_PA + off, 1, size, v);
        return;
    }
    for (i = 0; i < size; i++) {
        a->sram[(o + i) & (NG_SRAM_SIZE - 1)] = (u8)(v >> (8 * i));
    }
}

/* --- on-chip ROM routines (high-level emulation) -------------------- */

/* The UPP has a 16 KB mask ROM at PA 0x0C000000 that the kernel calls into
 * at virtual 0x58000CF4-0x58000F38 (a table of 2-byte-spaced Thumb entry
 * vectors at flash 0x2CD980, indexed by the chip variant byte). Its data
 * port returns all ones to the CPU, to JTAG and to a service flasher
 * (every path reads through the ARM core), so the contents cannot be read
 * off the chip short of decapping the die. See docs/HARDWARE.md.
 *
 * Instead the emulator emulates each routine's effect and returns to the
 * caller. The routines are thin leaf helpers; the kernel's own checks tell
 * us when an emulation is right (if it is wrong the boot stalls or faults).
 *
 * +CF4: the first routine the boot hits. The kernel copies a 0x28-byte
 * record from flash into a buffer, calls this with (buffer, count, ...),
 * takes the low byte of the result as a validity flag, then runs its own
 * additive checksum (0x514BF7F8) over the record's first 0x26 bytes and
 * compares it with the 16-bit value stored at offset 0x26. The record in
 * the emulator is the genuine firmware record, so returning 1 (valid) lets
 * the kernel accept it. [HYP] */
static int rom_hle(ArmCpu *c, void *ctx, u32 off)
{
    NgAsic *a = (NgAsic *)ctx;
    u32 lr = c->r[14];
    int seen = off < 0x1000u && (a->rom_seen[off >> 5] >> ((off >> 2) & 7) & 1);
    if (off < 0x1000u) {
        a->rom_seen[off >> 5] |= (u8)(1u << ((off >> 2) & 7));
    }
    switch (off) {
    case 0xCF4u:
        c->r[0] = 1u; /* record is valid */
        break;
    default:
        ng_log(seen ? NG_LOG_DEBUG : NG_LOG_INFO,
               "on-chip ROM: entry +%03X called (lr %08X) - returning 1 [HYP]",
               off, lr);
        c->r[0] = 1u;
        break;
    }
    /* Return as a Thumb "bx lr": the vectors are all Thumb (lr bit 0 set). */
    c->next_pc = lr & ~1u;
    if (lr & 1u) {
        arm_set_cpsr(c, c->cpsr | PSR_T);
    } else {
        arm_set_cpsr(c, c->cpsr & ~PSR_T);
    }
    c->branched = 1;
    c->insn_cycles = 1;
    return 1;
}

/* --- kernel debug-text port ----------------------------------------- */

/* PA 0x0DE00000, kernel virtual 0x59000000 [ROM]: when bit 30 of the
 * kernel's trace mask is set (the V4.03 ROM header at 0xD8 holds
 * C020A003, so it is), the kernel's debug print (0x50324438) writes each
 * message here as bytes: C0, the text, E0, moving through 0x59000000-
 * 0x591CFFFF and starting again at the beginning. It is set up by
 * 0x5032430C (0x0C15053C/3A, 0x0C14D000-10), which looks like a chip
 * select for an external debug device [HYP]. What a retail phone has
 * there is unknown: the emulator accepts the writes, reads 0 [CAL], and
 * shows each message in its log. */
/* --- trace port ----------------------------------------------------- */

/* PA 0x0D000000-0x0DFFFFFF, kernel virtual 0x58200000 [ROM]: one 64 KB
 * window per channel, the kernel forming the address as 0x58200000 +
 * (channel << 16) (flash 0xC0B84, 0xC0BB6). A message starts with a byte
 * C0-C3 written to the channel's base, then its data, then E0. ENOS's OS
 * core (flash 0xA6000-0xAC000, 157 literal references) writes channels 0
 * and 1; the kernel's debug text goes to the top channels at 0x0DE00000
 * (see below). The UPP has an STI (serial trace interface) abort
 * interrupt, so this is taken to be Nokia's trace output [HYP]. A retail
 * phone has no trace receiver attached: the emulator accepts the writes,
 * reads 0 [CAL] and only counts them; channels 0xE0 and up keep their
 * own handler, which shows the debug text. */
static u32 trace_read(void *ctx, u32 off, int size)
{
    (void)ctx;
    (void)off;
    (void)size;
    return 0;
}

static void trace_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    (void)off;
    (void)v;
    (void)size;
    a->trace_writes++;
}

static u32 dbgport_read(void *ctx, u32 off, int size)
{
    (void)ctx;
    (void)off;
    (void)size;
    return 0;
}

static void dbgport_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int i;
    (void)off;
    for (i = 0; i < size; i++) {
        u8 b = (u8)(v >> (8 * i));
        if (b == 0xC0) {
            a->dbg_len = 0;
            continue;
        }
        if (b == 0xE0 || b == '\n') {
            if (a->dbg_len) {
                a->dbg_line[a->dbg_len] = 0;
                ng_log(NG_LOG_INFO, "[guest] %s", a->dbg_line);
            }
            a->dbg_len = 0;
            continue;
        }
        if (b == '\r') {
            continue;
        }
        if (a->dbg_len < NG_DBGPORT_LINE - 1) {
            a->dbg_line[a->dbg_len++] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
        }
    }
}

static void periph_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int i;
    off += NG_REGS_PA - NG_PERIPH_PA;
    if (size == 2 && off >= SIM && off < SIM + 2u * NG_SIM_REGS && sim_write(a, off - SIM, (u16)v)) {
        return;
    }
    if (size == 4 && !(off & 3)) {
        if (off == 0x120014 || off == 0x120018) {
            a->clock[(off - 0x120014) >> 2] = v;
            return;
        }
        if (off == 0x120004) {
            clk_request(a, v);
            return;
        }
        if (off == 0x120050) {
            return; /* see periph_read */
        }
        if (off == 0x120008) {
            a->clk_08 = v;
            return;
        }
        if (off == 0x120034) {
            a->clk_34 = v;
            return;
        }
        if (off == 0x120038) {
            a->clk_38 = v;
            return;
        }
        if (off == GPIO + 0x0C) {
            a->gpio_out |= v;
            kp_update(a);
            return;
        }
        if (off == GPIO + 0x10) {
            a->gpio_out &= ~v;
            kp_update(a);
            return;
        }
        if (off == GPIO + 0x14) {
            a->gpio_input = v;
            kp_update(a);
            return;
        }
        if (off == GPIO + 0x18) {
            a->gpio_cfg = v;
            return;
        }
        if (off >= MMC && off < MMC + 4u * NG_MMC_REGS) {
            ng_mmc_write(&a->mmc, off - MMC, v, a->cpu->cycles);
            mmc_lines(a);
            return;
        }
        if (off == LCD_IF) {
            a->lcd_cfg = v;
            return;
        }
        if (off == LCD_IF + 4) {
            a->lcd_ctrl = v;
            return;
        }
        if (off == LCD_IF + 8) {
            lcd_data(a, v);
            return;
        }
        if (off == DMA_CFG) {
            a->dma_cfg = v;
            return;
        }
        if (off == DMA_CFG + 4) {
            a->dma_cfg |= v;
            return;
        }
        if (off == DMA_CFG + 8) {
            a->dma_cfg &= ~v;
            return;
        }
        if (off >= DMA_BASE && off < DMA_BASE + NG_DMA_CHANNELS * DMA_STEP) {
            dma_write(a, off - DMA_BASE, v);
            return;
        }
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP) {
            int b = (int)((off - INTC_IRQ) / INTC_STEP);
            u32 r = off & 0x3F;
            /* +04: the enable mask itself; ENOS read-modify-writes it
             * (flash 0x27FB0C) [ROM]. */
            if (r == 0x04) {
                a->irq_enable[b] = v;
                update_lines(a);
                return;
            }
            if (r == 0x08) {
                a->irq_enable[b] |= v;
                update_lines(a);
                return;
            }
            if (r == 0x0C) {
                a->irq_enable[b] &= ~v;
                update_lines(a);
                return;
            }
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP) {
            int b = (int)((off - INTC_FIQ) / INTC_STEP);
            u32 r = off & 0x3F;
            if (r == 0x04) {
                a->fiq_enable[b] = v;
                update_lines(a);
                return;
            }
            if (r == 0x08) {
                a->fiq_enable[b] |= v;
                update_lines(a);
                return;
            }
            if (r == 0x0C) {
                a->fiq_enable[b] &= ~v;
                update_lines(a);
                return;
            }
        }
        if (off >= TIMER_BASE && off < TIMER_BASE + NG_TIMERS * TIMER_STEP) {
            NgTimer *t = &a->timer[(off - TIMER_BASE) / TIMER_STEP];
            ng_asic_advance(a, a->cpu->cycles);
            switch ((off - TIMER_BASE) % TIMER_STEP) {
            case 0x04:
                t->mode = v;
                t->frac = 0;
                return;
            case 0x08:
                t->served = v;
                return;
            case 0x0C:
                t->prescaler = v;
                return;
            case 0x10:
                t->counter = v;
                t->frac = 0;
                return;
            case 0x18:
                t->reload = v;
                return;
            default:
                break;
            }
        }
    }
    if (size == 2 && off == 0x150004) {
        a->reg_150004 = (u16)v;
        return;
    }
    if ((size == 2 || size == 4) && (i = dpll_index(off)) >= 0) {
        dpll_write(a, i, v);
        return;
    }
    if (size == 2 && off == CHIP_REV) {
        return; /* read-only [HYP] */
    }
    if (size == 2 && off == CLKMODE) {
        u16 keep = (v & CLKMODE_TYPE) ? 0u : (u16)(a->clkmode & CLKMODE_TYPE);
        a->clkmode = (u16)(v | keep);
        return;
    }
    if (size == 2 && off == SETCLR) {
        a->setclr |= (u16)v;
        return;
    }
    if (size == 2 && off == SETCLR2) {
        a->setclr2 |= (u16)v;
        return;
    }
    if (size == 2 && off == SETCLR2 + 2) {
        a->setclr2 = (u16)(a->setclr2 & ~v);
        return;
    }
    if (size == 2 && off >= FBUS && off < FBUS + 2u * NG_FBUS_REGS) {
        if (off == FBUS + FBUS_EVENTS) {
            a->fbus[FBUS_EVENTS >> 1] = (u16)(a->fbus[FBUS_EVENTS >> 1] & ~v);
            return;
        }
        if (off == FBUS + UART_TX_DATA) {
            adsp_take_byte(a, (u8)(v >> 8));
        }
        if (off == FBUS + UART_TX_COUNT) {
            a->uart_tx_done_at = a->cpu->cycles + ((v & 15u) + 1u) * ((u64)a->cpu_hz / 1000000u * UART_BYTE_NS / 1000u);
        }
        a->fbus[(off - FBUS) >> 1] = (u16)v;
        return;
    }
    if (size == 2 && off == SETCLR + 2) {
        a->setclr = (u16)(a->setclr & ~v);
        return;
    }
    if (size == 2) {
        int g;
        for (g = 0; g < NG_IRQ_GROUPS; g++) {
            if (off == grp_pending[g]) {
                a->grp_pend[g] = (u16)(a->grp_pend[g] & ~v);
                grp_update(a, g);
                return;
            }
            if (off == grp_disable[g]) {
                a->grp_en[g] = (u16)(a->grp_en[g] & ~v);
                grp_update(a, g);
                return;
            }
            if (off == grp_enable[g]) {
                a->grp_en[g] |= (u16)v;
                grp_update(a, g);
                return;
            }
        }
    }
    if (size == 2 && off == GENIO + 0x00) {
        a->genio_ctl = (u16)v;
        return;
    }
    if (size == 2 && (off == GENIO + 0x20 || off == GENIO + 0x22 || off == GENIO + 0x38)) {
        a->mbus[off == GENIO + 0x20 ? 0 : off == GENIO + 0x22 ? 1
                                                              : 2] = (u16)v;
        return;
    }
    if (size == 2 && off == GENIO + 0x1C) {
        a->genio_drive = (u16)(v & 0x7FFFu);
        return;
    }
    if (size == 2 && off == GENIO + 0x1E) {
        a->genio_line = (u16)v;
        return;
    }
    if (size == 2 && off >= GENIO + 0x02 && off <= GENIO + 0x14) {
        switch (off - GENIO) {
        case 0x02:
            a->genio_latch[0] |= (u16)v;
            return;
        case 0x06:
            a->genio_latch[1] |= (u16)v;
            return;
        case 0x04:
            a->genio_latch[0] = (u16)(a->genio_latch[0] & ~v);
            return;
        case 0x08:
            a->genio_latch[1] = (u16)(a->genio_latch[1] & ~v);
            return;
        case 0x0E:
            a->genio_dir[0] = (u16)v;
            return;
        case 0x10:
            a->genio_dir[1] = (u16)v;
            return;
        case 0x12:
            a->genio_cfg[0] = (u16)v;
            return;
        case 0x14:
            a->genio_cfg[1] = (u16)v;
            return;
        default:
            break; /* the input registers are read-only */
        }
    }
    if (size == 2 && off >= FRAME && off <= FRAME + 6) {
        ng_asic_advance(a, a->cpu->cycles);
        if (off == FRAME) {
            a->frame_count = (u16)v;
            return;
        }
        if (off == FRAME + 2) {
            a->frame_reload = (u16)v;
            return;
        }
        if (off == FRAME + 4) {
            a->frames = (u16)v;
            return;
        }
        if (off == FRAME + 6) {
            a->frame_cmp = (u16)v;
            return;
        }
    }
    if (size == 2 && off == SBUS + 0x00) {
        a->sbus_len = (u16)v;
        return;
    }
    if (size == 2 && off == SBUS + 0x02) {
        sbus_command(a, (u16)v);
        return;
    }
    if (size == 2 && off == SBUS + 0x04) {
        a->sbus_data_hi = (u16)v;
        return;
    }
    if (size == 2 && off == SBUS + 0x06) {
        sbus_write_data(a, (u16)v);
        return;
    }
    if (size == 2 && kp_reg(off)) {
        kp_write(a, off, (u16)v);
        return;
    }
    if (!(off & (u32)(size - 1)) && (i = plain_find(off, size)) >= 0) {
        a->plain[i] = size == 4 ? v : size == 2 ? (v & 0xFFFF)
                                                : (v & 0xFF);
        if (off == DSP_RELEASE && (v & DSP_RELEASE_RUN) == DSP_RELEASE_RUN) {
            dsp_release(a);
        }
        if (off == RESET_CTRL && (v & RESET_REQ)) {
            ng_log(NG_LOG_WARN, "the phone's software resets the phone: %04X written to %08X at %08X, reason %u",
                   (unsigned)v, (unsigned)(NG_PERIPH_PA + off), (unsigned)a->cpu->pc,
                   (unsigned)a->sram[RESET_REASON & (NG_SRAM_SIZE - 1u)]);
            a->cpu->stop = ARM_STOP_RESET;
        }
        return;
    }
    ng_bus_unhandled(a->bus, "asic", NG_PERIPH_PA + off, 1, size, v);
}

void ng_asic_reset(NgAsic *a)
{
    NgBus *bus = a->bus;
    ArmCpu *cpu = a->cpu;
    u16 *fb = a->lcd_fb;
    u32 pixels = a->lcd_pixels;
    u64 rtc = rtc_seconds(a);       /* the UEM clock runs on */
    u32 battery[3], keys = a->keys; /* the keys stay held */
    /* [HYP] Everything reads as zero after reset until measured. */
    memcpy(battery, &a->sbus_regs[UEM_REG(2)], sizeof battery);
    memset(a, 0, sizeof *a);
    a->rtc_start = rtc;
    a->keys = keys;
    memcpy(&a->sbus_regs[UEM_REG(2)], battery, sizeof battery);
    a->bus = bus;
    a->cpu = cpu;
    a->lcd_fb = fb;
    a->lcd_pixels = pixels;
    /* [HYP] the panel's window is the whole screen until set */
    a->lcd_x1 = NG_LCD_COLS - 1;
    a->lcd_y1 = (u16)(pixels ? pixels / NG_LCD_COLS - 1 : 0);
    a->cpu_hz = SYSCLK_HZ;
    a->now = cpu->cycles;
    a->sbus_regs[NG_SBUS_ID_REG] = NG_SBUS_ID;
    a->sbus_cmd = SBUS_DONE;
    a->frame_reload = a->frame_count = FRAME_RELOAD_RESET;
    a->genio_in[0] = 0x3C56u; /* idle levels read on a phone [DEV] */
    a->genio_in[1] = 0x119Fu;
    ng_simcard_init(&a->sim, NULL, NULL);
    ng_mmc_reset(&a->mmc);
    mmc_lines(a);
}

void ng_asic_init(NgAsic *a, NgBus *bus, ArmCpu *cpu)
{
    a->bus = bus;
    a->cpu = cpu;
    cpu->rom_hle = rom_hle;
    cpu->rom_hle_ctx = a;
    a->sbus_regs[UEM_RTC_SET] = UEM_RTC_SET_VALUE; /* power-on, see UEM_RTC_SET */
    ng_bus_map_io(bus, "onchip", NG_ISRAM_PA, NG_ISRAM_SIZE, onchip_read, onchip_write, a,
                  ISRAM_COST, ISRAM_COST);
    ng_bus_map_io(bus, "memctl", NG_MEMCTL_PA, NG_MEMCTL_SIZE, memctl_read, memctl_write, a,
                  ASIC_COST_N, ASIC_COST_S);
    ng_bus_map_io(bus, "trace", NG_TRACE_PA, NG_TRACE_SIZE, trace_read, trace_write, a,
                  ASIC_COST_N, ASIC_COST_S);
    ng_bus_map_io(bus, "dbgport", NG_DBGPORT_PA, NG_DBGPORT_SIZE, dbgport_read, dbgport_write, a,
                  ASIC_COST_N, ASIC_COST_S);
    ng_bus_map(bus, "dspmem", NG_DSPMEM_PA, NG_DSPMEM_SIZE, a->dspmem, 1, ASIC_COST_N, ASIC_COST_S);
    ng_bus_map(bus, "mdi", NG_MDI_PA, NG_MDI_SIZE, a->mdi, 1, ASIC_COST_N, ASIC_COST_S);
    ng_bus_map_io(bus, "asic", NG_REGS_PA, NG_PERIPH_PA + NG_PERIPH_SIZE - NG_REGS_PA, periph_read, periph_write, a,
                  ASIC_COST_N, ASIC_COST_S);
    ng_asic_reset(a);
}
