# Pulse 0.2 (N-Gage overclocker): what the emulator must reproduce

Analysis of `Pulse0.2.sis` (2005, "hwtricks (c) 2005 by zg"). Notes only;
no Pulse code is part of the emulator.

## Package

| File | Role |
| --- | --- |
| `system\apps\Pulse\Pulse.app` | UI |
| `system\apps\Pulse\hwtricks.dll` | user side; imports PHONET, ISIMSG, PNMSG, HAL |
| `system\libs\pl01.dll` | **kernel side**: imports EKERN.EXE ordinals 83, 165, 303, 332, 401, 402, 416, 419, 447, 469, 470, 488, 497 |
| `system\libs\pld01.ldd` | 76-byte stub logical device driver that jumps through a pointer: the way into supervisor mode |
| `system\recogs\PulseD.mdl` | recognizer, loaded at every boot, re-applies the setting |

## How it overclocks

`pl01.dll` carries a table of 16 presets (48 bytes each, at code offset
`0xAA8`): 24 bytes to switch it on and 24 to switch back. Each half holds a
value for the MCU DPLL, a reload value for timer 0 (the kernel's tick), a
ratio to rescale its counter by, bits for the clock control register, and the
CPU's frequency in kHz. The last two columns are worked out from what the
phone was measured to do (below): the tick should be 15.625 ms.

| Preset | DPLL | CPU MHz | Timer 0 reload | Clock register bits (divider) | Timer 0, MHz | Tick, ms |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 0x2970 | 117 | 603999 | unchanged (3) | 39 | 15.49 |
| 2 | 0x2750 | 121.33 | 625309 | unchanged (3) | 40.44 | 15.46 |
| 3 | 0x29F0 | 123.5 | 634780 | unchanged (3) | 41.17 | 15.42 |
| 4 | 0x2A70 | 130 | 507812 | 0x08018000 (4) | 32.5 | 15.625 |
| 5 | 0x2AF0 | 136.5 | 533314 | 0x08018000 (4) | 34.125 | 15.63 |
| 6 | 0x2B70 | 143 | 445339 | 0x08020000 (5) | 28.6 | 15.57 |
| 7 | 0x28D0 | 147.33 | 459249 | 0x08020000 (5) | 29.47 | 15.59 |
| 8 | 0x2BF0 | 149.5 | 466048 | 0x08020000 (5) | 29.9 | 15.59 |
| 9 | 0x2C70 | 156 | 486088 | 0x08020000 (5) | 31.2 | 15.58 |
| 10 | 0x2A70 | 130 | unchanged | 0x08020000 (5) | 26 | 15.625 |
| 11 | 0x2AF0 | 136.5 | 531155 | unchanged (4) | 34.125 | 15.56 |
| 12 | 0x2B70 | 143 | 555847 | unchanged (4) | 35.75 | 15.55 |
| 13 | 0x28D0 | 147.33 | 572641 | unchanged (4) | 36.83 | 15.55 |
| 14 | 0x2BF0 | 149.5 | 581064 | unchanged (4) | 37.375 | 15.55 |
| 15 | 0x2C70 | 156 | unchanged | 0x08028000 (6) | 26 | 15.625 |

Switched off, presets 1-9 go back to a reload of 541666 with a divider of 3,
and 10-15 to 406250 with a divider of 4, both 15.625 ms at 104 MHz. The second
is what this project's V4.03 phone runs with, so [HYP] presets 1-9 are for
older firmware, whose stock divider was 3. On the emulated V4.03 phone Pulse
offers 130 and 136.5 MHz as its first two steps, which fits 10 and 11 [run].
Presets 1-3, which leave the divider alone, would be badly wrong there: 117
MHz / 4 with 603999 makes a tick of 20.65 ms.

The values fit this DPLL calculation from the 26 MHz VCXO reference:
`f = 26 MHz x M / D`, with `M = (value >> 7) & 0x1F` and
`D = ((value >> 5) & 3) + 1`. For example, 0x2970 has M 18 and D 4,
giving 117 MHz; 0x28D0 has M 17 and D 3, giving 147.33 MHz. This decoding
fits all nine frequencies, and a phone runs at exactly those [DEV]. The
order: the DPLL value to 0x0C149000; if the preset has bits, 0x180F8000 to
0x0C120018 (clear) and the bits to 0x0C120014 (set); if it has a reload, that
to timer 0, and its counter times the ratio, at most the reload. Pulse also
swaps a kernel data pointer at `0x800004AC` (the idle function) for its own
handler while a preset is active, which goes back to the stock clock around
the idle time, and scans kernel data `0x80400000-0x8041FFF8` for a timing structure (period 15625 us, 8, 16).

## Consequences for the emulator

1. Pulse never touches hardware directly: it calls the ROM's own kernel and
   variant functions. Because the emulator runs the real ROM, those calls
   execute unchanged. The emulator only has to implement the clock-control
   and memory-controller registers they write.
2. The CPU clock comes from the guest-programmed MCU DPLL register, not a
   constant. At a DPLL transition the emulator accounts for elapsed cycles
   using the old rate and preserves fractional timer and frame phase.
3. Timers 0-4 and the peripheral bus run at the CPU's clock over the divider
   in the clock register, so the tick is right only because Pulse changes the
   reload or the divider.
4. Pulse's path into supervisor mode (loading `pld01.ldd`, which jumps
   through a pointer it patched) must behave as on the device, which it will
   when the real loader and kernel run.

