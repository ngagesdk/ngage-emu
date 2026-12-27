# ngbench

Measures instruction timings and checks instruction results **in supervisor
mode, with interrupts off, on a real N-Gage**, so that ngage-emu's CPU and
memory timing comes from the hardware. It uses ngpeek's way into the kernel
(a stub logical device driver that imports a DLL; see `device/ngpeek`), but
returns its results through a global chunk instead of a timing channel.

## How it works

1. `ngbench.exe` reads the tests from `E:\ngbench\bench.txt`, or, if there is
   no memory card, from `D:\ngbench\bench.txt` (the RAM drive), and puts the
   results next to it. For each test
   it writes a small function into a global chunk: it loads r0-r12 from the
   test's values, runs the setup code, then loops the body (copied
   `copies` times) `iters` times, and finally stores r0-r12 and the CPSR.
   `User::IMB_Range` makes the code visible to instruction fetches.
2. It loads the driver (`NGBENCH.LDD`, which imports `NGBENCHK.DLL`), which it
   puts on the memory card, so that nothing is written to the phone's flash;
   without a card it goes to `C:`. The
   kernel calls the driver's factory function in supervisor mode (it runs
   in undefined mode, CPSR `0x1B`). For each job the DLL turns interrupts
   off, opens every domain, reads timer 0's counter (26 MHz, counting
   down), calls the test's function, reads the counter again and puts the
   CPSR and the domain register back. The factory returns NULL, so the
   load ends with `KErrNoMemory` and the kernel unloads the driver.
3. Each test runs with `iters` and with `2 x iters` iterations, three times
   each, interleaved, and finally once with one iteration for the
   registers. `E:\ngbench\results.txt` gets, for each test, the six tick
   counts (`T` lines) and the registers after the single iteration (`R`
   lines).

One loop iteration takes `(min ticks(2 iters) - min ticks(iters)) / iters`
timer ticks, so the setup and the call cancel out. A tick is as many cycles as
bits 15 to 19 of the clock control register plus 1, which the log shows and
`analyse.py` goes by: 4 on a NEM-4 and 3 on an N-Gage QD, both at 104 MHz
(MCU DPLL `0x2213`). A loop of 32
NOPs measures 36.00 cycles per iteration (32 + SUBS + a taken BNE).

Most tests write nothing to hardware but the kernel's spare timers. The
exceptions: `flashid.txt` writes the ID command to the flash chips; `--speeds` writes the DPLL and the clock register for any test; `clock.txt` writes the CPU's DPLL and the clock register, up to
an overclock of 156 MHz, and puts them back; `adc.txt` and `volt.txt` start conversions, and
`volt.txt` writes UEM register 0x09 as the firmware does;
`hold.txt` keeps such clocks for up to 30 seconds;
`dma3.txt` starts DMA channels; `periph.txt` writes registers with the values
they hold. The tests run in kernel mode with
interrupts off: a test that faults (an unaligned access: CP15 control A is
set), touches lr or sp, or runs for more than one timer period (15.6 ms)
restarts the phone. The log names the test that was running.

## Build and run

```
cmake --preset ngage-release
cmake --build out/build/ngage-release
python tests/mkbench.py tests/cpu.txt bench.txt
ngage-link put bench.txt E:\ngbench\bench.txt
ngage-link run out/build/ngage-release/ngbench.exe
ngage-link get E:\ngbench\results.txt
python tests/analyse.py results.txt
```

`NGAGESDK` must point at the ngage-toolchain checkout. `mkbench.py`
assembles the tests with the toolchain's `llvm-mc`; a third argument starts
the list at the named test (to go on after a test that restarted the
phone).

A `bench.txt` in `D:\ngbench`, the RAM drive, is taken first, and the results
are written next to it. Tests of the memory card need that: results cannot be
written to a card a test has just used behind the driver's back.

## Test files

```
name copies iters [rN=value ...] :: setup; setup :: body; body
```

