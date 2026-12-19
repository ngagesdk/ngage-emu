# ngpeek

Reads processor state and memory **in supervisor mode on a real N-Gage**, so
that ngage-emu is built from measured facts. It only reads; it never writes
to hardware.

## How it works

1. `ngpeek.exe` writes two files to `C:\System\Libs\`: `NGPEEKK.DLL`, the
   code that reads, and `NGPEEK.LDD`, a stub logical device driver that
   imports it (the two-part layout of drivers built with the original
   Symbian tools; `cmake/make_ldd.py` writes the stub). The request, the
   list of address ranges, is patched into the stub.
2. It loads the driver with `User::LoadLogicalDevice`. The EKA1 kernel calls
   the stub's factory function in supervisor mode, which hands the request
   to `NGPEEKK.DLL` and returns NULL, so the load ends with `KErrNoMemory`
   (-4) and the kernel unloads the driver.
3. That code runs in the file server's context with the kernel's own copy
   of the DLL, where nothing it writes is visible to the program. So it
   answers with time: each load reads one word and spins for a time that
   encodes 4 of its bits. The program calibrates the shortest and longest
   spin first and then decodes 8 loads per word, about 3 seconds a word.
4. `ngpeek.exe` writes everything to `E:\ngpeek\ngpeek.txt`, and the largest
   timing error at the end (above 30 % of a step, single values may be off).

The log is flushed before every word. If a range is not mapped, the kernel
takes a data abort and the phone restarts; the last word in the log shows
how far it got.

## Build and run

```
cmake --preset ngage-release
cmake --build out/build/ngage-release
ngage-link run out/build/ngage-release/ngpeek.exe
ngage-link get E:\ngpeek\ngpeek.txt
```

`NGAGESDK` must point at the ngage-toolchain checkout (`ngage-env.bat` sets it).

## Choosing what to read

It always reads the CPSR and the CP15 registers. Without
`E:\ngpeek\ranges.txt` it also reads a few words the kernel keeps mapped:
the vectors at `0x0` (the vectors are low: CP15 control has V clear;
`0xFFFF0000` is not mapped and restarts the phone), the start of kernel
data at `0x80000000`, the on-chip RAM at `0x58004740` where the bootstrap
identified the flash chips, and the clock pair at `0x58120014`. To read
more, put a ranges file on the phone:

```
# address  length  [width 1|2|4]
00000000   20
80000000   10
58149000   10      2
```

```
ngage-link put ranges.txt E:\ngpeek\ranges.txt
```

A width from `10` on is a chunk size instead: each result word is then the
sum of the 32-bit words of one chunk, to compare large areas with a file
(`50009000 11AC000 100000` sums the ROM in 1 MB pieces; a 1 MB sum takes
about one timing step itself, so subtract 1 from every nibble, or use
64 KB chunks).

A line `dump ADDRESS LENGTH [WIDTH]` (WIDTH 1, 2 or 4 bytes per read, 4 if left out) copies memory instead, fast: the kernel side
copies 256 KB at a time into a global chunk, and the program writes each
piece to `E:\ngpeek\dumpNN.bin` (NN counts the pieces). A file with only
dump lines reads no words. Fetch the pieces with `ngage-link get`, then
join them in order. A line `wait MILLISECONDS` (hex, maximum `20C49B`) pauses
after the preceding dump; the log timestamps can then measure changes between
repeated reads in one run. A line `userafter MILLISECONDS` after a dump or walk
runs synchronous `User::After` on a worker thread while the main thread captures
memory, then waits for that call to finish. Its duration is 1..`20C49B` ms; use
a duration long enough to keep the request pending through the capture. A line
`walk HEAD MAX_NODES` takes a bounded snapshot of a circular kernel queue in one
supervisor-mode copy. It records the head's four words and each node's address,
next link, previous link, and delta. `HEAD` must be the aligned sentinel object
in `0x80000000..0x80FFFFFF`, not a global
variable containing its address. At most `20` nodes (hex, 32 decimal) are
followed, and invalid links or truncation are reported. Use this only for a
known, mapped queue head; the operation reads RAM and does not write to the
queue. A line `hold MILLISECONDS` (hex, maximum `20C49B`) after a dump or
walk line schedules an ordinary kernel `RTimer::After` request before the
capture runs. `holdat MILLISECONDS` instead schedules an absolute `RTimer::At`
request that far after current UTC time. `holdinactivity SECONDS` schedules a
kernel `RTimer::Inactivity` request (seconds, maximum `20C49B`). `holdlock SPEC`
schedules `RTimer::Lock` with the enum selector `1..C` (hex), corresponding to
`EOneOClock` through `ETwelveOClock`; these names are not wall-clock hours. The
directives do not write timer registers directly; they submit requests through
the public API so its kernel path can be observed. The log records the request
status after scheduling and after the capture; `-2147483647` means
`KRequestPending`.

Up to 32 ranges and 32 KB in total; at about 3 seconds a word, keep them short. Reading device registers can have side
effects (some clear on read), so new ranges are added only after the page
tables from the first run show they are mapped.
