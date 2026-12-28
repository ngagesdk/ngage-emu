/* ngage-emu: the N-Gage's Nokia ASIC.
 *
 * Register map, as established from the NEM-4 ROM (kernel variant code
 * around 0x50313000 and the bootstrap at 0x798):
 *
 *   Memory controller, PA 0x08000000 (kernel VA 0x59E00000)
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
 *     +120014, +120018       clock control: 1s written to +14  [ROM]
 *                            set bits, 1s written to +18 clear
 *                            them, both read the register (see
 *                            clock_pair_write). Bits 15-19 divide
 *                            the CPU's clock for the peripheral bus and
 *                            timers 0-4 (bus_div) [DEV]; Pulse changes
 *                            it to overclock (see PULSE.md)
 *     +120100 + 0x40*b       IRQ bank b (0..2), 32 sources each [ROM]
 *         +04  read: the enabled sources (a running phone reads
 *              02000001, 00114000, 00000800: what the kernel enabled)
 *                                                               [DEV]
 *         +08  write 1s: enable those sources
 *         +0C  write 1s: disable those sources
 *         +10  read: the pending enabled sources; ENOS writes 1s there
 *              to acknowledge some                                [ROM]
 *         +14  read: number of the pending enabled source plus 1, or 0
 *              if none [ROM]: the kernel's IRQ dispatcher (0x50322880)
 *              reads +14 of each bank, runs handler 92 + 32*b + value,
 *              and reads again until all three give 0. The lowest
 *              number wins [HYP]. The read acknowledges nothing: see
 *              intc_first.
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
 *                            to 115200 bit/s], see "FBUS service port"
 *                            below; and the audio DSP's port. The other
 *                            registers are storage, except:
 *         +04  read: line status. The driver's sleep path waits for
 *              bits 7-8 (and checks bits 6-8) to be set, its error path
 *              reads bits 4, 5, 7 and 8. Reads 0x1C0 [HYP: transmitter
 *              empty and the line idle], without bit 8 while a half word
 *              is being sent; writes are kept apart.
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
 *     enable reads the enable mask; disable reads its inverse, in all
 *     seven groups [DEV, ngbench]. A phone reads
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
 *                  (phone: 0xD371 / 0xEE37, 0xD3F1 / 0xEFFF).
 *                  Direction 1 = output, unlike the pins at +120C00
 *                  [DEV, SCH]: on the phone the bits of what only the
 *                  UPP drives (display reset 4, amplifier 8, card
 *                  supply 12 and 15, supplies 14, 16 and 25, flash write
 *                  protect 17, 18 and 27) are 1, the keys' (1, 2, 10,
 *                  11, 13 and 28) are 0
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
 *         +00  reads 0x64, +14 and +1C 0xFFFFFFFF, in all six [DEV]
 *         +04  mode, 2 bits [DEV]: 0 stopped, 1 counting down through
 *              0, 2 counting down and reloading (the kernel writes it 6
 *              times, reading it back in between, before relying on it)
 *         +08  served, 1 bit, and the timer's interrupt with it [DEV:
 *              timers2.txt, timers3.txt]: set when the timer expires;
 *              cleared by a write to the counter in mode 1 or 2 (not
 *              in mode 0) and by going to mode 1 with a count. In mode
 *              2 it takes bit 0 of what is written; stopped, writing 1
 *              sets it and 0 does nothing; in mode 1 writes do
 *              nothing. The bootstrap's wait loop at 0x3268 and the
 *              kernel's at 0x50323F78 poll it
 *         +0C  prescaler, 12 bits: the timer counts at its input /
 *              (prescaler + 1) [DEV] (0 in all six on a running phone)
 *         +10  counter, counting down
 *         +18  reload
 *              Rates, modes and periods: see "timers" below. [ROM] Timer 0 is
 *              the kernel's tick (mode 2, reload 406250), timer 1 its
 *              event timer (0x50322A64, mode 1, counter 0x7FFFFFFF
 *              minus deadlines), timer 2 its busy wait (0x50323F4C:
 *              mode 1 with a count, polling served), timer 4 its
 *              software interrupt (0x50322968: mode 2, counter 1).
 *              Timer 3 had reload 390 and counter 164 in mode 0 on a
 *              phone: something else uses it (rewriting it restarted
 *              the phone) [DEV]. Timer 5 runs at 32768 Hz in mode 1.
 *              Reading any register of it takes 5 of its ticks,
 *              153 us, and ends on one [DEV: clock.txt].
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
 *              Pin 9 is treated as cable state by ROM: adspctrl.ldd samples
 *              it every millisecond (0x510E9DFC), debounces 50 equal samples,
 *              and reports USB state through control 7 (0x510E99E8); the
 *              server then shows the USB icon and unmounts the card.
 *              Schematic sheet A-14 routes VBUS-derived "WD2 USB detect"
 *              to UPP GPIO(37:0) bit 20 [SCH]; its mapping to this
 *              register's bit 9 is unresolved. No cable is modelled: low.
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
 *                            manual). Written, it locks anew, the same
 *                            value too; until then [HYP] the CPU runs
 *                            at 26 MHz (dpll_write).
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
 * LOCAL mode never starts its user interface. A phone with its battery
 * reads 461 [DEV]. */
#include "asic.h"
#include "cdsp.h"
#include "pnlog.h"

#include <stdio.h>
#include <string.h>

#include "imei.h"
#include "keys.h"
#include "log.h"

/* The peripheral bus's access times, in ticks of its clock (arm920t.c,
 * "memory timing"): reads timed on a phone with device/ngbench [DEV]
 * (docs/HARDWARE.md, "CPU and memory timing"); writes measured for the
 * on-chip RAM [DEV], two ticks less than its reads, and taken as two
 * ticks less than the block's reads elsewhere [HYP]. */
#define TICKS_ISRAM_R    8 /* [DEV] 0x0C004000 */
#define TICKS_ISRAM_W    6 /* [DEV] */
#define TICKS_REGS_R     7 /* [DEV] 0x0C120000-0x0C12FFFF: clocks, GPIO, timers */
#define TICKS_WRITE_LESS 2
/* The other blocks take some ticks and a time in the CPU's cycles, which a
 * tick rounds up. [DEV] The ticks were read on a phone with the bus at a third
 * to a sixth of the CPU's clock (bus.txt), and the split fitted to them. With
 * the DPLL at a multiple of 26 MHz and the bus at a quarter, a read takes a
 * tick more after some locks than after others; the emulator always takes it, as
 * a phone does at its stock clock. With a DPLL value that divides, as Pulse's
 * do, it never came: SLOW_DIV_*. */
#define SLOW_TICKS(ticks, cycles, div) ((int)((ticks) + ((cycles) + (div) - 1u) / (div)))
#define SLOW_R(div)                    SLOW_TICKS(6u, 21u, div) /* DPLLs 0x0C148000, groups 0x0C150000; [HYP] \
                                                                 * all others above 0x0C130000, the DSP memory */
#define SLOW_W(div)     SLOW_TICKS(3u, 25u, div)                /* 0x0C150030; [HYP] the others */
#define SLOW_DIV_R(div) SLOW_TICKS(8u, 12u, div)
#define SLOW_DIV_W(div) SLOW_TICKS(4u, 20u, div)
#define MDI_R(div)      SLOW_TICKS(6u, 23u, div) /* 0x0C115000 */
#define CHIPREV_R(div)  SLOW_TICKS(7u, 9u, div)  /* 0x0C14B000 */
#define TICKS_PORT      7                        /* [HYP] trace and debug ports */
#define MEMCTL_COST     4                        /* [DEV] 5 cycles with the LDR's own */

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
#define DMA_SRC0        6 /* bank 0 interrupt source of channel 0 */
/* The card's bus clock is set by bits 7-10 of the clock control register
 * (+120014 / +120018). [ROM] epbus.dll (0x503F5094) knows two settings:
 *   0x580  before CMD0-6 and 8 after the card's power-up (0x503F5190):
 *          identification
 *   0x480  before every other command (0x503F51FC): data transfer, what a
 *          running phone reads [DEV]
 * [DEV] What each does, from the time a card's response takes (ngbench,
 * mmcbench.c; HARDWARE.md, "Memory card"): 26 MHz with bits 7 and 8 clear,
 * a third of it with bit 7 set; with bit 8 set a 144th, or a 180th if bit 9
 * is set too, whatever bit 7. With bit 10 clear the phone restarted: [HYP] it
 * stops the controller's clock, and the emulator ignores it. epbus.dll never
 * looks at the speed the card's CSD allows.
 * The card has one data line (CLK, CMD and DAT0 [DOC]). */
#define CLK_MMC_DIV3 0x00000080u
#define CLK_MMC_SLOW 0x00000100u
#define CLK_MMC_180  0x00000200u
static void dma_finish(NgAsic *a, int ch);
#define CHIP_REV 0x14B000u
#define FRAME    0x150112u
#define GENIO    0x150200u
static const u32 grp_pending[NG_IRQ_GROUPS] = {
    0x1500B8u, 0x1500BAu, 0x150100u, 0x150102u, 0x150104u, 0x150106u, 0x150108u
};
static const u32 grp_disable[NG_IRQ_GROUPS] = {
    0x150008u, 0x15000Cu, 0x150010u, 0x150014u, 0x150018u, 0x15001Cu, 0x150020u
};
static const u32 grp_enable[NG_IRQ_GROUPS] = {
    0x15000Au, 0x15000Eu, 0x150012u, 0x150016u, 0x15001Au, 0x15001Eu, 0x150022u
};
#define SETCLR          0x150030u
#define SETCLR2         0x150034u
#define CLKMODE         0x150002u
#define CLKMODE_TYPE    0x0078u /* bits 3-6, the system type */
#define CLKMODE_DSP_RUN 0x0001u /* [ROM] Hw_mdi.c writes it once the mailboxes are clear, then waits 200 ms */
/* [DEV] A phone reads 0343 here under Symbian, though ENOS writes 0040, 2
 * and last 1 [ROM]: these two stay set, until a reset [HYP]. An ENOS that
 * starts a second time, as beside Linux, so finds the DSP running and does
 * not start it again: it waited for device 0x7C and reset the phone with
 * reason 24 [DEV]. */
#define CLKMODE_STAYS      0x0003u
#define FBUS               0x150500u
#define FRAME_CMP_BIT      0x0100u /* group 2, see the frame counter */
#define FRAME_TICK_BIT     0x0080u
#define FBUS_STATUS_IDLE   0x01C0u /* [HYP] see the FBUS notes above */
#define FBUS_EVENTS        0x14u   /* event register, see the FBUS notes */
#define FBUS_TX_DONE       0x0004u
#define RESET_CTRL         0x150000u
#define RESET_REQ          0x000Cu /* bits written to reset the phone */
#define RESET_BY_WATCHDOG  0x0002u /* [HYP] ENOS's reason 25 */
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
 * phone on. The RH-29 looks 1.85 s after power-on, as its display takes
 * two waits of 0.1 s first, so its key is held for 2.5 s. */
#define UEM_STATUS    0x3Fu
#define UEM_POWER_KEY 0x0002u
#define UEM_CHARGER   0x0008u /* see "charging" */

/* UEM ADC [ROM]: software writes the channel to bits 11-15 of register
 * 0x39 (or 0x139: the bootstrap and the Symbian kernel use that one) and
 * reads the 10-bit result from 0x3A. The field holds UEM channel x 2 + 1
 * (ENOS's driver, flash 0x514C0FC0, writes (channel << 1) | 1); even
 * values (20, from 0x515C22EE) select something else and read 0 here.
 * ENOS reads by logical channel and maps it to a UEM channel at
 * 0x515B7F40 (docs/HARDWARE.md, "UEM ADC channels"). Values: [ROM] the
 * BSI band of a Nokia battery; [HYP] 3.9 V for VBAT (ENOS's battery
 * check reads 6.0 mV a step); [DEV] the rest as a NEM-4 read them
 * through ENOS's energy management server (ngflash diag, phone on the
 * Twister, no charger), raw. Names after the slash are [HYP]. */
#define UEM_ADC_CTRL 0x39u
/* [DEV] adc.txt: a read of the result right after the channel was written
 * gave 0, one about 27 us later the value with bit 13 set, and so did all
 * later ones: more than 27 us from the write. [run] ENOS reads the result
 * once, 36 us after the write, without looking at bit 13; were it later than
 * that, each battery check would be of 0 and the meter stay at one bar.
 * [HYP] The time, in between. */
#define UEM_ADC_DONE 0x2000u
#define UEM_ADC_US   32u
/* [DEV] volt.txt: channel 12 gives the battery's voltage only while UEM
 * register 0x09 is 0, and from the write to 0x19 after the one that follows
 * the change; else 13 to 18. [ROM] ENOS keeps 8 there and does those writes
 * before each battery check (0x514C1014). */
#define UEM_ADC_SET     0x29u
#define UEM_ADC_NO_VBAT 13u

static const u16 adc_nem4[NG_ADC_CHANNELS] = {
    0,                  /* 0: not read by ENOS */
    288,                /* 1: logical 5 / battery temperature, 301 K */
    1007,               /* 2: logical 9 */
    1010,               /* 3: logical 10, read by the radio code / a temperature */
    682,                /* 4: logical 8 */
    5,                  /* 5: logical 6, read by the accessory code */
    NG_UEM_ADC_BATTERY, /* 6: logical 4, BSI */
    505,                /* 7: logical 11 */
    328,                /* 8: logical 12 */
    1,                  /* 9: logical 2 / charger voltage, none */
    14,                 /* 10: logical 3, read by the charger code / current */
    0,                  /* 11: read by the kernel at start-up; not known */
    0x28A,              /* 12: logical 0 and 1, VBAT, 3.9 V */
    1002,               /* 13: logical 7 / VBACK? */
};

/* [DEV] The RH-29: adc.txt on an N-Gage QD that ran Symbian. Its channel 3
 * reads as its battery temperature does, and 4, 7 and 8 differ from the
 * NEM-4's too. Channel 9 gave 384, 6.0 V: [HYP] it was on a charger; without
 * one it is taken to read as the NEM-4's does. [HYP] VBAT is 3.9 V as there. */
static const u16 adc_rh29[NG_ADC_CHANNELS] = { 21, 302, 1001, 301, 1004, 6, 451, 463, 453, 1, 3, 10, 0x28A, 999 };