`copies` and `iters` are decimal, register values hex. `B+offset` is an
address in a 128 KB scratch buffer in the chunk (cacheable, write-back),
`L+offset` one in the test's own loop (`L+4` is the loop's SUBS, for loads
into PC). `iters` 0 runs the test once, with one iteration, for code that
changes itself. The body may use r0-r12, not sp or lr. llvm-mc leaves a BL
to a label for the linker, so write one as a `.word`; `mkbench.py` refuses
code that needs relocating.

`mkbench.py --speeds tests/speeds.txt tests/cpu.txt bench.txt` makes a list in
which every test runs at each clock in `speeds.txt`:

```
speed LABEL DPLL BITS
```

`DPLL` is the MCU DPLL's value, `BITS` bits 15 to 19 of the clock control
register and `LABEL` MHz/divider, which the test's name ends in
(`nop@156/6`) and from which `analyse.py` works out the cycles. The driver sets
the clock before each run and puts it back after it, all with interrupts off, so
no other code runs at it. `hold` tests do not use this.

A test whose name begins with `hold` is another kind. Its setup runs once,
then the program stays at what that set up for `copies` milliseconds in user
mode with interrupts on, and then its body runs, which has to put everything
back. `iters` 1 keeps the CPU busy meanwhile, writing and checking 64 KB of RAM
and summing 128 KB of flash; 0 leaves it idle. No file is written in between.
The `H` line has the rounds, those with an error in RAM or flash, and the
kernel's ticks.

`tests/cpu.txt` to `cpu8.txt` are the tests behind the measurements in
docs/HARDWARE.md ("CPU and memory timing"): instructions in `cpu` to `cpu3`,
the memory system in `cpu4` to `cpu8`; `cpu9` and `cpu10` further instruction forms and the D-cache's replacement; `timers.txt`, `timers2.txt` and `timers3.txt` the ASIC's timers. `cpu11` has MRC and TLB
misses, `cpu12` memory without the caches, `cpu13` what the D-cache holds (with DMA too) and how the TLBs and caches replace entries, `cpu14` more on that, `periph` peripheral writes, `bus` when the core goes on after one (for `--speeds`, at several dividers), `clock` what follows the
CPU's clock, `hold` whether the phone is stable at other clocks, `adc` and `volt` the UEM's converter and `dma3` the DMA controller (`dma2` was wrong, see its comment). All have been run on a phone. `dma4`, the DMA controller's steps and widths, ran on an N-Gage QD only.

All also ran on an N-Gage QD, `hold` and `flashid` in versions of its own. Its
clock is 104 / 3, so it has lists of its own: `speeds_qd`, `busspeeds_qd`,
`hold_qd` (`hold` would leave a QD at 104 / 4) and `flashid_qd`. The QD restarts
after `flashid_qd` and when `hold_qd` keeps 156 MHz. With V4.10 the memory
controller is at 0x59A00000 in place of 0x59E00000: `memctl_ldr` in `cpu2`
restarts or hangs the phone otherwise. `cpu7` calls a function in the ROM by its
address: for the QD with V4.60 or V4.10 use 0x5032251C in place of 0x50328428. `qdregs` and `qdflash`
are for the QD only.

The memory card's tests are C (`mmcbench.c`), one operation to a test;
`mkmmc.py` compiles them into a list for `mkbench.py`. `reads` and `clocks`
only read the card. `writes` puts blocks of your own file
`E:\ngbench\WTEST.BIN` back with the data they hold, and nothing if a block
holds anything else; copy the card's files to the PC first all the same.
A read of timer 5 takes 153 us: wait for a number of reads, never for one value of its counter.

## In the emulator

The program also prints each line of its results with `RDebug::Print`
("ngbench: ..."), so the same tests run inside the emulator, from a card
folder holding `ngbench\bench.txt` (from `mkbench.py`):

```
ngage-emu run --headless --app out/build/ngage-release/ngbench.exe <card folder> --cycles 9000000000
```

About 180 tests fit in 16 billion cycles.

Strip the `[info] [guest] ngbench: ` prefix from the log's lines and
`tests/analyse.py` reads them as a results file, to compare test by test
with the phone's.
