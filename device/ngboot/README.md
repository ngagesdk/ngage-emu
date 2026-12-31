# ngboot

Starts another system on an N-Gage (NEM-4) from the memory card, with Symbian
as the boot loader. On an N-Gage QD it should do the same with `qd.bin`; that
has not been tried. It is the first step towards Linux on the phone
(docs/LINUX.md). **Nothing is written to the phone's flash**: switching the
phone off and on brings Symbian back.

**It has started Linux on a phone (NEM-4, V4.03) from the memory card.**

## How it works

1. `ngboot.exe` loads `E:\ngboot\image.bin`, or `qd.bin` if the phone is not a
   NEM-4 (at most 720 pages, 2.8 MB), into a
   global chunk, writes its driver to the card's `E:\System\Libs\`, closes its
   log, waits 2 s so that the card is at rest, and loads the driver. The
   driver is built like ngpeek's (device/ngpeek), so the kernel calls
   `ngbootk.dll` in supervisor mode.
2. That turns interrupts off, stops the DMA channels, and copies a small
   routine to the on-chip RAM (0x0C0042A0), which it maps at its physical
   address.
3. The routine cleans the D-cache, turns MMU and caches off, looks up the
   physical page of each of the image's pages, and sorts them to 0x0A008000 by
   swapping, since they may lie in one another's place.
4. It jumps there with r0 = 0, r1 = 0xFFFFFFFF, r2 = 0, MMU and caches off and
   interrupts masked, as the ARM Linux boot protocol asks of a boot loader. A
   kernel needs its device tree appended.

If the last 16 KB of the image have the bytes `NGT1` at a multiple of four and four
zero bytes after them, ngboot puts Symbian's date and time there first: seconds
since 1970, the high byte first. In Linux' device tree that is
`nokia,start-time` in `chosen`.

Symbian is gone from then on, and all its interrupt sources are off. Two
watchdogs run on, which the new system has to feed:

- the ASIC's: 0x28 to 0x0C150006, as Symbian writes it every 2.9 s; without it
  the phone restarts some seconds later;
- the UEM's: 0x20 to UEM register 0x12, in an 8-bit frame, more often than
  every 36 s, or the phone switches off.

It stops without doing anything if the image is missing or too large, or if the
phone is neither a NEM-4 nor has the QD's ASIC revision (0x0C14B000 reads 1xxx);
see `E:\ngboot\log.txt`. A log that ends with "starting" means the image was
started.

## Autostart

`SharedDataServer.exe`, the same program built a second time, goes to
`E:\System\Programs\`. Starter runs it early in the phone's start-up in place of
the ROM's program of that name; how that works is in device/ngreset. The image
then starts by itself. It starts the ROM's program instead, and Symbian comes
up as usual,

- while a key is held, other than the power key;
- once, if there is a file `E:\ngboot\symbian.txt`, which it deletes;
- if the image does not start for one of the reasons above.

A card has room for one such program: ngreset's uses the same name. So that both
can be on a card, the build also makes `repair.exe`, from ngreset's source. It
goes to `E:\ngboot\`, and the autostart runs it first if there is a file
`E:\ngreset\armed.txt`. PhantomOS's Repair writes that: "save" to copy the files of
C: to `E:\ngreset\C` and then wipe C:, "only" to copy them and no more.
It does so on a NEM-4 only.

## The test system

`payload/` is a small program to put in the kernel's place. It checks its own
1.2 MB for pages in the wrong place, tests the rest of the SDRAM, shows color
bars, and feeds the watchdog. The strip at the bottom of the screen is green
if all was well and red if not, and turns black from the left, two columns a
second. The same is reported in words over the FBUS port. It knows the NEM-4's
screen and bus clock only.

## Build and run

```
cmake --preset ngage-release
cmake --build out/build/ngage-release
python payload/build.py out/payload
```

In the emulator, with a card folder that has the image at `ngboot\image.bin`:

```
ngage-emu run --fbus --app out\build\ngage-release\ngboot.exe card
```
