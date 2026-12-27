# Linux on the N-Gage: is it possible?

The goal is Linux instead of Symbian: in the end a phone that goes from
power-on to Linux. The memory card, with Symbian as the boot loader, is the way
to develop it; the flash is where it belongs.

Looked into on 2026-12-27. Short answer: **yes, as far as can be told without
having done it**. The processor is one that Linux already supports, there is
enough memory for a small system, and there is a way in that writes nothing to
the phone's flash. The way in works in the emulator (device/ngboot). Linux
itself has not been built or started yet, and nothing here has run on a phone.

Tags: [EMU] seen in the emulator, [DEV] measured on a phone, [SRC] read in
Linux' source, [HYP] an assumption.

## What speaks for it

| Question | Finding |
| --- | --- |
| Processor | The NEM-4's CP15 ID is 0x54029152, TI's ARM915T [DEV]. Linux' `arch/arm/mm/proc-arm925.S` has an entry `arm915` for 0x54029150 with mask 0xFFFFFFF0, which matches it [SRC: v6.19-rc8]. The file assumes D-cache lines of 16 bytes, 2 segments of 256 lines: 8 KB, as measured on the phone |
| Memory | 16 MB SDRAM in one piece at 0x0A000000. Tight but workable [HYP]: a cut-down kernel takes 3 to 4 MB, the rest is for a BusyBox system. No desktop, no current distribution |
| Way in | From the memory card, started from Symbian; see below |
| MMU, timers, interrupts | An ordinary ARMv4 MMU; interrupt controller, timers, DMA, card controller, display and keys are documented in HARDWARE.md, most of it measured |
| Console | Text on the screen, and the FBUS port as a serial console |
| Finding faults | The emulator stops at the first unknown register, and has a GDB server and a serial port |

## For development: Symbian as the boot loader

Symbian starts, and is then replaced in memory as a whole. A mistake costs a
restart, not a flash.

device/ngboot does what HaRET did for Windows CE: a Symbian program on the
card loads the new system into memory and hands the processor over for good.
Switching the phone off and on brings Symbian back.

[EMU] NEM-4, V4.03, with a 1.2 MB test system in the kernel's place:

- it started at 0x0A008000 with MMU, caches and interrupts off, as Linux'
  boot protocol wants, and all its pages were in place;
- the rest of the 16 MB of SDRAM passed a write and read test, so nothing of
  Symbian was needed any more;
- it drew on the screen, sent text over FBUS and used a timer;
- it ran for 62 s, until the run ended, by feeding the UEM's watchdog. A test
  system that did not feed it was switched off after about 36 s.

What a phone may do otherwise:

- **Watchdog.** On a phone, our own code early in the start-up could not keep
  it on past 36 s (FLASHING.md 12.3). Here Symbian has already done whatever
  makes the feeding count, so it should work [HYP].
- **The other processors.** The cellular DSP, the audio DSP and the Bluetooth
  module go on running. ngboot stops the DMA channels, but nothing tells those
  chips. The phone should have no call or data connection when it starts.
- **Files.** To Symbian it is as if the battery was pulled. ngboot waits 2 s
  after its last write, but another program could be writing to C: just then.

## The goal: from flash, without Symbian

The start-up code in sector 0 has to stay: a phone with a changed one never
runs (FLASHING.md 12.1), and it sets up memory, clocks and display anyway. It
then checks two MD5 sums, which can be made to fit, and jumps to the Symbian
kernel. That jump is the place to take over: on phone C a branch at the
kernel's entry (flash 0x321054) ran our own code about 2.6 s after power-on
[DEV]. From there a small loader copies Linux from flash to SDRAM and starts it
as ngboot does. Symbian never runs, and the flash it takes, some 20 MB, could
hold Linux and its files [HYP].

Open before that:

- **Watchdog.** Code started there was switched off 36 s after power-on, though
  it fed the watchdog (FLASHING.md 12.3). The likely cause is a sequence that
  Symbian writes to UEM register 0x16 first [HYP]; it has to be tried on a
  phone.
- **Clocks and chips** that Symbian's drivers set up and the start-up code does
  not: FBUS still ran from 13 MHz there [DEV].
- **Flashing** needs the box and Michael's OK for the phone. The security
  record in sector 0 and the permanent memory at 0x007F0000 have to stay.

## What Linux needs

1. **A machine for UPP_WD2**: Kconfig entry, device tree, memory at 0x0A000000.
   CPU support comes with `CPU_ARM925T`.
2. **Drivers to get to a shell:** interrupt controller (three banks), clock
   event and clock source (the 26 MHz timers), watchdog over the serial bus to
   the UEM, and a console: FBUS first, then the display. With the root file
   system built into the kernel, that is all.
3. **Then:** keypad and rocker, memory card with DMA, real-time clock, battery
   and charger, power off.
4. **Out of reach or a project each:** calls and data (the cellular side is
   Nokia's own code, ENOS, which runs on the same ARM and goes with Symbian),
   sound through the audio DSP, Bluetooth.

To check early:

- **Cleaning the D-cache by index.** On the N-Gage bit 31 selects the way
  [HYP] (arm920t.c). If the ARM925 code goes through the 256 lines only, it
  cleans half the cache, and memory gets corrupted now and then. The TI
  operation "clean the whole D-cache" (c7, c10, 0) is measured on the phone
  and would replace the loop.
- **The TI configuration register** (c15, c1, 0). Linux sets "transparent
  mode" there [SRC]. The emulator only stores the value; what a phone's
  ARM915T does with it is not known.
- **Restart.** The ARM925 code resets an OMAP chip by a register the N-Gage
  does not have; the N-Gage's own is 0x0C150000.

## Which kernel

Use a long-term release, 6.18 or 7.3. Linux is dropping old 32-bit ARM
platforms: they were marked in 7.3, the removal of board files follows in 7.4
and 7.5, and processors that no platform uses any more go a release later
([patch series of July 2026](https://lwn.net/Articles/1080964/),
[of September 2026](https://lwn.net/Articles/1093211/)). OMAP1, the platform
that uses the ARM925 code, is exempt from the board file removal. Neither
series says anything about ARMv4T itself. That `proc-arm925.S` is the same in
6.18 and 7.3 as in v6.19-rc8 has not been checked.

An out-of-tree port on a long-term release is the realistic aim, not mainline.

## Emulator and N-Gage QD

The emulator needed no change for the test system. For Linux expect small
additions: registers it has not seen used, and TI's `p15, 7` operations, which
it treats as undefined.

The QD should work the same way [HYP]: same ASIC family, core and memory size,
and the card way in needs no flashing. It has another display command set,
another key matrix and a peripheral bus of 34.67 MHz (HARDWARE.md), so it
needs its own device tree and display set-up. ngboot has not been tried on it.

## Suggested order

1. Run ngboot's test system on a NEM-4: settles the watchdog and the takeover.
2. Boot a minimal kernel in the emulator to a shell on FBUS.
3. Display console and keypad, then the same card in the phone.
4. Memory card driver.
5. The watchdog from the kernel's entry, then Linux from flash.
6. The QD.
