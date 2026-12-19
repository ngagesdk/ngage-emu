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
`0xAA8`). Each preset holds a 16-bit clock-control value, the resulting CPU
frequency in kHz, two scaling ratios, and two memory-controller settings:

| Clock value | CPU kHz | Memory setting |
| --- | --- | --- |
| (stock) | 104000 | |
| 0x2970 | 117000 | |
| 0x2750 | 121333 | |
| 0x29F0 | 123500 | |
| 0x2A70 | 130000 | 0x08018000 |
| 0x2AF0 | 136500 | 0x08018000 |
| 0x2B70 | 143000 | 0x08020000 |
| 0x28D0 | 147333 | 0x08020000 |
| 0x2BF0 | 149500 | 0x08020000 |
| 0x2C70 | 156000 | 0x08020000 |

The values decode as a DPLL setting on the 13 MHz reference:
`f = 6.5 MHz x M`, with `M = (value >> 7) & 0x1F` (16 gives the stock
104 MHz), and bit 5 *clear* adding a factor 4/3 (so 0x28D0 = 17 x 6.5 x 4/3
= 147.33 MHz). This decoding fits all nine presets but is inferred, not
documented. The value is passed, together with the identifier `0x00149000`,
to an imported kernel function; the memory settings go with identifiers
`0x00120014` / `0x00120018`. Pulse also swaps a kernel data pointer at
`0x800004AC` for its own handler while a preset is active, and scans kernel
data `0x80400000-0x8041FFF8` for a timing structure (period 15625 µs, 8, 16).

## Consequences for the emulator

1. Pulse never touches hardware directly: it calls the ROM's own kernel and
   variant functions. Because the emulator runs the real ROM, those calls
   execute unchanged. The emulator only has to implement the clock-control
   and memory-controller registers they write.
2. The CPU clock comes from the guest-programmed MCU DPLL register, not a
   constant. The emulator derives its rate from the 26 MHz reference and the
   documented multiplier/divider fields. At a DPLL transition it accounts for
   elapsed cycles using the old rate and preserves fractional timer/frame
   phase. Timer input rates remain fixed in the current model; whether the
   timer hardware itself changes rate under Pulse overclocking still needs a
   controlled measurement on a real phone.
3. Memory wait states must come from the memory-controller registers, so a
   preset that changes them changes memory timing.
4. Pulse's path into supervisor mode (loading `pld01.ldd`, which jumps
   through a pointer it patched) must behave as on the device, which it will
   when the real loader and kernel run.

Next step: run Pulse on a real phone at stock and overclocked settings, then
measure the timer 0 and timer 1 periods before and after each transition.
This will establish whether their input clocks track the MCU DPLL or whether
Pulse rescales timer counts to preserve their wall-clock periods.

## Kernel functions Pulse calls

Pulse's EKERN imports resolve to these kernel functions:

| Ordinal | Function |
| --- | --- |
| 83, 332 | `ImpHal::DisableIrqsToLevel2`, `ImpHal::RestoreIrqs` |
| 401, 402 | `TNgage::SetRegister16`, `TNgage::SetRegister32` (write a register at 0x58000000 + offset) |
| 416, 447 | `TNgage::SetTimerCounter`, `TNgage::TimerCounter` |
| 419 | `TNgage::SetTimerPostScaler` |
| 469 | `Arch::Variant` |
| 470 | `Plat::WaitAtLeastAMicroSecond` |
| 165, 303, 488, 497 | `DLogicalDevice` members (it is a logical device driver) |

So Pulse's register numbers 0x00120014 and 0x00120018 are offsets in the
peripheral window: physical 0x0C120014 / 0x0C120018, the pair the kernel
also writes together. With interrupts held off, Pulse rewrites them and
then rescales the ASIC timers (counter and post-scaler), so that system
time keeps running at the right rate at the new clock. This indicates the timers are
clocked from the changed clock, so the emulator should derive
both the CPU and the timer rates from these two registers.