static u32 uem_adc(NgAsic *a)
{
    unsigned field = (unsigned)(a->adc_sel >> 11);
    if (!(field & 1u) || (field >> 1) >= NG_ADC_CHANNELS) {
        return 0;
    }
    a->sense.adc_reads[field >> 1]++;
    if ((field >> 1) == NG_ADC_VBAT && !a->adc_vbat) {
        return UEM_ADC_NO_VBAT;
    }
    return a->sense.adc[field >> 1];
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
 * power key is UEM register 0x1F bit 1 (see UEM_POWER_KEY) and raises the
 * UEM's interrupt (power_key_press).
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
 * when a line goes low: the matrix one when an enabled row does.
 *
 * The RH-29 has no pins of its own for the rocker and does without GPIO 19
 * [ROM: V4.60's ekeyb.dll, 0x5041C068, knows four wirings, and its ecust.dll
 * always answers 3 for the one to use (0x50343FF4): the table at 0x5041D350]:
 *          D0     D1     D2     D3     D4
 *   E0     Up     Left   RSK    C      Menu
 *   E1     Down   Right  End    Edit   Select
 *   E2     LSK           1      6      8
 *   E3     Send          5      7      #
 *   E4                   9      0      3
 *   E5                   *      2      4 */
#define KP_D(n)      (1u << (n))       /* port D pin n */
#define KP_E(n)      (1u << (5 + (n))) /* port E pin n */
#define KP_G19       (1u << 11)
#define KP_ROWS      0x07E0u
#define KP_PORT_D    0x150400u
#define KP_PORT_E    0x15040Cu
#define KP_PIN_COL   0x00080000u /* GPIO 19 */
#define KP_GROUP     2
#define KP_GROUP_BIT 0x0004u
#define ROCKER_GROUP 3

typedef struct KpKey
{
    u8 key;
    u16 row, col;
} KpKey;

static const KpKey kp_matrix[] = {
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

static const KpKey kp_matrix_rh29[] = {
    { NG_KEY_UP, KP_E(0), KP_D(0) },
    { NG_KEY_LEFT, KP_E(0), KP_D(1) },
    { NG_KEY_RSOFT, KP_E(0), KP_D(2) },
    { NG_KEY_CLEAR, KP_E(0), KP_D(3) },
    { NG_KEY_MENU, KP_E(0), KP_D(4) },
    { NG_KEY_DOWN, KP_E(1), KP_D(0) },
    { NG_KEY_RIGHT, KP_E(1), KP_D(1) },
    { NG_KEY_END, KP_E(1), KP_D(2) },
    { NG_KEY_EDIT, KP_E(1), KP_D(3) },
    { NG_KEY_SELECT, KP_E(1), KP_D(4) },
    { NG_KEY_LSOFT, KP_E(2), KP_D(0) },
    { NG_KEY_1, KP_E(2), KP_D(2) },
    { NG_KEY_6, KP_E(2), KP_D(3) },
    { NG_KEY_8, KP_E(2), KP_D(4) },
    { NG_KEY_SEND, KP_E(3), KP_D(0) },
    { NG_KEY_5, KP_E(3), KP_D(2) },
    { NG_KEY_7, KP_E(3), KP_D(3) },
    { NG_KEY_HASH, KP_E(3), KP_D(4) },
    { NG_KEY_9, KP_E(4), KP_D(2) },
    { NG_KEY_0, KP_E(4), KP_D(3) },
    { NG_KEY_3, KP_E(4), KP_D(4) },
    { NG_KEY_STAR, KP_E(5), KP_D(2) },
    { NG_KEY_2, KP_E(5), KP_D(3) },
    { NG_KEY_4, KP_E(5), KP_D(4) },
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

/* The keys with a GENIO pin: none on the RH-29. */
static size_t kp_rockers(const NgAsic *a)
{
    return a->model->id == NG_MODEL_RH29 ? 0 : sizeof kp_rocker / sizeof kp_rocker[0];
}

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
    const int rh29 = a->model->id == NG_MODEL_RH29;
    const KpKey *k = rh29 ? kp_matrix_rh29 : kp_matrix;
    const size_t n = rh29 ? sizeof kp_matrix_rh29 / sizeof *k : sizeof kp_matrix / sizeof *k;
    u32 low = kp_driven_low(a), before;
    size_t i;
    do {
        before = low;
        for (i = 0; i < n; i++) {
            if ((a->keys & NG_KEY_BIT(k[i].key)) && (low & (k[i].row | k[i].col))) {
                low |= k[i].row | k[i].col;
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
    u16 lv = (u16)((a->port_data[p] & drive) | (0xFFu & ~(u32)drive));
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

static void power_key_press(NgAsic *a);

void ng_asic_set_keys(NgAsic *a, u32 keys)
{
    u32 pressed = keys & ~a->keys;
    u16 bits = 0;
    size_t i;
    a->keys = keys;
    for (i = 0; i < kp_rockers(a); i++) {
        if (pressed & NG_KEY_BIT(kp_rocker[i].key)) {
            bits |= kp_rocker[i].bit;
        }
    }
    if (bits) {
        grp_raise(a, ROCKER_GROUP, bits);
    }
    if (pressed & NG_KEY_BIT(NG_KEY_POWER)) {
        power_key_press(a);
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
        *m = (u8)((*m | (v & 0xFFu)) & ~((u32)v >> 8));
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
        for (i = 0; i < kp_rockers(a); i++) {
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

/* A pin's own level: what it drives, or what its input reads. */
int ng_asic_genio(const NgAsic *a, int pin)
{
    int port = pin >> 4;
    u16 out = a->genio_dir[port];
    return (((a->genio_latch[port] & out) | (genio_input(a, port) & ~out)) >> (pin & 15)) & 1;
}

int ng_asic_key_row(const NgAsic *a, int n) { return (kp_port_levels(a, 1) >> n) & 1; }

/* [SCH] Column 5 is UPP pin GPIO30. [ROM] ekeyb.dll has it at bit 19 of the
 * register: the register's bits do not have the pins' numbers. */
int ng_asic_key_column(const NgAsic *a, int n) { return n < 5 ? (kp_port_levels(a, 0) >> n) & 1 : ng_asic_gpio(a, 19); }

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
#define LPRF_BASE      0xA0u /* serial bus device 5 (btmod.c): registers 0xA0-0xBF */
#define LPRF_IRQ_GROUP 3
#define LPRF_IRQ_BIT   0x0010u

/* Zocus, the current sensor, is serial bus device 4 (registers 0x80-0x9F;
 * cbus.dll's table at 0x50383574 gives ENOS's logical registers 0x2D-0x45
 * as device 4 registers 0-0x18) [ROM]. Register 0x80 is its chip id (see
 * NgModel). ENOS's current measurement (0x51653CA4, answering the
 * start-up self-test ST_CURRENT_CONS_TEST through resource 0x17) reads:
 *     0x8F  a reference count; outside 1140-2650 it reports error 32765
 *     0x95  the current sample (signed); 0 gives error 32766
 *     0x8E  for the other measurement mode; must be 1 to 0xFFFF - 0x8F
 * and turns them into the current with 0.5, 2200 and 1.0742: about
 * (0x95 / 0x8F - 0.5) x 2200 mA (a sample of 64 gave -1037). The self-test
 * fails when both of its two measurements are an error.
 * [DEV] A phone read (device/ngbench/tests/zocus.txt, ngbench running, no
 * charger): 0x80 0x0442, 0x85 4, 0x8D 0x1300, 0x8E 0x8B64, 0x8F 1437 at
 * every read, 0x95 786-796 from read to read, 0x97 0x7F00, the rest 0.
 * That is about +120 mA. The reference and the sample come from NgSense.
 * [DEV] An RH-29 on its charger: 0x80 0x0461, 0x8D 0x1300, 0x8F 1357-1361,
 * 0x97 0x6E00; 0x95 was 314-318 or 794-801, 0x8E 0x568A and 0x7B3A. That is
 * -580 mA while the charger's pulse is on and +190 between two.
 *
 * The measurement [ROM]: ENOS writes a length to the low byte of 0x8D, clears
 * and sets bit 2 of 0x85 to begin (0x51653FE4), and gets an interrupt when
 * the result is in 0x8E: bit 6 of 0x81, which writing 1 clears, let through by
 * a clear bit 6 in 0x82, on interrupt source 46 (ENOS's id 0x474, handler
 * 0x515B7B70). The current is then 1100 x (0x8E - 0x7FFF) / (0x8F x (length
 * + 1)) mA, and ENOS counts 50 ms for each of the length + 1 steps
 * (0x51653F24). So each step adds twice the sample less the reference to a sum
 * that starts at 0x7FFF. The phone's values fit: 0x8E is 20 steps of a sample
 * of 791.4, and 0x8D's high byte, 0x13, is the length of those 20.
 * Without the interrupt ENOS takes the sensor for broken (0x515C6324), and
 * then ends charging at 4.0 V instead of 4.2 V (0x515C2AAC).
 * [HYP] The measurements follow one another while bit 2 of 0x85 is set, and
 * 0x8D's high byte is the length of the result in 0x8E. A sensor that a
 * fault keeps off the bus (fault.h) is a dead one: it asks for no interrupt.
 * [OPEN] Why the phone's result stood still while ngbench ran. */
#define ZOCUS_INT      0x81u
#define ZOCUS_MASK     0x82u
#define ZOCUS_CTRL     0x85u
#define ZOCUS_LENGTH   0x8Du
#define ZOCUS_RESULT   0x8Eu
#define ZOCUS_INT_DONE 0x0040u
#define ZOCUS_RUN      0x0004u
#define ZOCUS_SOURCE   46
#define ZOCUS_SUM0     0x7FFF
#define ZOCUS_STEPS_S  20u /* a second */
#define ZOCUS_REF      0x8Fu
#define ZOCUS_SAMPLE   0x95u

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

/* UEM IMEI [ROM: Hw_sec.c]. ENOS reads UEM registers 0x1B-0x1E, all 16
 * bits (Hw_uem.c's logical registers 0x1B-0x1E, the table at 0x516CDAC8),
 * as 8 bytes, high byte first (0x514BF958). It compares them with the first
 * 8 bytes of the IMEI in the security record in flash (see the on-chip ROM
 * routines below); when they differ the phone takes its IMEI as unknown,
 * all 0xF digits, which the *#06# note shows as question marks
 * (0x514BF528, 0x514BFC7C). At start-up, when they are not all zero, it
 * loads the record's first 8 bytes into UEM registers 0x19-0x1A
 * (0x514BF460). [HYP] The UEM's own copy of the IMEI reads there, as
 * ng_imei_to_bcd gives it; what ENOS writes to register 0x1B (the
 * EAR_DATA loop-back, see above) goes to another register, kept apart. */
#define UEM_IMEI      0x1Bu
#define UEM_IMEI_REGS 4u

static u32 uem_imei(const NgAsic *a, u32 n)
{
    unsigned char bcd[NG_IMEI_BCD_BYTES];
    ng_imei_to_bcd(a->imei, bcd);
    return ((u32)bcd[2 * n] << 8) | bcd[2 * n + 1];
}

static u64 rtc_seconds(const NgAsic *a)
{
    return a->rtc_start + a->clock32k / 32768u;
}

/* [DEV] A transfer takes about 11 us and 1 us a data bit (+00 + 1 bits):
 * ngbench polled the done bit 36 times for an 8-bit read and 51 for a
 * 16-bit one ([HYP] a 1 MHz bus clock, the rest the address frame). */
#define SBUS_FIXED_NS 11000u
#define SBUS_BIT_NS   1000u

static void sbus_start(NgAsic *a)
{
    u64 ns = SBUS_FIXED_NS + (u64)SBUS_BIT_NS * ((a->sbus_len & 0x1Fu) + 1u);
    a->sbus_busy = a->cpu->cycles + ns * a->cpu_hz / 1000000000u;
}

#define UEM_ADSP 0x10u /* UEM register of the audio DSP, see adsp_power */

/* A held data line, by the device a command addresses (fault.h). [HYP] The
 * phone's side of the bus drives the clock, so it finishes its transfer. */
static int sbus_held(const NgAsic *a, u16 cmd) { return a->sbus_fault[(sbus_index(cmd) >> 5) & 7u]; }

static void sbus_command(NgAsic *a, u16 cmd)
{
    if ((cmd & SBUS_READ) && sbus_held(a, cmd)) {
        u32 v = sbus_held(a, cmd) == 1 ? 0u : sbus_mask(a);
        a->sbus_data = (u16)v;
        a->sbus_data_hi = (u16)(v >> 16);
        a->sbus_cmd = (u16)(cmd | SBUS_DONE);
        sbus_start(a);
    } else if (cmd & SBUS_READ) {
        u32 v = a->sbus_regs[sbus_index(cmd)];
        if (sbus_index(cmd) == UEM_STATUS && (a->clock32k < a->model->key_hold || (a->keys & NG_KEY_BIT(NG_KEY_POWER)))) {
            v |= UEM_POWER_KEY;
        }
        if (sbus_index(cmd) == UEM_STATUS && a->sense.charger) {
            v |= UEM_CHARGER;
        }
        if (sbus_index(cmd) == NG_UEM_ADC_RESULT) {
            v = a->cpu->cycles < a->adc_ready ? 0 : uem_adc(a) | UEM_ADC_DONE;
        }
        if ((sbus_index(cmd) & 0xFFu) == UEM_ADC_CTRL) {
            v = 0; /* [DEV] adc.txt */
        }
        if (a->imei && sbus_index(cmd) - UEM_REG(UEM_IMEI) < UEM_IMEI_REGS) {
            v = uem_imei(a, sbus_index(cmd) - UEM_REG(UEM_IMEI));
        }
        if ((sbus_index(cmd) & 0x1E0u) == LPRF_BASE) {
            v = lprf_read(a, sbus_index(cmd) & 0x1Fu);
        }
        if (sbus_index(cmd) == ZOCUS_REF) {
            v = a->sense.zocus_ref;
        }
        if (sbus_index(cmd) == ZOCUS_SAMPLE) {
            v = a->sense.zocus_sample;
            a->sense.zocus_reads++;
        }
        switch (sbus_index(cmd)) {
        case UEM_REG(0x09): /* volt.txt */
        case UEM_REG(0x0B):
        case UEM_REG(0x0D):
        case UEM_REG(0x0F):
        case UEM_REG(UEM_ADSP):
            /* [DEV] read 0 on a phone although the drivers write them
             * (device/ngbench/tests/uem.txt): write-only here */
            v = 0;
            break;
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
        sbus_start(a);
    } else {
        a->sbus_cmd = (u16)(cmd & ~SBUS_DONE); /* waits for its data */
    }
}

static void sim_uem(NgAsic *a, u32 v);
static void adsp_power(NgAsic *a);

/* The UEM's watchdog. [ROM] From 2.9 s after power-on the phone writes 0x20
 * to UEM register 0x12 every 2.9 s (through cbus.dll's write at 0x503822BC),
 * in a normal boot and with a full C: alike, and writes nothing else there.
 * [DOC: NEM-4 service manual, baseband "Watchdogs" and "Controlled
 * powering off", troubleshooting "Device does not stay on"] The time-out
 * is 32 s from reset, it cannot be disabled, a register sets it, and when
 * it runs out the UEM pulls PURX low and switches every regulator off; the
 * phone switches itself off by setting the time to zero.
 * [DEV: docs/FLASHING.md 12.3, our code on a phone] Only an 8-bit frame
 * sets the time; a 16-bit frame to 0x12 switches the phone off at once,
 * whatever the value. A boot that never gets to the firmware is switched
 * off 36.0-36.2 s after power-on, value 10 about 11.4 s after it was
 * written, value 2 about 2.5 s after the first write: one unit is about
 * 1.13 s, and the time after reset is 32 units. Written again and again,
 * value 2 still switched the phone off 2.5 s after the first write, and
 * 0x20 every 3-23 s did not keep it on past 36 s: from reset, a write can
 * shorten the time but not start it again. Stock firmware, which writes
 * only 0x20 there, stays on, so something it does first changes that.
 * [HYP] That is 0xAAAA, 0, 0xFFFF written to UEM register 0x16 just before
 * its first 0x20, which looks like an unlock sequence; the other writes
 * of that moment (UEM 0x06, 0x07, 0x0F, 0x10) are possible too
 * (HARDWARE.md). After it each 8-bit write starts the time again. The UEM's
 * power key watchdog (it switches off a hung phone while the key is
 * held, set up by software) is not modelled: its register is not known. */
#define UEM_WATCHDOG       0x12u
#define UEM_WATCHDOG_RESET 32u /* units */
#define UEM_WATCHDOG_MASK  0x3Fu
#define UEM_WATCHDOG_HZ    32768u /* the sleep clock, clock32k */
#define UEM_WATCHDOG_UNIT  37028u /* clock32k ticks, 1.13 s [DEV] */
#define UEM_WATCHDOG_8BIT  8u
#define UEM_WATCHDOG_KEY   0x16u /* [HYP] */
#define UEM_VBAT_OFF       90u   /* 2799 mV */

static const u16 uem_wd_keys[] = { 0xAAAAu, 0x0000u, 0xFFFFu };
#define UEM_WATCHDOG_KEYS (sizeof uem_wd_keys / sizeof uem_wd_keys[0])

/* --- charging ---------------------------------------------------------
 *
 * The UEM finds out that a charger is plugged in, and holds the switch
 * between it and the battery, which the software closes for a part of the
 * time (pulse width) [DOC: NEM-4 service manual, baseband "Charging"].
 * [ROM] ENOS's side of it, in UEM registers (Hw_uem.c, Hw_pwm.c at
 * 0x515B7CEC, Em_chr_info.c at 0x515C374C, the charging states around
 * 0x515C2484):
 *   0x1F bit 3  a charger is there (0x515B7DB4)
 *   0x15        interrupts that are pending, cleared by writing 1 (ENOS's
 *               register table has it as such, 0x516E52D0, and 0x05 too):
 *               bit 4 a charger came or went, bit 5 a pulse began, bit 9
 *               the power key was pressed
 *   0x16, 0x06  masks of 0x15 and 0x05, a set bit keeps it quiet
 *   0x0D        bit 3 pulses on, bit 0 one a second instead of 32, bit 1
 *               switch off (ENOS's "HW_CHA_PWM_32HZ_SW_OFF"), bit 2 with
 *               0x24 bit 12 one of three battery voltage limits, bit 4 not
 *               known
 *   0x0E        the pulse's length, 256 being all the time. One a second,
 *               the switch is closed during the pulse; at 32 a second it is
 *               open: to charge at full current, and to measure it, ENOS
 *               sets length 1 there (0x515C1F78), and where it charges at 32
 *               a second it writes the length it wants inverted (0x515C2412)
 * ENOS takes the UEM's interrupt as id 0x400, group 2 bit 15 (0x515B6F54):
 * it runs the handlers of what 0x05 and 0x15 show until they show nothing.
 * After bit 5 it reads the battery's voltage 20 ms on, and again 20 ms
 * after the pulse's (length + 1) / 256 s: so the pulse comes first.
 * [HYP] Pulses start anew when bits 3, 1 and 0 change; of 32 a second
 * only the average matters. Not modelled: the
 * voltage limits, whose levels are not known, and the UEM's own charging
 * of an empty battery while the phone is off. */
#define UEM_INT_A        0x05u
#define UEM_MASK_A       0x06u
#define UEM_CHARGE_CTRL  0x0Du
#define UEM_CHARGE_PULSE 0x0Eu
#define UEM_INT          0x15u
#define UEM_MASK         0x16u
#define UEM_INT_CHARGER  0x0010u
#define UEM_INT_PULSE    0x0020u
#define UEM_INT_POWER    0x0200u
#define CHARGE_SLOW      0x01u
#define CHARGE_OFF       0x02u
#define CHARGE_RUN       0x08u
#define UEM_IRQ_GROUP    2
#define UEM_IRQ_BIT      0x8000u
#define PULSE_TICKS      32768u /* clock32k, one second */

static void grp_update(NgAsic *a, int g);

static void uem_irq(NgAsic *a)
{
    u32 on = (a->sbus_regs[UEM_REG(UEM_INT)] & ~a->sbus_regs[UEM_REG(UEM_MASK)]) |
             (a->sbus_regs[UEM_REG(UEM_INT_A)] & ~a->sbus_regs[UEM_REG(UEM_MASK_A)]);
    u16 was = a->grp_pend[UEM_IRQ_GROUP];
    a->grp_pend[UEM_IRQ_GROUP] = (u16)(on ? was | UEM_IRQ_BIT : was & ~UEM_IRQ_BIT);
    if (a->grp_pend[UEM_IRQ_GROUP] != was) {
        grp_update(a, UEM_IRQ_GROUP);
    }
}

/* The power key goes down [ROM]: ekeyb.dll takes 0x15 bit 9. It masks the
 * bit (0x50419248), clears it, reads the key from 0x1F bit 1 every 47 ms
 * until it is up and unmasks the bit again (0x504196E4), without clearing
 * it a second time: [HYP] so letting go raises nothing. The interrupt was
 * pointed out by Project ITERUM (RazvanG). */
static void power_key_press(NgAsic *a)
{
    a->sbus_regs[UEM_REG(UEM_INT)] |= UEM_INT_POWER;
    uem_irq(a);
}

static int charge_slow(const NgAsic *a)
{
    return (a->sbus_regs[UEM_REG(UEM_CHARGE_CTRL)] & (CHARGE_RUN | CHARGE_OFF | CHARGE_SLOW)) == (CHARGE_RUN | CHARGE_SLOW);
}

/* Ticks into the one-second pulse, and how many of them it is closed. */
static u32 pulse_at(const NgAsic *a) { return (u32)((a->clock32k - a->charge_t0) % PULSE_TICKS); }
static u32 pulse_len(const NgAsic *a)
{
    return (a->sbus_regs[UEM_REG(UEM_CHARGE_PULSE)] & 0xFFu) * (PULSE_TICKS / NG_CHARGE_ON);
}

static void charge_advance(NgAsic *a)
{
    u32 ctrl = a->sbus_regs[UEM_REG(UEM_CHARGE_CTRL)];
    if (a->sense.charger != a->charger) {
        a->charger = a->sense.charger;
        if (a->clock32k) { /* not one that was there at power-on */
            a->sbus_regs[UEM_REG(UEM_INT)] |= UEM_INT_CHARGER;
            uem_irq(a);
        }
    }
    if (charge_slow(a)) {
        u64 n = (a->clock32k - a->charge_t0) / PULSE_TICKS;
        if (n != a->charge_n) {
            a->charge_n = n;
            a->sbus_regs[UEM_REG(UEM_INT)] |= UEM_INT_PULSE;
            uem_irq(a);
        }
        a->sense.charge_switch = pulse_at(a) < pulse_len(a) ? NG_CHARGE_ON : 0;
    } else if ((ctrl & CHARGE_RUN) && !(ctrl & CHARGE_OFF)) {
        a->sense.charge_switch = NG_CHARGE_ON - (int)(a->sbus_regs[UEM_REG(UEM_CHARGE_PULSE)] & 0xFFu);
    } else {
        a->sense.charge_switch = 0;
    }
}

/* Ticks until the slow pulses next do something; 0: they do nothing. */
static u32 charge_next(const NgAsic *a)
{
    u32 at, len;
    if (!a->sense.charger || !charge_slow(a)) {
        return 0;
    }
    at = pulse_at(a);
    len = pulse_len(a);
    return at < len ? len - at : PULSE_TICKS - at;
}

static void charge_write(NgAsic *a, u32 reg, u32 was)
{
    if (reg == UEM_INT || reg == UEM_INT_A) { /* what was written clears */
        a->sbus_regs[UEM_REG(reg)] = was & ~a->sbus_regs[UEM_REG(reg)];
    }
    if (reg == UEM_CHARGE_CTRL &&
        ((was ^ a->sbus_regs[UEM_REG(reg)]) & (CHARGE_RUN | CHARGE_OFF | CHARGE_SLOW))) {
        a->charge_t0 = a->clock32k;
        a->charge_n = 0;
    }
    uem_irq(a);
}

static void update_lines(NgAsic *a);

int ng_asic_zocus_asks(const NgAsic *a)
{
    return (a->sbus_regs[ZOCUS_INT] & ~a->sbus_regs[ZOCUS_MASK] & ZOCUS_INT_DONE) && !a->sbus_fault[ZOCUS_INT >> 5];
}

static void zocus_irq(NgAsic *a)
{
    u32 bit = 1u << (ZOCUS_SOURCE & 31), *level = &a->level[ZOCUS_SOURCE >> 5];
    u32 on = ng_asic_zocus_asks(a) ? bit : 0;
    if ((*level & bit) != on) {
        *level ^= bit;
        update_lines(a);
    }
}

static void zocus_start(NgAsic *a)
{
    a->zocus_t0 = a->clock32k;
    a->zocus_step = 0;
    a->zocus_steps = 0;
    a->zocus_sum = ZOCUS_SUM0;
}

/* The clock32k tick at which the step after the last one ends. */
static u64 zocus_step_end(const NgAsic *a)
{
    return a->zocus_t0 + ((a->zocus_step + 1) * UEM_WATCHDOG_HZ + ZOCUS_STEPS_S - 1) / ZOCUS_STEPS_S;
}

static void zocus_advance(NgAsic *a)
{
    if (!(a->sbus_regs[ZOCUS_CTRL] & ZOCUS_RUN)) {
        return;
    }
    while (a->clock32k >= zocus_step_end(a)) {
        u32 length = a->sbus_regs[ZOCUS_LENGTH] & 0xFFu;
        a->zocus_step++;
        zocus_irq(a); /* a fault can have come or gone */
        a->zocus_sum += 2 * (int)a->sense.zocus_sample - (int)a->sense.zocus_ref;
        if (++a->zocus_steps > length) {
            int sum = a->zocus_sum;
            a->sbus_regs[ZOCUS_RESULT] = (u32)(sum < 0 ? 0 : sum > 0xFFFF ? 0xFFFF
                                                                          : sum);
            a->sbus_regs[ZOCUS_LENGTH] = (a->zocus_steps - 1) << 8 | length;
            a->sbus_regs[ZOCUS_INT] |= ZOCUS_INT_DONE;
            a->zocus_steps = 0;
            a->zocus_sum = ZOCUS_SUM0;
            zocus_irq(a);
        }
    }
}

/* Ticks until the next step ends; 0: none is under way. */
static u32 zocus_next(const NgAsic *a)
{
    u64 end = zocus_step_end(a);
    if (!(a->sbus_regs[ZOCUS_CTRL] & ZOCUS_RUN)) {
        return 0;
    }
    return end > a->clock32k ? (u32)(end - a->clock32k) : 1;
}

static void zocus_write(NgAsic *a, u32 reg, u32 was)
{
    u32 v = a->sbus_regs[reg];
    if (reg == ZOCUS_INT) { /* what was written clears */
        a->sbus_regs[reg] = was & ~v;
    }
    if (reg == ZOCUS_LENGTH) {
        a->sbus_regs[reg] = (was & 0xFF00u) | (v & 0xFFu);
    }
    if (reg == ZOCUS_CTRL && (v & ~was & ZOCUS_RUN)) {
        zocus_start(a);
    }
    zocus_irq(a);
}

static void uem_watchdog_key(NgAsic *a, u16 v)
{
    if (a->uem_wd_step >= UEM_WATCHDOG_KEYS) {
        return;
    }
    if (v == uem_wd_keys[a->uem_wd_step]) {
        a->uem_wd_step++;
    } else {
        a->uem_wd_step = v == uem_wd_keys[0];
    }
}

static void uem_watchdog(NgAsic *a, u32 v, unsigned bits)
{
    u64 end = a->clock32k + (u64)(v & UEM_WATCHDOG_MASK) * UEM_WATCHDOG_UNIT;
    if (bits != UEM_WATCHDOG_8BIT) {
        ng_log(NG_LOG_INFO, "UEM watchdog: a %u-bit frame to 0x12 switches the phone off [DEV]", bits);
        a->power_off = 1;
        return;
    }
    if (!(v & UEM_WATCHDOG_MASK)) {
        ng_log(NG_LOG_INFO, "the phone's software switches the phone off at %08X", (unsigned)a->cpu->pc);
    }
    if (a->uem_wd_step >= UEM_WATCHDOG_KEYS || end < a->uem_wd_end) {
        a->uem_wd_end = end;
    }
}

/* The ASIC's own watchdog at 0x150006. [ROM] ENOS writes 0x28 there every
 * 2.9 s together with the UEM's, and 0xFF before it switches the phone off.
 * [DEV] Without it a NEM-4 whose Symbian had been replaced by other code
 * (device/ngboot) started again 6.4 and 6.7 s after that took over, so 6.7 to
 * 9.3 s after Symbian's last write; with it the phone stayed on. [HYP] The
 * value is a time in units of 0.2 s, 8 s for 0x28, and nothing runs before
 * the first write. */
#define ASIC_WATCHDOG 0x150006u
static void asic_watchdog(NgAsic *a, u32 v)
{
    a->asic_wd_end = a->clock32k + (u64)(v & 0xFFu) * UEM_WATCHDOG_HZ / 5u + 1u;
}

static void asic_watchdog_check(NgAsic *a)
{
    if (a->asic_wd_end && a->clock32k >= a->asic_wd_end) {
        ng_log(NG_LOG_INFO, "ASIC watchdog ran out at %.1f s: the phone restarts", (double)a->clock32k / UEM_WATCHDOG_HZ);
        a->asic_wd_end = 0;
        a->reset_cause = RESET_BY_WATCHDOG;
        a->restart = 1;
    }
}

static void uem_watchdog_check(NgAsic *a)
{
    if (!a->power_off && a->clock32k >= a->uem_wd_end) {
        ng_log(NG_LOG_INFO, "UEM watchdog ran out at %.1f s: the phone switches off [HYP]",
               (double)a->clock32k / UEM_WATCHDOG_HZ);
        a->power_off = 1;
    }
    /* [DOC: NEM-4 service manual] Below 2.8 V the UEM's hardware switches the
     * phone off by itself. [HYP] The reading for that, by ENOS's own
     * conversion (docs/HARDWARE.md, "UEM ADC channels"), and at once. */
    if (!a->power_off && a->sense.adc[NG_ADC_VBAT] <= UEM_VBAT_OFF) {
        ng_log(NG_LOG_INFO, "the battery is below 2.8 V: the UEM switches the phone off [HYP]");
        a->power_off = 1;
    }
}
#define UEM_ADSP_RUN 0x0020u

static void sbus_write_data(NgAsic *a, u16 lo)
{
    u32 was;
    a->sbus_data = lo;
    if (a->sbus_cmd & (SBUS_READ | SBUS_DONE)) {
        return;
    }
    if (sbus_held(a, a->sbus_cmd)) {
        sbus_start(a);
        a->sbus_cmd |= SBUS_DONE;
        return;
    }
    was = a->sbus_regs[sbus_index(a->sbus_cmd)];
    a->sbus_regs[sbus_index(a->sbus_cmd)] = (((u32)a->sbus_data_hi << 16) | lo) & sbus_mask(a);
    sbus_start(a);
    if ((sbus_index(a->sbus_cmd) & 0xFFu) == UEM_ADC_CTRL) {
        a->adc_sel = (u16)a->sbus_regs[sbus_index(a->sbus_cmd)];
        a->adc_vbat = a->adc_vbat_set;
        a->adc_vbat_set = a->sbus_regs[UEM_ADC_SET] == 0;
        a->adc_ready = a->cpu->cycles + (u64)a->cpu_hz / 1000000u * UEM_ADC_US;
    }
    if (sbus_index(a->sbus_cmd) == 0x28u) {
        sim_uem(a, a->sbus_regs[0x28]);
    }
    if (sbus_index(a->sbus_cmd) == UEM_REG(UEM_ADSP)) {
        adsp_power(a);
    }
    switch (sbus_index(a->sbus_cmd)) {
    case UEM_REG(UEM_INT_A):
    case UEM_REG(UEM_MASK_A):
    case UEM_REG(UEM_CHARGE_CTRL):
    case UEM_REG(UEM_INT):
    case UEM_REG(UEM_MASK):
        charge_write(a, sbus_index(a->sbus_cmd) - UEM_REG(0), was);
        break;
    case ZOCUS_INT:
    case ZOCUS_MASK:
    case ZOCUS_CTRL:
    case ZOCUS_LENGTH:
        zocus_write(a, sbus_index(a->sbus_cmd), was);
        break;
    default:
        break;
    }
    if (sbus_index(a->sbus_cmd) == UEM_REG(UEM_WATCHDOG_KEY)) {
        uem_watchdog_key(a, lo);
    }
    if (sbus_index(a->sbus_cmd) == UEM_REG(UEM_WATCHDOG)) {
        uem_watchdog(a, lo, (unsigned)(a->sbus_len & 31u) + 1u);
    }
    if ((sbus_index(a->sbus_cmd) & 0x1E0u) == LPRF_BASE) {
        lprf_write(a, sbus_index(a->sbus_cmd) & 0x1Fu, lo);
    }
    a->sbus_cmd |= SBUS_DONE;
}
#define SYSCLK_HZ       26000000u
#define TIMER_SLOW_HZ   32768u /* timer 5 [DEV] */
#define TIMER_SLOW      5      /* the timer it clocks; the others run at the bus's rate */
#define TIMER_SLOW_READ 5      /* its ticks that a read of its registers takes [DEV] */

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
    { 0x150000, 2, "the reset cause. [ROM] bootstrap 0x2EA0 tests bits 1-3; when any is set it runs the SDRAM pattern test (0x60BC). ENOS's reset routine (0x514C1138) and the Symbian kernel's restart (0x50324240) store a reason byte at 0x0C00428E, write 4 here (ENOS: 8 for its reason 12, a mode change) and loop. After the reset ENOS (0x514C12B4, 0x514C11B8) takes bits 2 and 3 for a restart with that reason, and then keeps the mode asked for in the on-chip RAM, and bit 1 for another cause (its reason 25). [HYP] The bit written stays set through the reset it causes, and power-on clears them all: a phone told over FBUS to change to normal mode comes back in it [DEV], which ENOS only does with bit 2 or 3 set" },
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
    { 0x150038, 2, "[ROM] only read, by ENOS's check before deep sleep (flash 0xADD90, 0xADE98), with +150040: (+40 / 8) - (+38 / 8), 25/32 of a frame counter tick each, is a time left, 0 while group 2 bit 8 (the frame counter's compare) is pending; with 7 or less the phone does not sleep. [HYP] the position and the next event of a counter the DSP or the radio runs; [OPEN] what a phone reads. 0 here, so the phone idles without deep sleep" },
    { 0x150040, 2, "[ROM] see +150038" },
    { 0x15004A, 2, "[ROM] FBUS code (flash 0x1BDEEA) reads it; 0x1BB6A0 writes 0x10" },
    { 0x15004C, 2, "[ROM] FBUS code (flash 0x1BB5CC) writes 0x10" },
    { 0x150046, 2, "[ROM] MBUS bit-rate divisor: hw_mbus_bitrate_set() (flash 0x1B9F20) writes a divisor chosen by the system type (0xA8 for type 1)" },
    { 0x15011A, 2, "[ROM] MBUS code (flash 0x1BA028) writes 0x62, 0x2E or another value by its argument; a phone reads 0x0062 [DEV]" },
    { 0x15002C, 2, "[ROM] SIM driver (flash 0x217A08) writes its argument (8), halved for some clock settings [HYP] the SIM clock divider" },
    { 0x150006, 2, "[ROM] ENOS (flash 0xC1104) writes 0x28 when bit 0 of its argument is set; its power-down path (0xC10B4) writes 0xFF. The ASIC's own watchdog, see asic_watchdog" },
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
    { 0x1204C4, 4, "[ROM] the start register of an eighth DMA channel: before it puts the SDRAM into self-refresh (flash 0xAED10), ENOS checks that eight are off; the Symbian kernel uses seven" },
    { 0x120078, 4, "[ROM] ENOS's sleep set-up (flash 0xAF2F8) writes 3 before it loads the TLBs for the sleep code, then 3 to +120074 (0xAF3EC) [HYP] the clear word of +120074; storage" },
    { 0x14D006, 2, "[ROM] ENOS Hw_sti.c (the trace port at +14D000): 0 at start-up (flash 0x128B4C), or a command's 16-bit argument (0x128D46)" },
    { 0x14F00C, 2, "[DEV] no code found that uses it; an RH-29 reads 0" },
    { 0x14F014, 2, "[DEV] no code found that uses it; an RH-29 reads 0" },
    { 0x14F016, 2, "[DEV] no code found that uses it; an RH-29 reads 0" },
    { 0x14F01E, 2, "[DEV] no code found that uses it; an RH-29 reads 0" },
    { 0x14F002, 2, "[ROM] ENOS's pin table (flash 0x30CDE8): four 2-bit fields" },
    { 0x150066, 2, "[ROM] ENOS Hw_sti.c writes 0x80 or 0x100, as to +15001E" },
    { 0x150068, 2, "[ROM] ENOS Hw_sti.c writes 0x80 or 0x100, as to +15001C" },
    { 0x15010E, 2, "[ROM] ENOS Hw_call_timer.c (flash 0x12F6D6): the system clock's divider, 0 to 16383 (its assertion)" },
    { 0x150120, 2, "[ROM] ENOS Hw_radio.c (flash 0x251E66), the FM radio's driver, writes 0 at start-up" },
    { 0x15022C, 2, "[ROM] ENOS's pin table (flash 0x2E6A90), with +22E, +230 and +232: a further port" },
    { 0x15022E, 2, "[ROM] see +15022C" },
    { 0x150230, 2, "[ROM] see +15022C" },
    { 0x150232, 2, "[ROM] see +15022C" },
    { 0x150580, 2, "[ROM] second FBUS channel (flash 0x1BE034): bytes to send minus one; its queue is never seen busy here [HYP]" },
    { 0x150586, 2, "[ROM] second FBUS channel: a word by its caller (flash 0x1BE05A)" },
    { 0x150588, 2, "[ROM] second FBUS channel (flash 0x1BE088): receive queue pointers, write in bits 4-7 and read in bits 0-3; 0: empty" },
    /* [ROM] The camera interface, by the table camerapdd.pdd of the RH-29 loads
     * it from (V4.60, 0x503EF8FC). +38 turns it on, +30 is its status, +34 its
     * interrupt mask, and +28 and +34 are written with 0x3FF at last. The driver
     * looks for a sensor, finds none and turns it off again. Storage. */
    { 0x121000, 4, "[ROM] camera interface" },
    { 0x121004, 4, "[ROM] camera interface" },
    { 0x121008, 4, "[ROM] camera interface" },
    { 0x12100C, 4, "[ROM] camera interface" },
    { 0x121010, 4, "[ROM] camera interface" },
    { 0x121014, 4, "[ROM] camera interface" },
    { 0x121018, 4, "[ROM] camera interface" },
    { 0x12101C, 4, "[ROM] camera interface" },
    { 0x121020, 4, "[ROM] camera interface" },
    { 0x121024, 4, "[ROM] camera interface" },
    { 0x121028, 4, "[ROM] camera interface" },
    { 0x12102C, 4, "[ROM] camera interface" },
    { 0x121030, 4, "[ROM] camera interface" },
    { 0x121034, 4, "[ROM] camera interface" },
    { 0x121038, 4, "[ROM] camera interface" },
    { 0x12103C, 4, "[ROM] camera interface" },
    { 0x15042C, 2, "[ROM] camerapdd.pdd of the RH-29 (V4.60, 0x503EF0AC) writes 4 as it sets up the pins of a camera the phone does not have" },
    { 0x150B00, 2, "[ROM] ENOS Hw_gprs.c (flash 0x29CBFC), the GPRS cipher: algorithm, start and stop; bit 2 busy, see HARDWARE.md. Storage: no network here ciphers" },
    { 0x150B02, 2, "[ROM] GPRS cipher: input, high half" },
    { 0x150B04, 2, "[ROM] GPRS cipher: input, low half" },
    { 0x150B06, 2, "[ROM] GPRS cipher: direction" },
    { 0x150B08, 2, "[ROM] GPRS cipher: key bytes 0 and 1" },
    { 0x150B0A, 2, "[ROM] GPRS cipher: key bytes 2 and 3" },
    { 0x150B0C, 2, "[ROM] GPRS cipher: key bytes 4 and 5" },
    { 0x150B0E, 2, "[ROM] GPRS cipher: key bytes 6 and 7" },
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

/* CPU cycles per tick of the peripheral bus and of timers 0-4 [DEV]: a
 * phone's timer 0 against timer 5 ran at the CPU's clock / (bits 15-19 of
 * the clock control register + 1), with the CPU at 78 to 156 MHz and
 * dividers of 3 to 6 (docs/HARDWARE.md, "The CPU's clock"). At stock speed
 * that is 104 / 4 = 26 MHz. */
static u32 bus_div(const NgAsic *a) { return ((a->clock >> 15) & 0x1Fu) + 1u; }

/* The CPU's clock or the bus's divider changed. Time up to now has been
 * accounted for at the old rate. */
static void clocks_changed(NgAsic *a, u32 hz)
{
    int i;
    a->frame_frac = rescale_phase(a->frame_frac, a->cpu_hz, hz);
    for (i = 0; i < NG_TIMERS; i++) {
        a->timer[i].frac %= bus_div(a);
    }
    a->cpu_hz = hz;
    arm_set_clock(a->cpu, bus_div(a));
}

/* How long the CPU's DPLL takes to lock [DEV: clock.txt, lock_*]: 11 us for
 * 26 MHz x 4, 20 to 28 us for Pulse's values, which divide by 3 or 4.
 * Worked out from the timer ticks missing after a write, if the CPU runs at
 * 26 MHz meanwhile [HYP]. */
#define DPLL_LOCK_US     11u
#define DPLL_LOCK_DIV_US 24u

/* Another CPU clock than the firmware's (ng_asic_set_cpu_clock), set the way
 * Pulse does it on a phone (docs/PULSE.md): registers a phone has, with values
 * it can take. Where the firmware writes its DPLL value for 104 MHz, the other
 * one goes in; its divider of 4 for the bus becomes the smallest that keeps the
 * bus at 26 MHz or below; and what it writes to timer 0, the kernel's tick, is
 * scaled by what the bus is off. The firmware reads back what is in the
 * registers. At a multiple of 26 MHz every timer runs as usual; at others
 * timers 1 to 4 run slow. Not faster, as Pulse has them at some speeds: with
 * the bus at 27.3 or 28 MHz the firmware restarted over and over while it
 * booted [run]; Pulse sets its speeds later. A program that sets another clock
 * itself, as Pulse does, gets that. */
#define DPLL_FIELDS 0x3FF0u
#define DPLL_STOCK  0x2210u
#define DPLL_BASE_V 0x2010u /* on */
#define CLK_DIV     0x000F8000u
#define CLK_DIV_4   0x00018000u

static u32 dpll_gives(u32 v) { return (u32)((u64)SYSCLK_HZ * ((v >> 7) & 0x1Fu) / (((v >> 5) & 3u) + 1u)); }

u32 ng_cpu_dpll(double mhz, u32 *hz)
{
    u32 m, d, best = 0;
    double off = 1e9;
    if (!(mhz >= NG_CPU_MHZ_MIN && mhz <= NG_CPU_MHZ_MAX)) {
        return 0;
    }
    /* of equal ones the largest divider, as Pulse has them */
    for (d = 4; d >= 1; d--) {
        for (m = 2; m <= 31; m++) {
            double e = 26.0 * m / d - mhz;
            e = e < 0 ? -e : e;
            if (e < off - 1e-6) {
                off = e;
                best = DPLL_BASE_V | m << 7 | (d - 1u) << 5;
            }
        }
    }
    *hz = dpll_gives(best);
    return *hz == dpll_gives(DPLL_STOCK) ? DPLL_STOCK : best;
}

void ng_asic_set_cpu_clock(NgAsic *a, u32 dpll) { a->cpu_dpll = dpll == DPLL_STOCK ? 0 : dpll; }

/* It is in effect: not before the firmware set its clock, nor when a program
 * set its own. */
static int own_clock(const NgAsic *a)
{
    return a->cpu_dpll && (a->dpll[DPLL_CPU] & DPLL_FIELDS) == (a->cpu_dpll & DPLL_FIELDS);
}

static u32 own_div(const NgAsic *a)
{
    return (dpll_gives(a->cpu_dpll) + SYSCLK_HZ - 1u) / SYSCLK_HZ;
}

/* The bus's divider, if it is the firmware's. */
static void own_clock_div(NgAsic *a)
{
    if (own_clock(a) && (a->clock & CLK_DIV) == CLK_DIV_4) {
        a->clock = (a->clock & ~CLK_DIV) | (own_div(a) - 1u) << 15;
    }
}

/* What goes into timer 0 for a value written to it. */
static u32 own_tick(const NgAsic *a, u32 v)
{
    if (!own_clock(a)) {
        return v;
    }
    return (u32)(((u64)v * dpll_gives(a->cpu_dpll) + (u64)SYSCLK_HZ * own_div(a) / 2u) / ((u64)SYSCLK_HZ * own_div(a)));
}

static void dpll_write(NgAsic *a, int n, u32 v)
{
    if (n == DPLL_CPU && a->cpu_dpll && (v & DPLL_FIELDS) == (DPLL_STOCK & DPLL_FIELDS)) {
        v = (v & ~DPLL_FIELDS) | (a->cpu_dpll & DPLL_FIELDS);
    }
    u32 mult = (v >> 7) & 0x1F, div = ((v >> 5) & 3) + 1;
    int on = (v & 0x10) && mult >= 2;
    v &= 0xFFFFu;
    if (n != DPLL_CPU) {
        a->dpll[n] = on ? v | 1u : v & ~1u; /* [HYP] at once */
        return;
    }
    ng_asic_advance(a, a->cpu->cycles);
    ng_tone_run(&a->tone, a->cpu->cycles, a->cpu_hz);
    a->dpll[n] = v & ~1u; /* bypass */
    a->dpll_lock_at = 0;
    own_clock_div(a);
    clocks_changed(a, SYSCLK_HZ);
    if (on) {
        a->dpll_hz = (u32)((u64)SYSCLK_HZ * mult / div);
        a->dpll_lock_at = a->cpu->cycles + (u64)(div > 1u ? DPLL_LOCK_DIV_US : DPLL_LOCK_US) * (SYSCLK_HZ / 1000000u);
    }
}

static void dpll_locked(NgAsic *a)
{
    a->dpll_lock_at = 0;
    a->dpll[DPLL_CPU] |= 1u;
    ng_tone_run(&a->tone, a->now, a->cpu_hz);
    clocks_changed(a, a->dpll_hz);
}

static void clk_request(NgAsic *a, u32 v);

void ng_asic_boot_state(NgAsic *a)
{
    /* [ROM] the bootstrap's steps (docs/HARDWARE.md, "Bootstrap sequence") */
    clk_request(a, 0x0Cu);
    dpll_write(a, DPLL_CPU, DPLL_STOCK);
    clk_request(a, 0x03u);
    a->uem_wd_step = UEM_WATCHDOG_KEYS;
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
 * idle loop's passes). ENOS's idle loop (flash 0xAF5C8) polls +14 of every
 * bank, with interrupts masked when the phone may not sleep, leaves on the
 * first source and then expects the interrupt to be taken [ROM]. So the
 * read acknowledges nothing: a read that did lost the kernel's ticks and
 * the ends of DMA transfers there [run]. A timer's source goes when its +08
 * is written, as its handler does first thing [HYP], a DMA channel's when
 * the channel starts again [DEV], one held by an interrupt group when the
 * group's handler clears it. */
static u32 intc_first(const NgAsic *a, int b, u32 enable)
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
 * copies the DSP's code and writes 500 to +14B004; the DSP starts when
 * Hw_mdi.c sets bit 0 of +150002, once.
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
 *
 * A call's sound [run with the phone]: bytes 14-15 of the same frame are
 * 00 03 from the moment a call is answered, either way, until it ends;
 * 00 22, 00 20 and 00 02 come with ring and key tones and in between.
 * [HYP] bits 0 and 1 open speech in the two directions. There is no speech
 * coding here: in its place the stand-in plays two short tones every two
 * seconds, at the volume set, as the other side of an answered call. What
 * the phone's side says goes nowhere.
 */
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
#define PN_RES_CELL_DATA   0xFDu /* its uplink packet data blocks */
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
    if (a->cdsp) {
        return (u16)ng_cdsp_mdi_read(a->cdsp, off, 2);
    }
    return (u16)(a->mdi[off] | (a->mdi[off + 1] << 8));
}

static void mdi_put(NgAsic *a, u32 off, u16 v)
{
    if (a->cdsp) {
        ng_cdsp_mdi_write(a->cdsp, off, v, 2);
        return;
    }
    a->mdi[off] = (u8)v;
    a->mdi[off + 1] = (u8)(v >> 8);
}

static void dsp_record(NgAsic *a, int way, const u8 *msg, u32 n)
{
    if (a->pn_log) {
        ng_pnlog_add(a->pn_log, way, a->cpu->cycles, a->clock32k, msg, n);
    }
}

/* Puts a PhoNet frame (bytes, even count) in the DSP-to-MCU ring and
 * raises the MCU's interrupt. */
static void dsp_put(NgAsic *a, const u8 *msg, u32 len, int way)
{
    u32 w = mdi_get(a, MDI_D2M_WRITE), i;
    dsp_record(a, way, msg, NG_PN_HEAD + (u32)(msg[4] << 8 | msg[5]));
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
    a->cdsp_seen = (u16)w; /* recorded here already */
    grp_raise(a, 2, MDI_D2M_BIT);
}

static void dsp_send(NgAsic *a, const u8 *msg, u32 len) { dsp_put(a, msg, len, NG_PN_TO_PHONE); }

/* Free words in the DSP-to-MCU ring (one is kept empty). */
static u32 dsp_room(const NgAsic *a)
{
    u32 w = mdi_get(a, MDI_D2M_WRITE), r = mdi_get(a, MDI_D2M_READ);
    if (w >= MDI_RING_WORDS || r >= MDI_RING_WORDS) {
        return 0;
    }
    return (r + MDI_RING_WORDS - w - 1u) % MDI_RING_WORDS;
}

int ng_asic_dsp_inject(NgAsic *a, const u8 *frame, u32 n, char *err, int errlen)
{
    u8 m[NG_PN_BYTES] = { 0 };
    const char *why = NULL;
    if (n < NG_PN_HEAD || n > sizeof m) {
        why = "a message has a header of 6 bytes and 256 bytes at most";
    } else if ((u32)(frame[4] << 8 | frame[5]) != n - NG_PN_HEAD) {
        why = "the length in bytes 4 and 5 is not that of what follows the header";
    } else if (!a->dsp_m2d_msgs) { /* its first answers the registration */
        why = "the phone does not listen to its radio side yet";
    } else if (dsp_room(a) < (n + 1u) / 2u) {
        why = "the phone has not taken the messages before this one";
    }
    if (why) {
        snprintf(err, (size_t)errlen, "%s", why);
        return 0;
    }
    memcpy(m, frame, n);
    dsp_put(a, m, (n + 1u) & ~1u, NG_PN_PUT_IN);
    return 1;
}

/* NgCellSend: an F0 message from the DSP, dropped when ENOS has left no
 * room for it, as a DSP would have to. */
static void cell_send(void *ctx, u8 obj, u8 id, const u8 *pl, u32 n)
{
    NgAsic *a = (NgAsic *)ctx;
    u8 m[10 + NG_CELL_SEND_MAX] = { 0x12, 0x00, PN_DEV_DSP, PN_RES_CELL, 0, 0, 0, 0x01, 0x00, 0 };
    u32 len = 4u + n;
    if (n > sizeof m - 10u) {
        return;
    }
    m[4] = (u8)(len >> 8);
    m[5] = (u8)len;
    m[6] = obj;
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
    u8 id;
    if (n < 10) {
        return;
    }
    id = b[9];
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

/* The other side's sample n: 600 Hz and 800 Hz, 150 ms each, every 2 s. */
static s16 talk_sample(u32 n)
{
    u32 at = n % (2u * DS_HZ), part = DS_HZ * 3u / 20u, hz = at < part ? 600u : 800u;
    s32 x, y;
    if (at >= 2u * part) {
        return 0;
    }
    x = (s32)(at * hz % DS_HZ * 0x8000u / DS_HZ); /* a turn is 8000h: a sine out of two parabolas */
    y = (x & 0x3FFF) * (0x4000 - (x & 0x3FFF)) >> 13;
    return (s16)(x & 0x4000 ? -2 * y : 2 * y);
}

/* The sound of a call: keeps half a second of it queued. */
static void talk_advance(NgAsic *a, u64 now)
{
    int on = a->speech && a->cell.dedicated == 2u && a->cell.call == NG_CALL_ACTIVE && !a->pcm_run;
    if (on != a->talking) {
        ng_tone_run(&a->tone, now, a->cpu_hz);
        a->talking = (u8)on;
        a->talk_n = 0;
        if (!a->pcm_run) {
            a->tone.pcm_n = 0;
        }
    }
    if (!on) {
        return;
    }
    ng_tone_run(&a->tone, now, a->cpu_hz);
    while (ng_tone_stream_level(&a->tone) < DS_HZ / 2u) {
        s16 v = a->pcm_cut == DS_MUTE ? 0 : (s16)((talk_sample(a->talk_n) * ds_gain[a->pcm_cut]) >> 15);
        ng_tone_stream(&a->tone, &v, 1, DS_HZ);
        a->talk_n++;
    }
}

/* Logs a frame between ENOS and the DSP. */
static void dsp_log(int way, const u8 *b, u32 n, u32 len)
{
    static const char d[] = "0123456789ABCDEF";
    char hex[3 * 256 + 1];
    u32 i;
    if (!ng_log_enabled(NG_LOG_DEBUG)) {
        return;
    }
    for (i = 0; i < n; i++) {
        hex[3 * i] = d[b[i] >> 4];
        hex[3 * i + 1] = d[b[i] & 15];
        hex[3 * i + 2] = ' ';
    }
    hex[n ? 3 * n - 1 : 0] = 0;
    ng_log(NG_LOG_DEBUG, "dsp: %s (%u bytes): %s", way == NG_PN_TO_PHONE ? "to MCU" : "from MCU", (unsigned)(len + 6), hex);
}

/* Records the frames that have come into one of the rings of the real DSP,
 * from the word r on up to w. */
static void dsp_watch(NgAsic *a, u32 ring, u32 r, u32 w, int way)
{
    if (w >= MDI_RING_WORDS || r >= MDI_RING_WORDS) {
        return;
    }
    while (r != w) {
        u8 b[NG_PN_BYTES];
        u32 n = 0, len = 0, words = 3, i, avail = (w + MDI_RING_WORDS - r) % MDI_RING_WORDS;
        for (i = 0; i < words && i < avail; i++) {
            u16 v = mdi_get(a, ring + 2 * ((r + i) % MDI_RING_WORDS));
            if (n + 1u < sizeof b) {
                b[n++] = (u8)(v >> 8);
                b[n++] = (u8)v;
            }
            if (i == 2) {
                len = (u32)(b[4] << 8 | b[5]);
                words = 3 + (len + 1) / 2;
            }
        }
        if (i < 3) {
            return;
        }
        dsp_log(way, b, n, len);
        a->dsp_m2d_msgs += way == NG_PN_FROM_PHONE;
        dsp_record(a, way, b, n < NG_PN_HEAD + len ? n : NG_PN_HEAD + len);
        r = (r + i) % MDI_RING_WORDS;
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
        u8 b[256];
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
        dsp_log(NG_PN_FROM_PHONE, b, n, len);
        dsp_record(a, NG_PN_FROM_PHONE, b, n < NG_PN_HEAD + len ? n : NG_PN_HEAD + len);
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
            a->speech = n >= 16 && (b[15] & 3) == 3;
        }
        if (n >= 10 && b[3] == PN_RES_DEVSOUND) {
            ds_take(a, b, n);
        }
        if (n >= 10 && b[3] == PN_RES_CELL && len >= 4) {
            u32 pn = len - 4u < n - 10u ? len - 4u : n - 10u;
            ng_cell_command(&a->cell, a->cpu->cycles, a->cpu_hz, b[9], b + 10, pn, cell_send, a);
        }
        if (n >= 10 && b[3] == PN_RES_CELL_DATA && len >= 4) {
            u32 pn = len - 4u < n - 10u ? len - 4u : n - 10u;
            ng_cell_data(&a->cell, a->cpu->cycles, a->cpu_hz, b[9], b + 10, pn, cell_send, a);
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
    a->pcm_open = a->pcm_run = a->pcm_asked = a->speech = a->talking = 0;
    a->tone.pcm_n = 0;
    ng_cell_start(&a->cell, a->cpu->cycles, a->cpu_hz);
}

static void dsp_advance(NgAsic *a, u64 now)
{
    if (a->cdsp_real) {
        return;
    }
    if (a->dsp_hello_at && now >= a->dsp_hello_at && (a->grp_en[2] & MDI_D2M_BIT)) {
        static const u8 hello[8] = {
            0x00, 0x00, PN_DEV_DSP, PN_RES_ROUTER, 0x00, 0x02, PN_REGISTER_REQ, 0x00
        };
        a->dsp_hello_at = 0;
        ng_log(NG_LOG_INFO, "dsp: registers as PhoNet device %02X (stand-in)", PN_DEV_DSP);
        dsp_send(a, hello, sizeof hello);
    }
    /* Taking a message can read memory for the phone (the samples of
       DS_DATA). An address there that is a register's brings the ASIC up to
       date and comes back here with the message not yet marked as taken. */
    if (!a->dsp_taking && mdi_get(a, MDI_M2D_WRITE) != mdi_get(a, MDI_M2D_READ)) {
        a->dsp_taking = 1;
        dsp_take(a);
        a->dsp_taking = 0;
    }
    ds_advance(a, now);
    talk_advance(a, now);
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

/* Logs a PhoNet frame. */
static void pn_log(const char *who, const char *what, const u8 *f, u32 n)
{
    static const char d[] = "0123456789ABCDEF";
    char hex[3 * 64 + 4];
    u32 i, m = n < 64 ? n : 64;
    if (!ng_log_enabled(NG_LOG_DEBUG)) {
        return;
    }
    for (i = 0; i < m; i++) {
        hex[3 * i] = d[f[i] >> 4];
        hex[3 * i + 1] = d[f[i] & 15];
        hex[3 * i + 2] = ' ';
    }
    hex[m ? 3 * m - 1 : 0] = 0;
    ng_log(NG_LOG_DEBUG, "%s: %s (%u bytes): %s%s", who, what, (unsigned)n, hex, n > m ? " ..." : "");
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
    pn_log("adsp", "to the phone", a->adsp_out + start, a->adsp_out_len - start);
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
    pn_log("adsp", "from the phone", f, n);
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
    a->adsp_sent++;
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
        pn_log("adsp", "from the audio DSP", a->adsp_dsp_in, a->adsp_dsp_in_len);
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
        a->adsp_got++;
        grp_raise(a, 1, UART_RX_EVENT);
        a->adsp_byte_at += (u64)a->cpu_hz / 1000000u * UART_BYTE_NS / 1000u;
        if (a->adsp_out_pos == a->adsp_out_len) {
            a->adsp_byte_at = 0;
        }
    }
}

/* --- FBUS service port -------------------------------------------------
 *
 * The serial port on the system connector, channel 1 of the block at
 * +150500 (channel 2 is the audio DSP's, above) [ROM: ENOS Hw_fbus.c, flash
 * 0x1BA200-0x1BB900]:
 *     +00  write: a half word to send, bits 8-15 first (the driver swaps
 *          the bytes of each half word it reads from its ring).
 *     +02  read: the last byte received, in bits 8-15.
 *     +04  read: status. Bits 4 and 5 receive errors, bit 8 (and 7) the
 *          transmitter is free: the driver's transmit handler asserts bit 8
 *          and its sleep waits for bits 6-8.
 *     +08  write: divisor. ENOS's tables (flash 0x2E64F0, 0x2E651C; one
 *          for each system type in +150002) fit rate = clock / (bits 0-12
 *          + bits 13-15 / 8), with a clock of 1.625, 2.43, 2.1 or
 *          2.4 MHz for types 0x40, 0x20, 0x10 and 8: an eighth of 13,
 *          19.44, 16.8 and 19.2 MHz, within 1 % for all rates.
 *          [DEV] At the kernel's entry a phone sends at 77 to 80 kbaud with
 *          the 19.44 MHz table's 115200 divisor (FLASHING.md 12.5): that
 *          is its 13 MHz (77.0 kbaud), so the port's clock is still 13 MHz
 *          there. What switches it is [OPEN]; here it always has the
 *          table's clock.
 *     +4A / +4C (at +150000)  the driver writes 0x10 to +4C before it
 *          sleeps and to +4A when it is woken or starts to send. [HYP]
 *          +4C arms the wake-up interrupt, +4A disarms it.
 *     Group 1 (+1500BA) bit 0: a byte was received; bit 1: the half word has
 *     been sent (the handler, 0x515BA225, writes the next one); bit 2: the
 *     line woke the sleeping port (0x515BA8B1).
 * A phone starts with 55 55, the power-up frame and its mode, and then
 * sends nothing on its own [DEV, FLASHING.md 12.9]. The frames are the
 * audio DSP's with media 0x1E. */
#define FBUS_TX_DATA    0x00u
#define FBUS_RX_DATA    0x02u
#define FBUS_DIVISOR    0x08u
#define FBUS_WAKE_OFF   0x15004Au
#define FBUS_WAKE_ON    0x15004Cu
#define FBUS_WAKE_BIT   0x0010u
#define FBUS_TX_FREE    0x0100u /* status */
#define FBUS_RX_EVENT   0x0001u /* group 1 */
#define FBUS_TX_EVENT   0x0002u
#define FBUS_WAKE_EVENT 0x0004u
#define PN_MEDIA_FBUS   0x1Eu

/* CPU cycles for n bytes (10 bits each) on the FBUS line. */
static u64 fbus_time(const NgAsic *a, u32 n)
{
    u32 div = a->fbus[FBUS_DIVISOR >> 1];
    u32 type = a->clkmode;
    u32 hz = (type & 0x40u) ? 1625000u : (type & 0x20u) ? 2430000u
                                     : (type & 0x10u)   ? 2100000u
                                     : (type & 8u)      ? 2400000u
                                                        : 1625000u;
    u32 eighths = ((div & 0x1FFFu) << 3) | (div >> 13);
    u64 t = (u64)a->cpu_hz * 10u * n * eighths / ((u64)hz * 8u);
    return t ? t : 1u;
}

/* Collects the frames on the line for the log; way 0 from the phone, 1 to it. */
static void fbus_watch(NgAsic *a, int way, u8 c)
{
    u8 *f = a->fbus_frame[way];
    u32 n = a->fbus_frame_len[way], need;
    if (!n && c != PN_MEDIA_FBUS) {
        return;
    }
    f[n++] = c;
    if (n >= 6) {
        need = (u32)((f[4] << 8) | f[5]);
        need = 6u + need + (need & 1u) + 2u;
        if (n >= need || n == sizeof a->fbus_frame[way]) {
            pn_log("fbus", way ? "to the phone" : "from the phone", f, n);
            n = 0;
        }
    }
    a->fbus_frame_len[way] = (u16)n;
}

static void fbus_send(NgAsic *a, u16 v)
{
    int i;
    for (i = 8; i >= 0; i -= 8) {
        u8 c = (u8)(v >> i);
        fbus_watch(a, 0, c);
        if (a->fbus_out) {
            a->fbus_out(a->fbus_out_ctx, c);
        }
    }
    a->fbus_tx_at = a->cpu->cycles + fbus_time(a, 2);
}

/* The next byte's start bit is on the line at cycle t. */
static void fbus_rx_start(NgAsic *a, u64 t)
{
    a->fbus_rx_at = t + fbus_time(a, 1);
    if (a->fbus_wake) {
        grp_raise(a, 1, FBUS_WAKE_EVENT);
    }
}

u32 ng_asic_fbus_put(NgAsic *a, const u8 *p, u32 n)
{
    u32 i;
    for (i = 0; i < n && a->fbus_in_n < NG_FBUS_QUEUE; i++) {
        a->fbus_in[(a->fbus_in_pos + a->fbus_in_n++) % NG_FBUS_QUEUE] = p[i];
    }
    if (i && !a->fbus_rx_at) {
        fbus_rx_start(a, a->cpu->cycles);
    }
    return i;
}

static void fbus_advance(NgAsic *a, u64 now)
{
    if (a->fbus_tx_at && now >= a->fbus_tx_at) {
        a->fbus_tx_at = 0;
        grp_raise(a, 1, FBUS_TX_EVENT);
    }
    /* one byte a call: the phone's handler must take it before the next */
    if (a->fbus_rx_at && now >= a->fbus_rx_at) {
        a->fbus_rx_at = 0;
        a->fbus_rx = a->fbus_in[a->fbus_in_pos];
        a->fbus_in_pos = (u16)((a->fbus_in_pos + 1u) % NG_FBUS_QUEUE);
        a->fbus_in_n--;
        fbus_watch(a, 1, a->fbus_rx);
        grp_raise(a, 1, FBUS_RX_EVENT);
        if (a->fbus_in_n) {
            fbus_rx_start(a, now);
        }
    }
}

/* --- Bluetooth module (btmod.c) ---------------------------------------- */

static void lprf_irq(void *ctx)
{
    grp_raise((NgAsic *)ctx, LPRF_IRQ_GROUP, LPRF_IRQ_BIT);
}

static u16 lprf_read(NgAsic *a, u32 reg)
{
    a->bt.hz = a->cpu_hz;
    return ng_bt_read(&a->bt, reg, a->cpu->cycles);
}

static void lprf_write(NgAsic *a, u32 reg, u16 v)
{
    a->bt.hz = a->cpu_hz;
    ng_bt_write(&a->bt, reg, v, a->cpu->cycles);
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
#define SIM_CHAR_CLKS  (12u * 372u)
#define SIM_RX_BLOCK   16
#define UEM_SIM_CTRL   0x28u
#define UEM_SIM_CMD    0xC0u /* [HYP] bits 7-6 pick what the rest means */
#define UEM_SIM_PINS   0x40u /* [HYP] the card pins: */
#define UEM_SIM_ON     0x43u /* [HYP] clock (bit 1), reset released (bit 0) */

static u64 sim_char_cycles(const NgAsic *a)
{
    return (u64)a->cpu_hz * SIM_CHAR_CLKS / NG_SIM_CLK_HZ;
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
        /* The CPU's slice was measured before this event existed: end it,
           or the byte moves late, together with the card's answer, and the
           driver loses count of what it has received. */
        if (!a->cpu->stop) {
            a->cpu->stop = ARM_STOP_BUDGET;
        }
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
    a->sim_pins = (u8)(v & (NG_SIM_PIN_RESET | NG_SIM_PIN_CLOCK));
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
    a->sim_mute = a->sim_open;
    if (a->sim_mute) {
        return; /* no answer to reset */
    }
    a->sim_out_n = ng_simcard_reset(&a->sim, a->sim_out);
    ng_log(NG_LOG_DEBUG, "sim: card powered, sends its ATR");
    sim_schedule(a, a->cpu->cycles);
}

void ng_asic_sim_contact(NgAsic *a, int closed)
{
    a->sim_open = !closed;
    if (!closed) {
        a->sim_mute = 1;
        a->sim_out_n = a->sim_out_pos = 0;
    }
}

static void sim_advance(NgAsic *a, u64 now)
{
    while (a->sim_next_at && now >= a->sim_next_at) {
        u64 at = a->sim_next_at;
        a->sim_next_at = 0;
        a->sim_bytes++;
        if (a->sim_tx_n) { /* a byte to the card */
            u8 b = a->sim_tx[0];
            memmove(a->sim_tx, a->sim_tx + 1, (size_t)--a->sim_tx_n);
            if (a->sim_out_pos) {
                a->sim_out_n -= a->sim_out_pos;
                memmove(a->sim_out, a->sim_out + a->sim_out_pos, (size_t)a->sim_out_n);
                a->sim_out_pos = 0;
            }
            /* [HYP] A card that still has that much to say does not hear
               the phone: both use the one line. */
            if (!a->sim_mute && a->sim_out_n + NG_SIM_MAX_OUT <= (int)sizeof a->sim_out) {
                a->sim_out_n += ng_simcard_byte(&a->sim, b, a->sim_out + a->sim_out_n);
            }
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
 * 406250 [DEV].
 * [DEV] ngbench programmed the kernel's timers 1, 2 and 4 and a spare
 * one (timer 3) with interrupts off: in modes 1 and 2 they count at 26 MHz
 * (the peripheral bus's clock, bus_div) / (prescaler + 1) (prescalers 0, 1, 2, 3, 7 and 15 against timer 0, to
 * the tick); mode 0 holds the counter. Mode 1 counts down through 0 and
 * on below it; mode 2 shows 0 for a tick and then loads the reload value,
 * a period of reload + 1 ticks (from 995 with reload 500, 2055 ticks
 * later it read 443, and 2087 after that 360). Both set served (+08) on
 * expiry by themselves, with interrupts off. Timer 5 counts at 32768 Hz
 * in mode 1 [DEV]: [HYP] it alone has a 32 kHz input. The expiry, its
 * interrupt and served come with the underflow, the tick after 0: the
 * kernel's event timer (timer 1) expects the counter to have passed 0
 * when its interrupt comes, and its start-up waits never end when the
 * interrupt comes at 0 [run]. With reload 0 a mode-2 timer underflows
 * again on every tick: [HYP] its interrupt stays pending, and the kernel's
 * software interrupt (timer 4 in mode 2 with counter 1, ekern 0x50322968)
 * disables the source in its handler (0x50322860). */
static int timer_runs(const NgTimer *t) { return t->mode == 1 || t->mode == 2; }

/* The CPU cycles from a->now that a read of timer 5 takes. */
static int slow_read_cycles(const NgAsic *a)
{
    u64 need = (u64)TIMER_SLOW_READ * a->cpu_hz - a->frame_frac, first = 0;
    u32 hz = a->cpu_hz;
    if (a->dpll_lock_at && (a->dpll_lock_at - a->now) * TIMER_SLOW_HZ < need) {
        first = a->dpll_lock_at - a->now; /* the clock changes during it */
        need = rescale_phase(need - first * TIMER_SLOW_HZ, hz, a->dpll_hz);
    }
    return (int)(first + need / TIMER_SLOW_HZ);
}

/* A timer's served flag, and its interrupt source, which follows it. */
static void timer_serve(NgAsic *a, int n, int on)
{
    a->timer[n].served = on ? 1u : 0u;
    ng_asic_set_source(a, n, on);
}

static void timer_expire(NgAsic *a, int n) { timer_serve(a, n, 1); }

static void advance(NgAsic *a, u64 now)
{
    u64 d = now > a->now ? now - a->now : 0, slow;
    int n;
    a->now = now;
    dsp_advance(a, now);
    adsp_advance(a, now);
    fbus_advance(a, now);
    a->bt.hz = a->cpu_hz;
    ng_bt_advance(&a->bt, now);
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
        slow = ticks;
        uem_watchdog_check(a);
        asic_watchdog_check(a);
        charge_advance(a);
        zocus_advance(a);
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
        u64 ticks = slow;
        if (!timer_runs(t)) {
            continue;
        }
        if (n != TIMER_SLOW) {
            t->frac += d;
            ticks = t->frac / bus_div(a);
            t->frac %= bus_div(a);
        }
        if (t->prescaler) {
            u64 per = (u64)t->prescaler + 1u;
            ticks += t->pre_left;
            t->pre_left = (u32)(ticks % per);
            ticks /= per;
        }
        if (t->mode == 1) {
            u32 old = t->counter;
            t->counter -= (u32)ticks;
            if ((s32)old >= 0 && ticks > (u64)old) {
                timer_expire(a, n);
            }
            continue;
        }
        while (ticks) {
            if (!t->counter) {
                /* the underflow: reload, and the expiry */
                t->counter = t->reload;
                ticks--;
                timer_expire(a, n);
                if (!t->reload) {
                    break; /* again every tick: once is as good */
                }
                continue;
            }
            if (ticks <= t->counter) {
                t->counter -= (u32)ticks;
                break;
            }
            ticks -= t->counter;
            t->counter = 0;
        }
    }
}

void ng_asic_advance(NgAsic *a, u64 now)
{
    if (a->dpll_lock_at && now >= a->dpll_lock_at) {
        advance(a, a->dpll_lock_at); /* up to it at the old rate */
        dpll_locked(a);
    }
    advance(a, now);
}

u64 ng_asic_next_event(const NgAsic *a)
{
    u64 best = a->dpll_lock_at ? a->dpll_lock_at : ~(u64)0;
    int n;
    for (n = 0; n < NG_TIMERS; n++) {
        const NgTimer *t = &a->timer[n];
        u64 need, at;
        u64 left;
        if (t->mode == 1 && (s32)t->counter >= 0) {
            left = t->counter + 1u;
        } else if (t->mode == 2 && (t->counter || t->reload)) {
            left = (u64)t->counter + 1u;
        } else {
            continue; /* reload 0: expiring every tick, already pending */
        }
        /* input ticks, after what the prescaler has counted already */
        left = left * (t->prescaler + 1u) - t->pre_left;
        if (n == TIMER_SLOW) {
            if (left > (u64)1 << 36) {
                left = (u64)1 << 36; /* more overflows; an early look does no harm */
            }
            need = left * a->cpu_hz; /* in tick*cpu_hz units */
            need = need > a->frame_frac ? need - a->frame_frac : 0;
            at = a->now + (need + TIMER_SLOW_HZ - 1) / TIMER_SLOW_HZ;
        } else {
            at = a->now + left * bus_div(a) - t->frac;
        }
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
    {
        u32 ticks = charge_next(a), sensor = zocus_next(a);
        ticks = !ticks || (sensor && sensor < ticks) ? sensor : ticks;
        if (ticks) {
            u64 need = (u64)ticks * a->cpu_hz, at;
            need = need > a->frame_frac ? need - a->frame_frac : 0;
            at = a->now + (need + TIMER_SLOW_HZ - 1) / TIMER_SLOW_HZ;
            if (at < best) {
                best = at;
            }
        }
    }
    if (a->dsp_hello_at && (a->grp_en[2] & MDI_D2M_BIT) && a->dsp_hello_at < best) {
        best = a->dsp_hello_at > a->now ? a->dsp_hello_at : a->now;
    }
    if (!a->cdsp_real && (a->grp_en[2] & MDI_D2M_BIT)) {
        u64 at = ng_cell_next(&a->cell);
        if (at < best) {
            best = at > a->now ? at : a->now;
        }
    }
    if (a->adsp_boot_at && a->adsp_boot_at < best) {
        best = a->adsp_boot_at;
    }
    if (ng_bt_next_event(&a->bt) < best) {
        best = ng_bt_next_event(&a->bt);
    }
    if (a->adsp_byte_at && a->adsp_byte_at < best) {
        best = a->adsp_byte_at;
    }
    if (a->uart_tx_done_at && a->uart_tx_done_at < best) {
        best = a->uart_tx_done_at;
    }
    if (a->fbus_tx_at && a->fbus_tx_at < best) {
        best = a->fbus_tx_at;
    }
    if (a->fbus_rx_at && a->fbus_rx_at < best) {
        best = a->fbus_rx_at;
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

int ng_asic_gpio(const NgAsic *a, int bit) { return (int)((gpio_levels(a) >> bit) & 1u); }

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
 * The column and page commands take four parameter bytes, three in a word
 * (12 bits in each half, as pixels are), so two words. [DEV] Without the
 * second a NEM-4's panel took no picture. Its lines are connected to the
 * interface by three pin functions, which lcd.ldd sets for each picture and
 * takes away after it; [DEV] without them it took nothing either. Whole-screen pictures send columns 0x0B100002 and pages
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

/* The RH-29's panel [ROM: lcd.ldd of V4.60, 0x50401F28-0x50402520, and the
 * kernel's own start-up code from 0x50344DAC]. It takes the commands that
 * later became MIPI's display command set: 0x11 sleep out, 0x29 display on,
 * 0x2A and 0x2B columns and pages as big-endian first and last, 0x2C write
 * memory, 0x36 scan directions, 0x3A pixel format (3: 4:4:4, 5: 5:6:5), 0x04
 * identification and 0x09 status, both read back after one word that does
 * not count. The interface packs bytes into the 32-bit data words, the first
 * lowest: with mode 0x92C four to a word, with 0x924 three, 12 bits in each
 * half, which is also how it carries two 4:4:4 pixels.
 * lcd.ldd knows two panels by the first identification byte, 0x29 and 0x83,
 * and mirrors the window's addresses for the second only, while its 0x36
 * parameter is 0xD4, columns and pages backwards, for both. [HYP] So the
 * panel is mounted upside down, and the addresses of 0x83 do not turn with
 * the scan directions but those of 0x29 do.
 * The driver checks the status before each start of the display and goes
 * through its set-up again if a bit is wrong (0x50402E74). */
#define DCS_READ_ID   0x04u
#define DCS_STATUS    0x09u
#define DCS_CASET     0x2Au
#define DCS_PASET     0x2Bu
#define DCS_RAMWR     0x2Cu
#define DCS_MADCTL    0x36u
#define DCS_COLMOD    0x3Au
#define DCS_MY        0x80u
#define DCS_MX        0x40u
#define DCS_BOOSTER   0x80000000u
#define DCS_IDLE      0x00080000u
#define DCS_PARTIAL   0x00040000u
#define DCS_AWAKE     0x00020000u
#define DCS_NORMAL    0x00010000u
#define DCS_INVERTED  0x00002000u
#define DCS_SHOWN     0x00000400u
#define LCD_MODE_BYTE 0x92Cu /* four bytes to a word */

static void dcs_reset(NgAsic *a)
{
    a->lcd_madctl = 0;
    a->lcd_colmod = 5u; /* [HYP] */
    a->lcd_state = DCS_NORMAL;
}

static void dcs_command(NgAsic *a, u8 cmd)
{
    a->lcd_cmd = cmd;
    a->lcd_param = 0;
    switch (cmd) {
    case 0x01: /* software reset */
        dcs_reset(a);
        break;
    case 0x10: /* sleep in, out */
        a->lcd_state &= ~(DCS_AWAKE | DCS_BOOSTER);
        break;
    case 0x11:
        a->lcd_state |= DCS_AWAKE | DCS_BOOSTER;
        break;
    case 0x12: /* partial, normal mode */
        a->lcd_state = (a->lcd_state & ~DCS_NORMAL) | DCS_PARTIAL;
        break;
    case 0x13:
        a->lcd_state = (a->lcd_state & ~DCS_PARTIAL) | DCS_NORMAL;
        break;
    case 0x20: /* inversion off, on */
        a->lcd_state &= ~DCS_INVERTED;
        break;
    case 0x21:
        a->lcd_state |= DCS_INVERTED;
        break;
    case 0x28: /* display off, on */
        a->lcd_state &= ~DCS_SHOWN;
        break;
    case 0x29:
        a->lcd_state |= DCS_SHOWN;
        break;
    case 0x38: /* idle mode off, on */
        a->lcd_state &= ~DCS_IDLE;
        break;
    case 0x39:
        a->lcd_state |= DCS_IDLE;
        break;
    case DCS_RAMWR:
        a->lcd_x = a->lcd_x0;
        a->lcd_y = a->lcd_y0;
        break;
    default:
        break;
    }
}

/* Two addresses of a window, inside 0 to n - 1 and in the order of writing. */
static void dcs_window(const NgAsic *a, u8 mirror, u32 n, u16 *first, u16 *last)
{
    const u8 *b = a->lcd_args;
    int lo = (s16)(b[0] << 8 | b[1]), hi = (s16)(b[2] << 8 | b[3]);
    if ((a->model->lcd_id >> 16) == 0x83u && (a->lcd_madctl & mirror)) {
        const int t = (int)n - 1 - hi;
        hi = (int)n - 1 - lo;
        lo = t;
    }
    *first = (u16)(lo < 0 ? 0 : lo < (int)n ? lo
                                            : (int)n - 1);
    *last = (u16)(hi < 0 ? 0 : hi < (int)n ? hi
                                           : (int)n - 1);
}

static void dcs_param(NgAsic *a, u8 v)
{
    if (a->lcd_param >= sizeof a->lcd_args) {
        return;
    }
    a->lcd_args[a->lcd_param++] = v;
    if (a->lcd_cmd == DCS_MADCTL && a->lcd_param == 1) {
        a->lcd_madctl = v;
    } else if (a->lcd_cmd == DCS_COLMOD && a->lcd_param == 1) {
        a->lcd_colmod = v & 7u;
    } else if (a->lcd_cmd == DCS_CASET && a->lcd_param == 4) {
        dcs_window(a, DCS_MX, NG_LCD_COLS, &a->lcd_x0, &a->lcd_x1);
    } else if (a->lcd_cmd == DCS_PASET && a->lcd_param == 4 && a->lcd_pixels) {
        dcs_window(a, DCS_MY, a->lcd_pixels / NG_LCD_COLS, &a->lcd_y0, &a->lcd_y1);
    }
}

static void lcd_put(NgAsic *a, u32 x, u32 y, u16 pixel)
{
    const u32 at = y * NG_LCD_COLS + x;
    if (at < a->lcd_pixels) {
        a->lcd_fb[at] = pixel;
    }
    if (a->lcd_x < a->lcd_x1) {
        a->lcd_x++;
    } else {
        a->lcd_x = a->lcd_x0;
        a->lcd_y = (u16)(a->lcd_y < a->lcd_y1 ? a->lcd_y + 1 : a->lcd_y0);
    }
}

static void dcs_data(NgAsic *a, u32 v)
{
    const u32 mode = LCD_CFG_MODE(a->lcd_cfg);
    int i, n;
    if (mode == LCD_MODE_CMD || mode == LCD_MODE_CMD + 8u) {
        dcs_command(a, (u8)v);
        return;
    }
    if (a->lcd_cmd == DCS_RAMWR) {
        for (i = 0; i < 2 && a->lcd_fb && a->lcd_pixels; i++) {
            const u32 p = v >> (16 * i);
            const u32 r = p >> 8 & 15u, g = p >> 4 & 15u, b = p & 15u;
            const u32 x = a->lcd_madctl & DCS_MX ? a->lcd_x : NG_LCD_COLS - 1u - a->lcd_x;
            const u32 y = a->lcd_madctl & DCS_MY ? a->lcd_y : a->lcd_pixels / NG_LCD_COLS - 1u - a->lcd_y;
            lcd_put(a, x, y,
                    (u16)(a->lcd_colmod == 3u ? (r << 1 | r >> 3) << 11 | (g << 2 | g >> 2) << 5 | (b << 1 | b >> 3) : p));
        }
        return;
    }
    n = 4;
    if (mode != LCD_MODE_BYTE) {
        n = 3;
        v = (v & 0xFFFu) | (v >> 4 & 0xFFF000u);
    }
    if ((a->lcd_cfg & 0xFFFFu) + 1u < (u32)(a->lcd_param + n)) {
        n = (int)(a->lcd_cfg & 0xFFFFu) + 1 - a->lcd_param;
    }
    for (i = 0; i < n; i++) {
        dcs_param(a, (u8)(v >> (8 * i)));
    }
}

/* One word of a read-back; the first after the command does not count. */
static u32 dcs_read(NgAsic *a)
{
    const u32 m = a->lcd_madctl, n = a->lcd_param;
    u32 v = 0;
    a->lcd_param = (u8)(a->lcd_param + (a->lcd_param < 5u));
    if (a->lcd_cmd == DCS_READ_ID) {
        v = a->model->lcd_id << 8;
    } else if (a->lcd_cmd == DCS_STATUS) {
        /* 0x36's bits 7-2 at 30-25, 0x3A's at 22-20 */
        v = a->lcd_state | (m & 0xFCu) << 23 | (u32)a->lcd_colmod << 20;
    }
    return n >= 1u && n <= 4u ? v >> (32u - 8u * n) & 0xFFu : 0u;
}

/* The pin functions that lead the interface's lines to the panel */
static int lcd_connected(const NgAsic *a)
{
    return (a->plain[plain_find(0x14F008u, 2)] & 0x0002u) && (a->plain[plain_find(0x14F010u, 2)] & 0x0050u) == 0x0050u &&
           (a->plain[plain_find(0x14F018u, 2)] & 0x2000u);
}

static void lcd_data(NgAsic *a, u32 v)
{
    a->lcd_data = v;
    a->lcd_words++;
    if (a->model->lcd_id) {
        dcs_data(a, v);
        return;
    }
    if (!lcd_connected(a)) {
        return;
    }
    if (a->lcd_cfg & LCD_CFG_PIXELS) {
        int i;
        for (i = 0; i < 2 && a->lcd_fb && a->lcd_pixels && !a->lcd_short; i++) {
            lcd_put(a, a->lcd_x, a->lcd_y, (u16)((v >> (16 * i)) & 0x0FFFu));
        }
        return;
    }
    if (LCD_CFG_MODE(a->lcd_cfg) == LCD_MODE_CMD) {
        a->lcd_cmd = (u8)v;
        a->lcd_param = 0;
        if (a->lcd_cmd == LCD_CASET || a->lcd_cmd == LCD_PASET) {
            a->lcd_short = 1;
        }
        if (a->lcd_cmd == LCD_RAMWR) {
            a->lcd_x = a->lcd_x0;
            a->lcd_y = a->lcd_y0;
        }
        return;
    }
    if (a->lcd_cmd == LCD_CASET || a->lcd_cmd == LCD_PASET) {
        if (a->lcd_param == 0) {
            a->lcd_range = v;
            a->lcd_param = 1;
        } else if (a->lcd_param == 1) {
            lcd_window(a, a->lcd_range);
            a->lcd_param = 2;
            a->lcd_short = 0;
        }
    }
}

/* --- DMA controller ---------------------------------------------------- */

/* [ROM] Seven channels (ekern refuses a channel above 6, 0x50324BD4) of
 * 16 words at 0x120300 + 0x40 * n; the kernel's accessors (0x50324B8C-
 * 0x50324CF8) reach +04 to +2C. [DEV] What they do, from ngbench's dma3.txt
 * (HARDWARE.md, "DMA controller"):
 *   +04  bit 0 turns the channel on. While it is 0 the channel's other
 *        registers take no writes, so it comes first, as in the kernel.
 *   +08  bit 0 starts a transfer that runs by itself (the kernel's
 *        memory-to-memory copy, 0x503213C4), bit 1 one that waits for the
 *        peripheral chosen in 0x120060; 0 stops; reads 0 once it has ended
 *   +14, +20  source, destination; 0x10xxxxxx are the peripherals at
 *        0x0Cxxxxxx [EXT] (MiSTer core)
 *   +18, +24  their steps in bytes, bits 0-1 ignored
 *   +1C, +28  their widths in bits: 8, 0x10 or 0x20
 *   +2C  how many units of the narrower width to move, less 1. The wider
 *        side packs them, the first in the low bits, and moves on once for
 *        each full word.
 * 0x120060 holds 4 bits per channel, cleared through +68 and set through
 * +64 (0x50324D04): the peripheral that paces it, 7 the LCD, 2 the card, F
 * none [ROM: tables at 0x50346108 and 0x5034612C]. A channel whose
 * peripheral asks for nothing waits [DEV: 2, 3, 4, 6 and F].
 * The channel's interrupt (bank 0 source 6 + n, the kernel's DMA0-DMA6) is
 * a level, up while the channel is idle; nothing acknowledges it. The
 * kernel turns it on after it has started a transfer (0x50330C18). */
static u32 dma_addr(u32 x)
{
    return (x >> 28) == 1u ? x - 0x04000000u : x;
}

#define DMA_REQ_CARD 2u
#define DMA_REQ_LCD  7u

/* Whether DMA address x is the card's data port. */
static int dma_card_port(u32 x)
{
    return dma_addr(x) == NG_PERIPH_PA + MMC + 0x24u;
}

static int dma_is_card(const u32 *r) { return dma_card_port(r[5]) || dma_card_port(r[8]); }

/* Whether the peripheral that paces channel ch wants it to run now. [HYP]
 * The other peripherals' requests are not modelled: nothing has been seen to
 * use them. */
static int dma_requested(const NgAsic *a, int ch)
{
    const u32 *r = a->dma_reg[ch];
    switch (a->dma_cfg >> (4 * ch) & 15u) {
    case DMA_REQ_LCD:
        return 1;
    case DMA_REQ_CARD:
        return (dma_card_port(r[5]) && ng_mmc_data_ready(&a->mmc, NG_MMC_READ)) ||
               (dma_card_port(r[8]) && ng_mmc_data_ready(&a->mmc, NG_MMC_WRITE));
    default:
        return 0;
    }
}

/* A side's width in bytes. [HYP] Anything but 8 and 16 bits is a word. */
static u32 dma_width(u32 bits)
{
    return bits == 8u ? 1u : bits == 0x10u ? 2u
                                           : 4u;
}

/* The transfer of channel ch in groups of one access to the wider side: the
 * units in each. Its last group may be short. */
static u32 dma_group(const u32 *r)
{
    u32 src = dma_width(r[7]), dst = dma_width(r[10]);
    return src > dst ? src / dst : dst / src;
}

/* The card's bus clock, see CLK_MMC_DIV3. */
static u32 mmc_clk_hz(const NgAsic *a)
{
    if (a->clock & CLK_MMC_SLOW) {
        return SYSCLK_HZ / (a->clock & CLK_MMC_180 ? 180u : 144u);
    }
    return a->clock & CLK_MMC_DIV3 ? SYSCLK_HZ / 3u : SYSCLK_HZ;
}

/* A write to the clock control register: 1s set bits at +120014 and clear
 * them at +120018. [ROM] The bootstrap clears 0x180F8000 and then sets
 * 0x08018000 (0x500038CC), and epbus.dll sets 0x580 and clears 0x200, then
 * clears 0x100 (through ekern 0x50325684); [DEV] a phone reads 0x2A118480
 * at both, which has in it exactly what those writes leave: 0x08018000 of
 * 0x180F8000 and 0x480 of 0x780. */
static void clock_pair_write(NgAsic *a, u32 off, u32 v)
{
    ng_asic_advance(a, a->cpu->cycles);
    if (off == 0x120014) {
        a->clock |= v;
    } else {
        a->clock &= ~v;
    }
    own_clock_div(a);
    clocks_changed(a, a->cpu_hz);
}

/* What a step register adds to an address. [DEV] On the RH-29 bits 2 to 5
 * count, signed: 0x20 is -0x20, 0x3C is -4 and 0x40 is 0, on either side
 * (dma4.txt). On the NEM-4 bits 0 and 1 are ignored (dma3.txt); [HYP] the rest
 * counts in full, steps past 4 were not tried. */
static u32 dma_step(const NgAsic *a, u32 v)
{
    return a->model->dma.later ? ((v & 0x3Cu) ^ 0x20u) - 0x20u : v & ~3u;
}

static u32 bus_time(NgBusTime t, u32 div) { return t.ticks * div + t.cycles; }

/* The CPU cycles one group takes on channel ch, but for the card's port.
 * [DEV] Measured at 104 MHz with the bus at a third to a sixth of it, on the
 * NEM-4 also at 78 MHz: everything follows the CPU's clock (model.c has the
 * times).
 *   A word to the LCD's port: 9, 8, 7 and 7 ticks of the bus at 3 to 6 on the
 * NEM-4, 10 at 3 on the RH-29.
 *   A read and a write in memory, with more to it when both are in one SDRAM
 * bank but in different rows, or when the source is flash.
 *   Each further narrow write adds the same, wherever it goes.
 *   A further narrow read adds the same on the NEM-4 whether the source moves
 * on by 4 or stands still (dma3.txt). On the RH-29 it adds a time for each
 * word it lies further on than the read before it, and three times that when
 * it lies more than two on, stands still or goes back (dma4.txt). [HYP] That
 * controller reads on in one burst and starts another one then.
 * On the RH-29 with its bus at a third, copies of 8 groups and more in
 * dma3.txt and dma4.txt are within 2 % of that; at a quarter within 7 %. */
static u32 dma_group_cycles(const NgAsic *a, int ch)
{
    const NgDmaSpeed *speed = &a->model->dma;
    const u32 *r = a->dma_reg[ch];
    u32 src = dma_addr(r[5]), dst = dma_addr(r[8]), div = bus_div(a), cyc, more = dma_group(r) - 1u;
    const int from_flash = src < 0x08000000u;
    if (dst == NG_PERIPH_PA + LCD_IF + 8u) {
        return (speed->lcd + (14u + div - 1u) / div) * div;
    }
    cyc = bus_time(speed->word, div);
    if (src >> 24 == 0x0Au && dst >> 24 == 0x0Au) {
        cyc += !((src ^ dst) & 0x00C00000u) && (src ^ dst) & 0x003FFC00u ? speed->row : 0u;
    } else if (from_flash) {
        cyc += speed->flash;
    }
    if (dma_width(r[7]) < dma_width(r[10])) {
        const u32 step = dma_step(a, r[6]);
        u32 far = 1u;
        if (speed->later && step != 4u) {
            far = step == 8u ? 2u : 3u;
        }
        return cyc + more * far * bus_time(from_flash ? speed->flash_read : speed->read, div);
    }
    return cyc + more * bus_time(speed->write, div);
}

/* The CPU cycles until channel ch has moved all of its transfer. A card
 * transfer is held to the card's bus (mmc_clk_hz): 24 ticks a byte. [DEV] At
 * 26 MHz the bus is faster than the channel, which takes 41.6 ticks for four
 * bytes. */
static u64 dma_cycles(const NgAsic *a, int ch)
{
    const u32 *r = a->dma_reg[ch];
    u32 n = dma_group(r);
    if (dma_is_card(r)) {
        u64 bus = ((u64)r[11] + 1u) * 8u * a->cpu_hz / mmc_clk_hz(a);
        u64 own = ((u64)r[11] + 1u) * 104u * a->cpu_hz / 10u / SYSCLK_HZ;
        return bus > own ? bus : own;
    }
    return ((u64)r[11] + n) / n * dma_group_cycles(a, ch);
}

/* The channel's interrupt line follows whether it is idle. */
static void dma_line(NgAsic *a, int ch)
{
    u32 bit = 1u << (DMA_SRC0 + ch);
    if (a->dma_reg[ch][2]) {
        a->level[0] &= ~bit;
    } else {
        a->level[0] |= bit;
    }
    update_lines(a);
}

/* Moves one group of at most left units. [DEV] A narrow write to memory
 * writes the whole word, the rest of it 0. */
static u32 dma_move(NgAsic *a, u32 *r, u32 left)
{
    u32 sw = dma_width(r[7]), dw = dma_width(r[10]), n = dma_group(r), i, w = 0;
    u32 unit = (sw < dw ? sw : dw) * 8u, mask = unit == 32u ? 0xFFFFFFFFu : (1u << unit) - 1u;
    int cyc = 0;
    if (n > left) {
        n = left;
    }
    for (i = 0; i < n; i++) {
        if (sw < dw || !i) {
            u32 v = ng_bus_read(a->bus, dma_addr(r[5]), (int)sw, &cyc);
            w |= sw < dw ? (v & mask) << (unit * i) : v;
            r[5] += dma_step(a, r[6]);
        }
        if (sw >= dw || i + 1u == n) {
            u32 dst = dma_addr(r[8]);
            u32 v = sw > dw ? w >> (unit * i) & mask : w;
            ng_bus_write(a->bus, dst, v, dst >= NG_PERIPH_PA ? (int)dw : 4, &cyc);
            r[8] += dma_step(a, r[9]);
        }
    }
    r[11] -= n;
    return n;
}

/* Moves what a running transfer has had time for: its registers can be read
 * and it can be stopped on the way [DEV]. */
static void dma_progress(NgAsic *a, int ch)
{
    u32 *r = a->dma_reg[ch];
    u64 now = a->cpu->cycles;
    if (!a->dma_done_at[ch] || dma_is_card(r)) {
        return;
    }
    while (r[11] + 1u > dma_group(r) && a->dma_group_at[ch] + a->dma_group_cyc[ch] <= now) {
        a->dma_group_at[ch] += a->dma_group_cyc[ch];
        dma_move(a, r, dma_group(r));
    }
}

static void dma_finish(NgAsic *a, int ch)
{
    u32 *r = a->dma_reg[ch];
    a->dma_done_at[ch] = 0;
    if (dma_is_card(r)) {
        u32 n = (r[11] + 1u + 3u) / 4u, i;
        int cyc = 0;
        for (i = 0; i < n; i++) {
            u32 w = ng_bus_read(a->bus, dma_addr(r[5]), 4, &cyc);
            ng_bus_write(a->bus, dma_addr(r[8]), w, 4, &cyc);
            r[5] += dma_step(a, r[6]);
            r[8] += dma_step(a, r[9]);
        }
    } else {
        u32 left = r[11] + 1u;
        while (left) {
            left -= dma_move(a, r, left);
        }
    }
    /* [DEV] after a transfer the source and destination read their ends and
     * the count 0xFFFFF, counted down through 0 in 20 bits */
    r[2] = 0;
    r[11] = 0xFFFFFu;
    dma_line(a, ch);
}

/* Sets a channel going at time t. */
static void dma_run(NgAsic *a, int ch, u64 t)
{
    a->dma_wait[ch] = 0;
    a->dma_group_at[ch] = t;
    a->dma_group_cyc[ch] = dma_group_cycles(a, ch);
    a->dma_done_at[ch] = t + 1u + dma_cycles(a, ch);
}

/* Starts the channels waiting for the card once it has data for the port or
 * takes data. Waiting has no deadline: the driver may leave a channel armed
 * with no command to follow, as the phone does after reading the FAT, which
 * must cost nothing. */
static void dma_card_wake(NgAsic *a)
{
    int ch;
    for (ch = 0; ch < NG_DMA_CHANNELS; ch++) {
        if (a->dma_wait[ch] && dma_requested(a, ch)) {
            dma_run(a, ch, a->now > a->cpu->cycles ? a->now : a->cpu->cycles);
        }
    }
}

static u32 dma_read(NgAsic *a, u32 off)
{
    int ch = (int)(off / DMA_STEP), reg = (int)((off % DMA_STEP) >> 2);
    /* [DEV] read on a phone, every channel, used or not: +00 0x1B; +1C and
     * +28 0xFFFFFFFF whatever was written; +34 to +3C 0xFFFFFFFF. */
    if (reg == 0) {
        return 0x1Bu;
    }
    if (reg == 7 || reg == 10 || reg >= 13) {
        return 0xFFFFFFFFu;
    }
    dma_progress(a, ch);
    return a->dma_reg[ch][reg];
}

static void dma_write(NgAsic *a, u32 off, u32 v)
{
    int ch = (int)(off / DMA_STEP), reg = (int)((off % DMA_STEP) >> 2);
    u32 *r = a->dma_reg[ch];
    if (reg == 1) {
        r[1] = v & 1u; /* [DEV] 3 reads back as 1, 2 as 0 */
        return;
    }
    if (!r[1]) {
        return;
    }
    if (reg != 2) {
        /* [DEV] on the RH-29 addresses drop bits 0 and 1 (dma4.txt) */
        r[reg] = (reg == 5 || reg == 8) && a->model->dma.later ? v & ~3u : v;
        return;
    }
    dma_progress(a, ch);
    a->dma_wait[ch] = 0;
    a->dma_done_at[ch] = 0;
    r[2] = v & 3u; /* [DEV] 4 starts nothing and 5 is as good as 1 */
    if (r[2] == 1u || (r[2] && dma_requested(a, ch))) {
        dma_run(a, ch, a->cpu->cycles);
    } else if (r[2]) {
        a->dma_wait[ch] = 1;
    }
    dma_line(a, ch);
}

/* --- memory controller ------------------------------------------------ */

/* [ROM] Bootstrap routine 0x50000B6C writes +00, +04, +08, +10, +14, and
 * +18; later helpers rewrite +00/+04/+08 and fill +10/+14/+18 from flash-ID
 * profiles. Those words are per-chip-select settings; +1C is the empty 0x06000000
 * slot. Field details are in docs/HARDWARE.md. The kernel reads +40 and masks
 * reset-cause bits (wrapper 0x50324E20), reads +44 (0x50324E28) and clears it
 * with 0 (wrapper 0x50324E30), and writes four 6-bit fields minus one to +50
 * (routine 0x50324E3C). Helpers use kernel VA 0x59E00000 (read 0x5032464C,
 * write 0x5032465C). [DEV] Live read-only values are in docs/HARDWARE.md. */
static int memctl_known(u32 off)
{
    return off == 0x00 || off == 0x04 || off == 0x08 || (off >= 0x10 && off <= 0x1C) ||
           off == 0x40 || off == 0x44 || off == 0x50;
}

#define MEMCTL_RUN 0x40u  /* +04: [HYP] the SDRAM clock's delay line runs */
#define MEMCTL_CMD 0x800u /* +04: bits 10-11 take the SDRAM's commands */

/* [DEV] The rest of the first 0x80 bytes, as a phone reads them
 * (device/ngbench/tests/memctl.txt): +0C, +2C and +4C differ between the
 * models, +3C is 0x001FF5FF, everything else 0; +48, +5C, +6C and +7C read
 * as +08, +1C, +2C and +3C. [HYP] status words, read-only. */
static u32 memctl_other(const NgAsic *a, u32 off)
{
    switch (off) {
    case 0x0C:
        /* [DEV] An RH-29 read 0xBABF7FFF with +04 at 0xBAAA0D89 and
         * 0xBABF77FF with it at 0xBAAA0589 */
        return a->model->memctl[0] | (a->memctl[1] & MEMCTL_CMD);
    case 0x2C:
    case 0x6C:
        return a->model->memctl[1];
    case 0x3C:
    case 0x7C:
        return 0x001FF5FFu;
    case 0x4C:
        return a->model->memctl[2];
    case 0x48:
        return a->memctl[0x08 >> 2];
    case 0x5C:
        return a->memctl[0x1C >> 2];
    default:
        return 0;
    }
}

static u32 memctl_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    if (size == 4 && !(off & 3) && off < 0x80 && !memctl_known(off)) {
        return memctl_other(a, off);
    }
    if (size != 4 || (off & 3) || !memctl_known(off)) {
        ng_bus_unhandled(a->bus, "memctl", NG_MEMCTL_PA + off, 0, size, 0);
        return 0;
    }
    /* [DEV] A running phone of either model reads 0x70371040, though the
     * bootstrap wrote 0x7037F800. [ROM] The bootstrap (0x500037F8) and
     * ENOS's wake from deep sleep (V4.60 for the RH-29, flash 0xB0008) set
     * +04 bit 6, wait for bit 11 here and clear bit 6 again: [HYP] the low
     * half is a status, and bit 11 is set while +04 bit 6 is. */
    if (off == 0x00) {
        return (a->memctl[0] & 0xFFFF0000u) | 0x1040u | (a->memctl[1] & MEMCTL_RUN ? 0x800u : 0);
    }
    /* [DEV] bits 28-30 of the chip select words read 0 but for chip
     * select 0: the bootstrap (0x50005E64) writes 0x10202132 to +14 and
     * +18, and a phone reads 0x00022132 and 0x00222132 there; at +10, where
     * the same field is written, it reads back. An RH-29's bootstrap writes
     * 0x01100000 to +18, its empty chip select, and the phone reads
     * 0x00100000: [HYP] bit 24 reads 0 as well. */
    if (off >= 0x14 && off <= 0x1C) {
        return a->memctl[off >> 2] & ~0x71000000u;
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
/* The pin functions at 0x14F000 are halfword registers, but [ROM] the
 * RH-29's ENOS clears bits 10 and 11 of +10 with a word access (flash
 * 0xA69A0). [HYP] It reaches the two halfwords. */
static int pin_mux(u32 off) { return off >= 0x14F000u && off < 0x14F020u; }

/* The camera interface (plain_regs) has word registers, of which the driver
 * also reads and writes the low halves. */
static int camera(u32 off) { return off >= 0x121000u && off < 0x121040u; }

static u32 periph_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    int i;
    off += NG_REGS_PA - NG_PERIPH_PA;
    /* [DEV] a halfword read of a timer register gives that half of the
     * word (device/ngbench read the low half of timer 0's counter) */
    if (size == 2 && off >= TIMER_BASE && off < TIMER_BASE + NG_TIMERS * TIMER_STEP) {
        return (periph_read(ctx, (off & ~3u) - (NG_REGS_PA - NG_PERIPH_PA), 4) >> ((off & 2u) * 8u)) & 0xFFFFu;
    }
    if (size == 2 && camera(off)) {
        return (periph_read(ctx, (off & ~3u) - (NG_REGS_PA - NG_PERIPH_PA), 4) >> ((off & 2u) * 8u)) & 0xFFFFu;
    }
    if (size == 4 && !(off & 3) && pin_mux(off)) {
        const u32 port = off - (NG_REGS_PA - NG_PERIPH_PA);
        return periph_read(ctx, port, 2) | periph_read(ctx, port + 2u, 2) << 16;
    }
    if (size == 2 && off >= SIM && off < SIM + 2u * NG_SIM_REGS) {
        u32 sv;
        if (sim_read(a, off - SIM, &sv)) {
            return sv;
        }
    }
    if (size == 4 && !(off & 3)) {
        if (off == 0x120014 || off == 0x120018) {
            return a->clock;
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
        if (off == GPIO && a->model->id == NG_MODEL_RH29) {
            return 0xF0; /* [DEV]; not read on a NEM-4. [HYP] an identification, as in the timers */
        }
        if (off == GPIO + 0x08 && a->model->id == NG_MODEL_RH29) {
            return a->gpio_out; /* [DEV] 0x00060000, the outputs that are high */
        }
        if ((off == GPIO + 0x0C || off == GPIO + 0x10) && a->model->id == NG_MODEL_RH29) {
            return 0x0001000Fu; /* [DEV] both, not the outputs; meaning unknown */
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
        if (off == DMA_CFG || off == DMA_CFG + 4 || off == DMA_CFG + 8) {
            return a->dma_cfg; /* [DEV] set and clear read the value too */
        }
        if (off >= DMA_BASE && off < DMA_BASE + NG_DMA_CHANNELS * DMA_STEP) {
            return dma_read(a, off - DMA_BASE);
        }
        if (off == LCD_IF) {
            return a->lcd_cfg;
        }
        if (off == LCD_IF + 4) {
            /* [DEV] a phone reads 0xFFFFFFFD: bits 3-31 read as 1 */
            return (a->lcd_ctrl & ~LCD_IDLE) | LCD_IDLE | 0xFFFFFFF8u;
        }
        /* [ROM] lcd.ldd reads the panel back after a command written with
         * cfg 0x0784xxxx or 0x0780xxxx: its stored setting (command 0x66,
         * 0x50400978, values above 127 mean "none, use 72") and a status byte
         * (0x504006CC). [HYP] That panel's answers are not known: the bus reads
         * 0xFF, which gives the driver's own defaults. */
        if (off == LCD_IF + 8) {
            return a->model->lcd_id ? dcs_read(a) : 0xFFu;
        }
        if (off >= INTC_IRQ && off < INTC_IRQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x04) {
            return a->irq_enable[(off - INTC_IRQ) / INTC_STEP];
        }
        /* [DEV] the other words of the IRQ and FIQ banks, as a phone
         * reads them: +00 0x20 (the bank's 32 sources [HYP]); +1C a value
         * per bank, the same in its IRQ and FIQ halves (0xA0AB3FF4,
         * 0x2AAAAAB2, 0x3082B2AB: [HYP] a setting, two bits a source,
         * kept as written); +18 and +20 to +2C 0. */
        if (off >= INTC_IRQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP) {
            u32 r = (off - INTC_IRQ) % INTC_STEP;
            int b = (int)(((off - INTC_IRQ) / INTC_STEP) % NG_INTC_BANKS);
            if (r == 0x00) {
                return 0x20u;
            }
            if (r == 0x1C) {
                return a->intc_1c[b];
            }
            if (r == 0x18 || (r >= 0x20 && r <= 0x2C)) {
                return 0;
            }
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
            return intc_first(a, b, a->irq_enable[b]);
        }
        if (off >= INTC_FIQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP && (off & 0x3F) == 0x14) {
            int b = (int)((off - INTC_FIQ) / INTC_STEP);
            return intc_first(a, b, a->fiq_enable[b]);
        }
        if (off >= TIMER_BASE && off < TIMER_BASE + NG_TIMERS * TIMER_STEP) {
            NgTimer *t = &a->timer[(off - TIMER_BASE) / TIMER_STEP];
            u32 r = (off - TIMER_BASE) % TIMER_STEP;
            ng_asic_advance(a, a->cpu->cycles);
            if (t == &a->timer[TIMER_SLOW]) {
                a->cpu->insn_cycles += slow_read_cycles(a);
            }
            if (r == 0x00) {
                return 0x64; /* [DEV] all six; [HYP] an identification */
            }
            if (r == 0x14 || r == 0x1C) {
                return 0xFFFFFFFFu; /* [DEV] all six */
            }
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
        ng_asic_advance(a, a->cpu->cycles);
        /* [DEV] bit 1 reads as set in all three DPLLs on a phone, in
         * bypass too (0x2492, 0x2213, 0x2C02), whatever was written */
        return a->dpll[i] | 2u;
    }
    if (size == 2 && off == CHIP_REV) {
        return a->model->chip_rev;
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
            return (u16)(FBUS_STATUS_IDLE & ~(a->fbus_tx_at ? FBUS_TX_FREE : 0u));
        }
        if (off == FBUS + FBUS_RX_DATA) {
            return (u16)(a->fbus_rx << 8);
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
            /* [DEV] disable reads the inverse of the enable mask (group
             * 2: enable 0x8586, disable 0x7A79, and so in all seven).
             * The reads seen in a boot and a game launch all come from
             * hw_mbus (flash 0x1B9E38): bit 5 clear there means the MBUS
             * interrupt is enabled, which vetoes the sleep check at
             * 0xC2B54. */
            if (off == grp_disable[g]) {
                return (u16)~a->grp_en[g];
            }
            if (off == grp_enable[g]) {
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
        if (a->cpu->cycles < a->sbus_busy) {
            return a->sbus_cmd & ~SBUS_DONE; /* still under way */
        }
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
        v = (v << 8) | a->sram[(u32)(o + i) & (NG_SRAM_SIZE - 1)];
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
        a->sram[(u32)(o + i) & (NG_SRAM_SIZE - 1)] = (u8)(v >> (8 * i));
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
 * +CF4: decrypts records in place [ROM: Hw_sec.c, 0x514BEF40 calls the
 * entry the chip variant picks from the table at 0x516CD986, with (buffer,
 * length, key schedule, mode)]. The routine is the phone's own secret, so
 * the emulator's phone keeps its records in plain text and leaves the
 * buffer as it is. The one it is seen with is the 0x28-byte security
 * record at flash 0x13A (0x514BF8C4), which a phone's service software
 * writes for its chip and the firmware files do not have, so it is erased
 * in an installed image. ENOS checks it with an additive checksum of its
 * first 0x26 bytes, stored high byte first at 0x26 (0x514BF7F8), and else
 * takes every item in it as all ones. Items, by the code that reads them:
 * 0x00-0x07 a value ENOS loads into the UEM at start-up (0x514BF460),
 * 0x08-0x0C the security code, BCD, two ASCII digits a byte, padded
 * (0x514BF5A0), 0x0D-0x1C the IMEI (0x514BF528; ng_imei_to_bcd's 8 bytes,
 * which must match the UEM's copy, see uem_imei), 0x1D-0x20 another item
 * (0x514BF5F4). An erased record is given back as the emulator's own: the
 * IMEI, the factory security code 12345 [HYP: padded with zeros], zeros
 * elsewhere [HYP]. A record from a real phone's flash is encrypted for its
 * chip and fails the checksum here.
 *
 * +F28 and +908 [ROM: V4.60 of the RH-29, whose table at flash 0x2C8750 is
 * the same as V4.03's]: the RH-29's chip revision, above 0x1080, picks the
 * table's third column, +F28 in place of +CF4 with one argument more, the
 * address 0x0C14C000 of a unit the NEM-4's ROM routines are not told of.
 * Before it (flash 0xC0640) comes +908 with that address and the key
 * schedule, only on this chip: [HYP] it loads the unit's keys. */
#define SEC_RECORD_LEN  0x28u
#define SEC_RECORD_MODE 0x20u
#define SEC_CODE        0x08u
#define SEC_IMEI        0x0Du
#define SEC_SUM         0x26u

static void security_record(const NgAsic *a, u8 rec[SEC_RECORD_LEN])
{
    static const u8 code[] = { 0x12, 0x34, 0x50, 0x00, 0x00 }; /* "12345" */
    u32 i, sum = 0;
    memset(rec, 0, SEC_RECORD_LEN);
    memcpy(rec + SEC_CODE, code, sizeof code);
    ng_imei_to_bcd(a->imei, rec + SEC_IMEI);
    for (i = 0; i < SEC_SUM; i++) {
        sum += rec[i];
    }
    rec[SEC_SUM] = (u8)(sum >> 8);
    rec[SEC_SUM + 1] = (u8)sum;
}

/* The decryption of an erased security record (see above). The buffer is
 * in the on-chip RAM, so it is read and written as the routine would, by
 * the CPU through the MMU. */
static void rom_decrypt(NgAsic *a, ArmCpu *c)
{
    u8 rec[SEC_RECORD_LEN];
    u32 i;
    if (c->r[1] != SEC_RECORD_LEN || c->r[3] != SEC_RECORD_MODE || !a->imei) {
        return;
    }
    for (i = 0; i < SEC_RECORD_LEN; i++) {
        if (arm_read(c, c->r[0] + i, 1, 0) != 0xFFu || c->abort) {
            c->abort = 0;
            return;
        }
    }
    security_record(a, rec);
    for (i = 0; i < SEC_RECORD_LEN && !c->abort; i++) {
        arm_write(c, c->r[0] + i, rec[i], 1, 0);
    }
    c->abort = 0;
}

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
    case 0xF28u:
        rom_decrypt(a, c);
        c->r[0] = 1u;
        break;
    case 0x908u:
        break; /* the cipher's keys, which rom_decrypt does without */
    default:
        ng_log(seen ? NG_LOG_DEBUG : NG_LOG_INFO,
               "on-chip ROM: entry +%03X called (lr %08X) - returning 1 [HYP]",
               off, lr);
        c->r[0] = 1u;
        break;
    }
    /* Return as a Thumb "bx lr": the vectors are all Thumb (lr bit 0 set). */
    c->next_pc = lr & 1u ? lr & ~1u : lr & ~3u;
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
    if (size == 2 && camera(off)) {
        const u32 port = (off & ~3u) - (NG_REGS_PA - NG_PERIPH_PA), shift = (off & 2u) * 8u;
        periph_write(ctx, port, (periph_read(ctx, port, 4) & ~(0xFFFFu << shift)) | (v & 0xFFFFu) << shift, 4);
        return;
    }
    if (size == 4 && !(off & 3) && pin_mux(off)) {
        const u32 port = off - (NG_REGS_PA - NG_PERIPH_PA);
        periph_write(ctx, port, v & 0xFFFFu, 2);
        periph_write(ctx, port + 2u, v >> 16, 2);
        return;
    }
    if (size == 2 && off >= SIM && off < SIM + 2u * NG_SIM_REGS && sim_write(a, off - SIM, (u16)v)) {
        return;
    }
    if (size == 4 && !(off & 3)) {
        if (off == 0x120014 || off == 0x120018) {
            clock_pair_write(a, off, v);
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
            a->mmc.cpu_hz = a->cpu_hz;
            a->mmc.clk_hz = mmc_clk_hz(a);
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
        if (off >= INTC_IRQ && off < INTC_FIQ + NG_INTC_BANKS * INTC_STEP &&
            (off - INTC_IRQ) % INTC_STEP == 0x1C) {
            a->intc_1c[((off - INTC_IRQ) / INTC_STEP) % NG_INTC_BANKS] = v; /* [HYP] */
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
            /* +10: ENOS writes a source's bit when it has cleared what the
             * device holds it with (0x514C08BC, the current sensor's
             * handler) [ROM]. [HYP] It ends one an edge set; here a source
             * follows its device, so there is nothing to end. */
            if (r == 0x10) {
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
            /* [DEV] the mode is 2 bits, the prescaler 12 */
            case 0x04:
                t->mode = v & 3u;
                t->frac = 0;
                if (t->mode == 1 && (s32)t->counter >= 0) {
                    timer_serve(a, (int)(t - a->timer), 0);
                }
                return;
            case 0x08:
                if (t->mode == 2 || (t->mode != 1 && (v & 1u))) {
                    timer_serve(a, (int)(t - a->timer), (int)(v & 1u));
                }
                return;
            case 0x0C:
                t->prescaler = v & 0xFFFu;
                t->pre_left = 0;
                return;
            case 0x10:
                t->counter = t == a->timer ? own_tick(a, v) : v;
                if (t->mode) {
                    timer_serve(a, (int)(t - a->timer), 0); /* [DEV] only while it runs */
                }
                t->frac = 0;
                t->pre_left = 0;
                return;
            case 0x18:
                t->reload = t == a->timer ? own_tick(a, v) : v;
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
        /* The DSP starts once; setting the bit again changes nothing. */
        if ((v & CLKMODE_DSP_RUN) && !(a->clkmode & CLKMODE_DSP_RUN)) {
            if (a->cdsp_real) {
                a->cdsp_start = 1;
            } else {
                dsp_release(a);
            }
        }
        a->clkmode = (u16)(v | keep | (a->clkmode & CLKMODE_STAYS));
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
        if (off == FBUS + FBUS_TX_DATA) {
            fbus_send(a, (u16)v);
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
    if (size == 2 && (off == FBUS_WAKE_ON || off == FBUS_WAKE_OFF) && (v & FBUS_WAKE_BIT)) {
        a->fbus_wake = off == FBUS_WAKE_ON;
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
                uem_irq(a); /* a level: it stays while the UEM holds it */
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
        if (off == ASIC_WATCHDOG) {
            asic_watchdog(a, v);
        }
        if (off == RESET_CTRL && (v & RESET_REQ)) {
            ng_log(NG_LOG_INFO, "the phone's software resets the phone: %04X written to %08X at %08X, reason %u",
                   (unsigned)v, (unsigned)(NG_PERIPH_PA + off), (unsigned)a->cpu->pc,
                   (unsigned)a->sram[RESET_REASON & (NG_SRAM_SIZE - 1u)]);
            a->reset_cause = (u16)(v & RESET_REQ);
            a->cpu->stop = ARM_STOP_RESET;
        }
        return;
    }
    ng_bus_unhandled(a->bus, "asic", NG_PERIPH_PA + off, 1, size, v);
}

/* A write to the peripherals. The CPU runs up to the next event that was
 * known when the run began (ng_machine_run); a write that starts something
 * ending sooner, such as a timer, a DMA channel or a card command, ends the
 * run, or the end and its interrupt would come late: a 16-word DMA copy
 * took over 1 ms to finish in ngbench's dma2.txt instead of about 21 us. */
static void periph_store(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    periph_write(ctx, off, v, size);
    if (!a->cpu->stop && ng_asic_next_event(a) < a->run_end) {
        a->cpu->stop = ARM_STOP_BUDGET;
    }
}

void ng_asic_reset(NgAsic *a)
{
    NgBus *bus = a->bus;
    ArmCpu *cpu = a->cpu;
    const NgModel *model = a->model;
    u16 *fb = a->lcd_fb;
    u32 pixels = a->lcd_pixels;
    const char *imei = a->imei;
    NgSense sense = a->sense; /* the battery stays in */
    NgPnLog *log = a->pn_log;
    NgSimCard sim = a->sim;   /* so does the SIM card, with what is on it */
    s8 level = a->cell.level; /* and the phone where it is */
    u32 cpu_dpll = a->cpu_dpll;
    u16 cause = a->reset_cause;
    void (*fbus_out)(void *, u8) = a->fbus_out; /* so does what is on the FBUS port */
    void *fbus_out_ctx = a->fbus_out_ctx;
    const NgBtHost *bt_host = a->bt.host; /* the host's controller stays attached */
    struct NgBtCpu *bt_fw = a->bt.fw;     /* and so does the module's firmware */
    u8 bt_addr[6];
    u64 rtc = rtc_seconds(a);       /* the UEM clock runs on */
    u32 battery[3], keys = a->keys; /* the keys stay held */
    int ch;
    /* [HYP] Everything reads as zero after reset until measured. */
    static u8 sram[NG_SRAM_SIZE]; /* the on-chip RAM keeps its contents */
    memcpy(bt_addr, a->bt.addr, sizeof bt_addr);
    memcpy(battery, &a->sbus_regs[UEM_REG(2)], sizeof battery);
    memcpy(sram, a->sram, NG_SRAM_SIZE);
    memset(a, 0, sizeof *a);
    memcpy(a->sram, sram, NG_SRAM_SIZE);
    a->rtc_start = rtc;
    a->uem_wd_end = (u64)UEM_WATCHDOG_RESET * UEM_WATCHDOG_UNIT;
    a->keys = keys;
    memcpy(&a->sbus_regs[UEM_REG(2)], battery, sizeof battery);
    a->bus = bus;
    a->cpu = cpu;
    a->model = model;
    a->lcd_fb = fb;
    a->lcd_pixels = pixels;
    a->imei = imei;
    a->sense = sense;
    a->charger = sense.charger;
    a->pn_log = log;
    a->cell.level = level;
    a->cpu_dpll = cpu_dpll;
    a->fbus_out = fbus_out;
    a->fbus_out_ctx = fbus_out_ctx;
    a->bt.host = bt_host;
    a->bt.fw = bt_fw;
    memcpy(a->bt.addr, bt_addr, sizeof bt_addr);
    a->bt.irq = lprf_irq;
    a->bt.irq_ctx = a;
    dcs_reset(a);
    /* [HYP] the panel's window is the whole screen until set */
    a->lcd_x1 = NG_LCD_COLS - 1;
    a->lcd_y1 = (u16)(pixels ? pixels / NG_LCD_COLS - 1 : 0);
    a->plain[plain_find(RESET_CTRL, 2)] = cause; /* see plain_regs */
    /* [DEV] an RH-29 reads 0x0A00 with bit 6 clear; every writer found
     * changes bit 6 only (read-modify-write), so [HYP] the rest is the
     * reset value */
    a->plain[plain_find(0x14F000, 2)] = model->pins;
    a->cpu_hz = SYSCLK_HZ;
    a->now = cpu->cycles;
    a->adc_vbat = a->adc_vbat_set = 1;
    a->sbus_regs[NG_SBUS_ID_REG] = model->zocus_id;
    a->sbus_regs[ZOCUS_CTRL] = ZOCUS_RUN; /* [DEV] Zocus, as a phone reads them */
    a->sbus_regs[ZOCUS_LENGTH] = 0x1300u;
    a->sbus_regs[ZOCUS_RESULT] = 0x8B64u;
    zocus_start(a);
    a->sbus_regs[0x97] = model->zocus_97;
    a->sbus_cmd = SBUS_DONE;
    a->frame_reload = a->frame_count = FRAME_RELOAD_RESET;
    a->genio_in[0] = model->genio[0]; /* idle levels read on a phone [DEV] */
    a->genio_in[1] = model->genio[1];
    /* [DEV] a running phone reads 0x2A118480 at stock speed. The bootstrap
     * and epbus.dll set bits 27, 16, 15, 10 and 7 (clock_pair_write);
     * [HYP] the others, which nothing in the ROM writes, are its reset
     * value, and those five read as set before they are written */
    a->clock = 0x2A118480u;
    arm_set_clock(cpu, bus_div(a));
    /* [DEV] GPIO pin 23, an input, reads high on a running NEM-4 (no cable
     * or charger), pins 18 and 19 on an RH-29; [HYP] pulled up */
    a->gpio_in = a->model->gpio_in;
    /* [DEV] a phone reads 0x97643272; the drivers set the nibbles of
     * channels 0 and 1 (2 and 7), [HYP] the rest are the reset value */
    a->dma_cfg = 0x97643200u;
    for (ch = 0; ch < NG_DMA_CHANNELS; ch++) {
        dma_line(a, ch); /* idle */
    }
    a->intc_1c[0] = 0xA0AB3FF4u; /* [DEV] read on a phone */
    a->intc_1c[1] = 0x2AAAAAB2u;
    a->intc_1c[2] = 0x3082B2ABu;
    /* [DEV] the empty chip select's word (+1C) reads 0x00202112 on a
     * phone, and no code writes it [ROM]: [HYP] its reset value */
    a->memctl[0x1C >> 2] = 0x00202112u;
    if (sim.iccid[0]) {
        a->sim = sim;
    } else {
        ng_simcard_init(&a->sim, NULL, NULL);
    }
    ng_mmc_reset(&a->mmc);
    mmc_lines(a);
}

void ng_asic_power_on(NgAsic *a)
{
    memset(a->sram, 0, sizeof a->sram); /* [HYP] as at the emulator's start */
    a->reset_cause = 0;
    ng_asic_reset(a);
}

static int slow_ticks(const NgAsic *a, int write)
{
    const u32 div = bus_div(a);
    if (a->dpll[DPLL_CPU] & 0x60u) { /* it divides its reference */
        return write ? SLOW_DIV_W(div) : SLOW_DIV_R(div);
    }
    return write ? SLOW_W(div) : SLOW_R(div);
}

/* NgIoTicks for the register part of the window. */
static int regs_ticks(void *ctx, u32 off, int write)
{
    const NgAsic *a = (const NgAsic *)ctx;
    const u32 pa = NG_REGS_PA + off;
    if (pa < 0x0C130000u) {
        return write ? TICKS_REGS_R - TICKS_WRITE_LESS : TICKS_REGS_R;
    }
    if (!write && (pa & ~0xFFFu) == 0x0C14B000u) {
        return CHIPREV_R(bus_div(a));
    }
    return slow_ticks(a, write);
}

static u32 le_get(const u8 *p, int size)
{
    return size == 1 ? p[0] : size == 2 ? (u32)(p[0] | p[1] << 8)
                                        : p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void le_put(u8 *p, u32 v, int size)
{
    int i;
    for (i = 0; i < size; i++) {
        p[i] = (u8)(v >> (8 * i));
    }
}

static u32 dspmem_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    return a->cdsp ? ng_cdsp_sram_read(a->cdsp, off, size) : le_get(a->dspmem + off, size);
}

static void dspmem_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    if (a->cdsp) {
        ng_cdsp_sram_write(a->cdsp, off, v, size);
    } else {
        le_put(a->dspmem + off, v, size);
    }
}

static u32 mdi_read(void *ctx, u32 off, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    return a->cdsp ? ng_cdsp_mdi_read(a->cdsp, off, size) : le_get(a->mdi + off, size);
}

static void mdi_write(void *ctx, u32 off, u32 v, int size)
{
    NgAsic *a = (NgAsic *)ctx;
    if (a->cdsp) {
        u32 was = mdi_get(a, MDI_M2D_WRITE);
        ng_cdsp_mdi_write(a->cdsp, off, v, size);
        if (off == MDI_M2D_WRITE) {
            dsp_watch(a, MDI_M2D_RING, was, mdi_get(a, MDI_M2D_WRITE), NG_PN_FROM_PHONE);
        }
    } else {
        le_put(a->mdi + off, v, size);
    }
}

/* The cellular DSP keeps the volume that ENOS sends it (resource 0xF3) but its
 * sound is as loud at every volume [EMU]. ENOS sets the UEM's amplifier: the low
 * four bits of register 0x17 are 15 less the finer of the two volumes, 2 at
 * Symbian's volume 9 and 13 at volume 1 [ROM, EMU]. [HYP] A step is 3 dB, and 15
 * is silence. */
#define UEM_SOUND 0x17u
u16 ng_asic_sound_gain(const NgAsic *a)
{
    static const u16 gain[16] = { 32767, 23197, 16423, 11627, 8231, 5827, 4125, 2920,
                                  2067, 1464, 1036, 734, 519, 368, 260, 0 };
    return gain[a->sbus_regs[UEM_REG(UEM_SOUND)] & 15u];
}

void ng_asic_cdsp_signal(NgAsic *a, int what)
{
    if (what & NG_CDSP_SENT) {
        u32 w = mdi_get(a, MDI_D2M_WRITE);
        dsp_watch(a, MDI_D2M_RING, a->cdsp_seen, w, NG_PN_TO_PHONE);
        a->cdsp_seen = (u16)w;
    }
    grp_raise(a, 2, (u16)((what & NG_CDSP_SENT ? MDI_D2M_BIT : 0u) | (what & NG_CDSP_TOOK ? MDI_M2D_TAKEN_BIT : 0u)));
}

static int dspmem_ticks(void *ctx, u32 off, int write)
{
    (void)off;
    return slow_ticks((const NgAsic *)ctx, write);
}

static int mdi_ticks(void *ctx, u32 off, int write)
{
    const NgAsic *a = (const NgAsic *)ctx;
    (void)off;
    return write ? slow_ticks(a, 1) : MDI_R(bus_div(a));
}

static void map_ticks(NgRegion *r, int rd, int wr, NgIoTicks fn, NgAsic *a)
{
    if (r) {
        r->kind = NG_MEM_TICKS;
        r->cost_n = rd;
        r->cost_s = wr;
        r->io_ticks = fn;
        r->io_ctx = a;
    }
}

void ng_asic_sense_defaults(NgSense *s, const NgModel *model)
{
    memset(s, 0, sizeof *s);
    s->model = model;
    memcpy(s->adc, model->id == NG_MODEL_RH29 ? adc_rh29 : adc_nem4, sizeof s->adc);
    s->zocus_ref = model->zocus_ref;
    s->zocus_sample = model->zocus_sample;
}

void ng_asic_init(NgAsic *a, NgBus *bus, ArmCpu *cpu)
{
    a->bus = bus;
    a->cpu = cpu;
    if (!a->model) {
        a->model = ng_model(NG_MODEL_NEM4);
    }
    cpu->rom_hle = rom_hle;
    cpu->rom_hle_ctx = a;
    a->sbus_regs[UEM_RTC_SET] = UEM_RTC_SET_VALUE; /* power-on, see UEM_RTC_SET */
    ng_asic_sense_defaults(&a->sense, a->model);
    map_ticks(ng_bus_map_io(bus, "onchip", NG_ISRAM_PA, NG_ISRAM_SIZE, onchip_read, onchip_write, a, 0, 0),
              TICKS_ISRAM_R, TICKS_ISRAM_W, NULL, a);
    ng_bus_map_io(bus, "memctl", NG_MEMCTL_PA, NG_MEMCTL_SIZE, memctl_read, memctl_write, a,
                  MEMCTL_COST, MEMCTL_COST);
    map_ticks(ng_bus_map_io(bus, "trace", NG_TRACE_PA, NG_TRACE_SIZE, trace_read, trace_write, a, 0, 0),
              TICKS_PORT, TICKS_PORT - TICKS_WRITE_LESS, NULL, a);
    map_ticks(ng_bus_map_io(bus, "dbgport", NG_DBGPORT_PA, NG_DBGPORT_SIZE, dbgport_read, dbgport_write, a, 0, 0),
              TICKS_PORT, TICKS_PORT - TICKS_WRITE_LESS, NULL, a);
    map_ticks(ng_bus_map_io(bus, "dspmem", NG_DSPMEM_PA, NG_DSPMEM_SIZE, dspmem_read, dspmem_write, a, 0, 0),
              0, 0, dspmem_ticks, a);
    map_ticks(ng_bus_map_io(bus, "mdi", NG_MDI_PA, NG_MDI_SIZE, mdi_read, mdi_write, a, 0, 0), 0, 0, mdi_ticks, a);
    map_ticks(ng_bus_map_io(bus, "asic", NG_REGS_PA, NG_PERIPH_PA + NG_PERIPH_SIZE - NG_REGS_PA, periph_read,
                            periph_store, a, 0, 0),
              0, 0, regs_ticks, a);
    ng_asic_reset(a);
}