## Measured on a phone

`device/ngbench/tests/clock.txt` made each of Pulse's clock and divider
settings on Michael's NEM-4 (V4.03), without Pulse itself [DEV]. HARDWARE.md,
"The CPU's clock and what follows it", has the numbers. In short:

- The phone ran at all of them, 117 to 156 MHz, for some milliseconds each.
- Timer 0 followed the CPU's clock / (bits 15-19 + 1) at every one. The timers
  have no fixed 26 MHz input: Pulse rescales timer 0 because it must.
- Bits 15-19 are that divider. An earlier version of this file took them for
  the flash clock's; memory in fact takes the same CPU cycles whatever they
  are, so it speeds up with the CPU.
- A change of clock takes 20 to 28 us until the DPLL has locked.

`device/ngbench/tests/hold.txt` then kept presets 10 to 15 for longer, with
interrupts on, the charger plugged in and no memory card in use [DEV]. Each ran
30 seconds busy, checking RAM and flash, and 10 seconds idle without an error,
a restart or a lost connection. 220 changes of clock in Pulse's order at each
preset, without waiting for the DPLL's lock, did no harm either. So these clocks
alone do not make this phone unstable, though it was seen to be under Pulse
at some speeds. Not tried yet: the memory card in use meanwhile, writes to the
flash, sound, a game.

One thing did fail: a test left bit 27 of the clock register clear, and the
memory card was gone ("drive not ready") from then on. Setting the bit
again (0x22118480 to 0x2A118480) did not bring it back [DEV]. That the bit is
the cause is likely, not proven. Presets 10 and 15 clear it for a moment at
every change, before they set it again, so [HYP] a card transfer under way
then may fail.

Every instruction and memory test of ngbench also ran at each of these clocks
(HARDWARE.md, "Every test at Pulse's clocks"): instructions, cache hits and
misses, SDRAM and flash take the same number of CPU cycles as at 104 MHz, so
they get faster exactly with the clock. Registers and on-chip RAM go by the
bus: presets 10 and 15, which keep it at 26 MHz, do not make them faster.

Timer 0 is the only timer Pulse corrects. Under presets 4-9 and 11-14 the
event timer (timer 1) and the busy wait (timer 2) run fast by the timer
column / 26 MHz, up to 44 %, so [HYP] short waits and timeouts end early.
Presets 10 and 15 keep every timer right.

## In the emulator

Pulse 0.2 runs from a card folder, if the paths in a copy of Pulse.app are
changed from C: to E: (it is meant to be installed on C:) [run]. Set to 130
MHz the emulated CPU runs at 130 MHz and the kernel counts 63.99 ticks a
second; at 136.5 MHz 64.25, 0.4 % fast, as preset 11's reload gives.

`run --cpu-mhz N` sets such a speed without Pulse, from the phone's start and
also while it idles (docs/USAGE.md, "CPU speed").

## Kernel functions Pulse calls

Pulse's EKERN imports resolve to these kernel functions:

| Ordinal | Function |
| --- | --- |
| 83, 332 | `ImpHal::DisableIrqsToLevel2`, `ImpHal::RestoreIrqs` |
| 401, 402 | `TNgage::SetRegister16`, `TNgage::SetRegister32` (write a register at 0x58000000 + offset) |
| 416, 447 | `TNgage::SetTimerCounter`, `TNgage::TimerCounter` |
| 419 | sets a timer's reload (+18); named `TNgage::SetTimerPostScaler` here before, which was wrong |
| 469 | `Arch::Variant` |
| 470 | `Plat::WaitAtLeastAMicroSecond` |
| 165, 303, 488, 497 | `DLogicalDevice` members (it is a logical device driver) |

So Pulse's register numbers 0x00120014 and 0x00120018 are offsets in the
peripheral window: physical 0x0C120014 / 0x0C120018. They are one clock
control register: 1s written to the first set bits, 1s written to the second
clear them (see ACCURACY.md, "Clock register pair"). The memory card's clock
is in bits 7-10 of the same register, which Pulse's values leave alone. Pulse
writes them, and timer 0, with interrupts held off.
