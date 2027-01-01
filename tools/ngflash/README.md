# ngflash

Our own flasher for the N-Gage (NEM-4), and in part the N-Gage QD (RH-29), on a
SarasSoft UFS3 / Twister box. It does
not use UFS: it talks to the box through the FTDI driver that is already
installed for it (or through WinUSB) and needs only Nokia's own files. Written from a USB capture of UFS DCTxBB5 2.0.3
and UFS's unpacked code; the protocol is described in
[docs/FLASHING.md](../../docs/FLASHING.md), sections 8 and 9.

## Tools

These Python tools are for a real NEM-4 on a Twister (UFS3) box:

| Tool | Does |
|---|---|
| `ngflash.py` | flash firmware, `format` drive C:, read `msid`/`faid`, restart in `normal` mode, `diag` how far the phone starts |
| `ngdump.py` | read the phone's PM and drive C:; `cdrive` makes a clean C: from the emulator |
| `fwtool.py` | unpack and repack firmware files, extract and rebuild drive Z: |
| `romdump.py` | rebuild a phone's firmware from what [ngromdump](../../device/ngromdump/README.md) copied to its memory card, with no flash writes and no box |

ngflash and ngdump show short steps and progress on screen; `-v` shows every detail, which their log files always keep.

## Status

- `probe` (tested on the real box, 2026-12-21): switches the phone on in
  service mode, boot ROM hello, uploads Nokia's secondary loader (w2_2nd.fia
  or w3_2nd.fia with the MCU file's CB block; byte for byte what UFS sends)
  and reads the flash chip report. Writes nothing.
- `msid` (tested 2026-12-21): probe, then uploads s2_amd_b.fia with a correct
  chip table, sends the MCU file's D3 signature (message 17), reads the
  phone's MSID (message 16) and prints the decoded MSID and the FAID. Writes
  nothing.
- `faid` (offline, no box): prints the FAID for one or more MSIDs.
- `erase` (tested on a dead phone 2026-12-21, all 143 steps OK including chip
  2): msid, then the FAID (message 1B) and the erase of the image's flash
  areas (message 12, in UFS's 128 KB steps). It destroys the firmware: for
  dead phones only. Without --yes-erase it only lists the steps.
- `flash` (block format decoded from UFS; a dead phone, MCU + PPM,
  2428 blocks, about 8 minutes, BOOTS again 2026-12-21 after the P_Data step): msid, FAID, then file by file the erase of
  its flash areas and the programming of its 0x14 blocks (box command 7D).
  Then the P_Data step (message 18) that UFS sends after the last block;
  without it the phone stays dark. For dead phones only. Asks yes first.
- `finish`: only the P_Data step, for a phone flashed without it.
- `diag` (writes no flash, presses no key): checks over FBUS how far the
  firmware starts (start-up frames, mode, ENOS's servers in local and
  normal mode, the UEM ADC readings such as VBAT, BSI and battery
  temperature, restart into normal mode, no restart for --watch s), OK or
  FAIL per step; --flash adds probe's boot ROM, loader and flash chip
  checks. It cannot see the screen or Symbian (docs/FLASHING.md 12.11).
- `normal` (writes no flash): powers the phone on through the box, reads
  its mode over FBUS and, if it is not normal, sets normal mode, which is
  what UFS's "Reboot in Normal Mode" does. The phone restarts and is left
  running. A phone on the box starts in local (service) mode, which never
  starts the user interface (docs/FLASHING.md 12.9).
- `format`: erases the C: drive, flash 0x02400000-0x027FFFFF (until
  2026-12-22 it stopped at 0x027EFFFF and left C:'s last block). All files
  on C: are lost; the firmware and the PM are left alone. The phone formats
  an erased C: at the next start only when its PM holds start-up reason 105
  (item 0xD4/3); a dead phone's PM did not, and it stopped at a white
  screen (docs/FLASHING.md 12.6). Then write a formatted C: instead:
  `ngdump.py areaimage` (below). UFS's own "Format User Area" asks the
  running phone to format over FBUS (FLASHING.md 12.8).

## N-Gage QD (RH-29)

Add `--qd`, or give the QD's MCU file with `--mcu`. It needs `w3_2nd.fia`,
`w3_amd.fia`, `RH2946.0C1` and `RH2946.0S5`, in `NEM-4` or a folder `RH-29`
next to it. A file for the other model is refused once the boot ROM has said
which phone it is.

    py ngflash.py msid --qd

- `probe` and `msid` work on a QD (tested 2027-01-01) and write nothing.
- `flash` was run on one dead QD (2027-01-01): without an error, and its
  firmware starts again, on its own battery too once it had a clean C:,
  but it still hangs after a while. PhantomOS does so on it too, so most
  likely its hardware is at fault (owner's report).
  `erase` and `format` have not been run on a QD.

      py ngflash.py flash --qd --ppm RH2946.0S5

- All three stop before the first erase if the phone has a flash chip that the
  algorithm does not know. The QD tried has a Spansion S29NS064J (0001 277E),
  which `w3_amd.fia` does not list; ngflash adds it to the list it sends
  (docs/FLASHING.md, section 15).
- `flash` with the MCU file also erases drive C:, which lies inside its
  areas (0x02400000-0x027FFFFF), and the QD then restarts over and over in
  normal mode. Write a clean C: after it, made as in the next section from
  the QD's two files:

      py ngdump.py cdrive --mcu RH2946.0C1 C:\temp\clean-c qd_c_clean.0C1
      py ngflash.py flash --mcu qd_c_clean.0C1

- `diag` judges by a NEM-4's timing and servers, so a QD fails some of its
  checks without a fault.
- Of `ngdump.py` only `cdrive` takes a QD's files. `fwtool.py` unpacks and packs the QD's
  files; `extract` and `build` do not take them.

## A phone with a white screen

A NEM-4 whose drive C: will not mount (damaged, or erased by `ngflash
format`) starts to a white screen and stays there: ENOS formats an
unmountable C: only when its PM holds start-up reason 105 (item 0xD4/3),
and a phone's PM need not (docs/FLASHING.md 12.12). Phone C was revived
this way on 2026-12-22: it now starts and asks for the PIN.

1. Make a clean C: with the emulator, in a data folder of its own (never
   the one you play with), from the same firmware files the phone has
   (the MCU file and its PPM, e.g. nem440.3c1 and nem440.326). The first
   boot of a fresh install formats C:; two presses of the left softkey
   confirm the time and date and reach the idle screen:

       $env:NGAGE_EMU_DATA = "C:\temp\clean-c"
       ngage-emu install C:\path\to\nem440.3c1 C:\path\to\nem440.326
       ngage-emu run --headless --modem off --network off --cycles 16000000000 --press 12000000000 "left softkey" --press 13000000000 "left softkey" --screenshot C:\temp\clean-c\idle.bmp

   The screenshot should show the idle screen. The run leaves C: in
   C:\temp\clean-c\FLASH-CHANGES.BIN.
2. Turn it into a file for ngflash (offline; --raw also keeps the 4 MB
   image):

       py ngdump.py cdrive C:\temp\clean-c c_clean.3c1

   It refuses a folder whose C: is not formatted yet.
3. Write it (box and phone as for `flash`):

       py ngflash.py flash --mcu c_clean.3c1

   This erases and programs only 0x02400000-0x027FFFFF; the firmware and
   the PM are left alone. Then start the phone from its own battery: the
   white screen is gone if C: was the fault. On the box it starts in local
   mode and shows no user interface (docs/FLASHING.md 12.9).

The image holds files the firmware copies from drive Z: (Nokia's), so keep
it to yourself. It holds no IMEI, Bluetooth address or SIM data (checked
for phone C's image).

## ngbox: an open stand-in for the box (in progress)

`pico/` is firmware for a Raspberry Pi Pico that answers the box commands
ngflash uses, over a USB serial port (`--backend pico`), with the NEM-4
cable on an RJ45 breakout and an LDO for the phone's supply. The PC side
is tested; the phone side waits for one logic-analyser recording of the
Twister's wires. Wiring, parts, power and the capture plan:
docs/PICO-BOX.md.

## romdump: a phone's firmware from its memory card

A way to read a phone's firmware that writes nothing to its flash and
needs no box, for a phone whose firmware has no other copy.
`device/ngromdump` is a Symbian program that the phone starts from the
memory card at boot (nothing is installed) and that copies the firmware
to the card. How it works and what it covers: docs/FLASHING.md,
section 13.

Card (FAT, at least 32 MB free; the CI release has it as `ngromdump.zip`,
or build both, device/ngromdump/README.md):

    \system\recogs\ngromdump.mdl
    \ngromdump\ngromdump.exe
    \ngpeek\ngpeek.exe

ngromdump copies the main ROM and the language pack in user mode, then
runs ngpeek, which copies ENOS's window (flash 0-5 MB, the part user mode
may not read) in supervisor mode, its driver loaded from the card. One
boot reads every page of the firmware files' areas.

1. Switch the phone off, put the card in, switch it on and leave it on
   (at the idle screen, or at "Insert SIM card": it needs no SIM) for
   10 minutes.
2. Switch the phone off before taking the card out.
3. On the card, `\ngromdump\done.txt` means it finished; `log.txt` ends
   with "ngpeek: result 0" and "all done". Copy the `\ngromdump` and
   `\ngpeek` folders to the PC, side by side.
4. Then:

       py romdump.py assemble <copied folder> flash.bin --mcu nem440.3c1 --ppm nem440.326

   It checks each 64 KB against the CRC-32 the phone logged, places every
   page at its flash address and reports how many pages of each MCU and
   language pack area were read (--mcu/--ppm: the files whose areas to
   check, V4.03's by default), whether the two views of chip 0 agree, and
   the sizes in the ROM headers. It takes ngpeek's dump from the `ngpeek`
   folder next to the given one (or `--peek FOLDER`). It then checks the
   bootstrap's own ROM check MD5s (sector 0, 0x8F00) against the image:
   both match only if every byte they cover was read right. Pages of the
   coded area read through chip 0's alias come out coded (the flash holds
   them so); they are left out of the image, which holds the plain form.
   A log whose last run has no "all done" gets a warning.
5. To make flashable files of it, give a released pair of the same
   layout as a pattern:

       py romdump.py files flash.bin out --mcu nem434.7c5 --ppm nem434.740

   The files hold the dump in the pattern's C8 areas (an area grows where
   the ROM checks cover more), coded as the flash holds it, with the
   pattern's header fields, D3 and Bluetooth block, and no block for the
   security record. It checks that they unpack to the image again. The
   pattern's D3 has worked (docs/FLASHING.md, section 13); try the files
   in the emulator (`ngage-emu install out`) before any phone.

   Steps 4 and 5 in one, from the copied card folders to the files:

       py romdump.py assemble ngromdump flash.bin --mcu nem434.7c5 --ppm nem434.740 --files out

   It makes the files only when the dump is complete and both ROM check
   MD5s match. Tested: the emulator's V4.03 card dump with nem440's files
   as the pattern gives a language pack byte-identical to nem440.326 and
   an MCU file that differs only in sector 0 (the phone keeps the
   language pack's; flashed after the MCU file, it wins). A V3.46 dev
   unit's dump with V3.47's files as the pattern gave a pair that runs on
   a retail NEM-4.

The card starts the dump once: `ngromdump.exe` writes `started.txt`
before anything else and `done.txt` at the end, and the recognizer starts
nothing while either is on the card, so a dump that a restart cut short
does not start again by itself. To run it again, keep a copy of
`log.txt`, delete `started.txt`, `done.txt` and the `.bin` files on the
card (keep `ngromdump.exe`) and everything in `\ngpeek` but `ngpeek.exe`,
and boot again. Taking the card out (or
deleting `\system\recogs\ngromdump.mdl`) disables it completely: nothing
is copied to C: and no setting changes.

Without `\ngpeek\ngpeek.exe` on the card, ngromdump tries ENOS's window
from user mode, which stops after 64 pages, and the dump lacks flash
0x17000-0x316FFF (V4.03).

Run it twice and compare, to rule out a bad read:

    py romdump.py assemble run1 flash1.bin
    py romdump.py assemble run2 flash2.bin --compare flash1.bin

The dump and the image hold the phone's own data (sector 0's security
record, the PM): keep them private.

## ngdump: read the PM and drive C:

    py ngdump.py run --ppm nem440.303 --out dump
    py ngdump.py run --ppm nem440.303 --out dump --area c

(tested on a dead phone 2026-12-22: PM, 0x770000 and C:, no checksum
errors). The flash loader has no read command we know, so ngdump
runs our own code on the phone (dumper/dumper.S): it writes three flash
sectors (0x0, 0x320000, 0x046B0000) so that the kernel's entry jumps to the
dumper, powers the phone on through the box and reads what the dumper sends
out of FBUS, which the box passes straight through. The phone switches
itself off 36 s after power-on, which gives about 260 KB a round of about
65 s; ngdump moves the start address on and goes again until every block is
there. At the end it writes the three sectors back from the MCU and PPM
files, so the phone must have the firmware of those files (`restore` does
only that step). The folder given with --out keeps the blocks and the raw
captures, so a run can be stopped and started again; one file per area
(pm.bin, 770000.bin, c.bin) plus a .have file that marks the blocks
already received. Areas: pm (ENOS's permanent memory, 0x007F0000, 64 KB),
770000 (0x00770000-0x007EFFFF), c (the whole C: drive, 0x02400000-
0x027FFFFF, 4 MB), or START-END in hex within 0x00700000-0x007FFFFF or
0x02400000-0x029FFFFF. Default: pm. The PM belongs to the one
phone it came from (IMEI, calibration): keep it private.

`py ngdump.py areaimage --at 02400000 c.bin c.3c1` turns a raw 4 MB C:
image (from a dump, or from the emulator after its first boot) into a
file that `py ngflash.py flash --mcu c.3c1` writes: it erases
0x02400000-0x027FFFFF and programs the parts that are not empty. Any
whole 64 KB sectors can be written this way, so a dump can go back to the
phone it came from.

If ngflash reports "box answered 0872" for the first block, the box is
stuck: unplug and replug it (or reset its USB port), then run again.

Details: docs/FLASHING.md section 12.

## MSID and FAID

The FAID is no longer taken from a UFS log: faid.py computes it from the
MSID the phone reports, ported from UFS's own routine (a 96-bit, 11-round
block cipher, run twice). It reproduces UFS for both known phones and
for random MSIDs (checked by running UFS's code in an emulator). So erase
and flash need no --msid or --faid. If they are given anyway, they
are checked against the phone and against each other before anything is
written, and the command stops on any mismatch.

## One-time setup (Windows 11)

1. Python 3 from python.org (64-bit is fine).
2. For WinUSB (the box after Zadig): `py -m pip install pyftdi libusb-package`.
   With the box's own FTDI driver nothing is needed. The box is opened by its
   name "UFS3 SarasSoft", so other FTDI devices are not touched. Close UFS
   first: only one program can open the box.
3. Nokia files: nothing to do if UFS and the NEM-4 files are in their usual
   folders (see Run). Otherwise copy w2_2nd.fia, s2_amd_b.fia (and w3_2nd.fia
   for a phone whose ASIC ID is not 0082)
   (from UFS's Phoenix\FLASH), nem440.3c1 and the PPM files into a NEM-4
   folder next to ngflash.py, or name any folder with --dir.

## Run

Phone on the flash cable, UFS closed, then from the ngflash folder:

    py ngflash.py msid
    py ngflash.py flash --ppm nem440.303

No paths are needed. ngflash looks for the Nokia files itself, in this order:
the folder given with --dir, the NEM-4 folder next to ngflash.py, then the
Phoenix folders (FLASH and Products\NEM-4) of UFS in
Downloads\SarasSoft\UFS\Phoenix, C:\Phoenix and Program Files\Nokia\Phoenix.
With --verbose it prints which files it uses. --files, --mcu and --ppm still
take full paths for a single file from elsewhere.

The box is opened with the FTDI driver if it is installed, otherwise with
WinUSB (after Zadig), so --backend is not needed either.

erase, flash, format and finish ask before anything is written; answer y.
The --yes options skip the question (for scripts).

`py ngflash.py faid <MSID>` prints the FAID for an MSID without the box.

On screen every command shows short steps, a progress bar for the long
phases (erasing and programming in KB, with speed and time left) and OK or
FAIL at the end; warnings and errors are always shown. For example:

    Connecting to the box ...
    Starting the phone in flash mode ...
    Phone answered: ASIC 0082, flash chips on chip selects 0, 2, 4
    MSID 849308158702BAB283CED4188A, FAID 365F8C57-43D06CFE-83446591
    Unlocking the flash (FAID) ...
    Erasing C: ...
    Erasing      [###########.............]  46%  1920/4096 KB  42.1 KB/s  ETA 0:51

The log file (ngflash-<command>-<date>-<time>.log in the current folder)
keeps every byte sent and received, every frame and status, as before.
`-v` / `--verbose` shows that detail on screen too. On a terminal the bar
is redrawn in place; into a file or pipe it is a line every 10 %. ngdump.py
works the same way (one line per round, with blocks done and time left;
--verbose for everything). The progress bar lives in ui.py.

If Windows has no ftd2xx.dll: give the DLL with `--dll <path>` (UFS2XX.dll
from UFS_USB_Driver works too, but only with 32-bit Python, `py -3-32`).

WinUSB instead of the FTDI driver: `py -m pip install pyftdi libusb-package`, then
in Zadig (zadig.akeo.ie) Options > List All Devices, pick "UFS3 SarasSoft"
(USB ID 0888 5508), choose WinUSB, Replace Driver. This replaces the box's driver, so UFS will not see the
box until you put its driver back (Device Manager > the box > Update driver >
Browse > the UFS_USB_Driver folder).

## Box identification

ngflash connects exactly as UFS does: line reset at 9600 baud, the box
identification commands, then 115200 baud. Two captures of UFS connecting gave
identical answers (except one byte of a status block), so there is no fresh
challenge to answer: the sequence is replayed, and any answer that differs from
what UFS saw is logged as a note. Checked offline: replayed against the first
capture, ngflash sends the same bytes in the same order as UFS up to the boot
ROM hello.

## Known gaps

- No read-back verify after programming yet.
- Bluetooth blocks (0x25, 0x20) are skipped, as UFS does by default.

## Planned (scheduled for later)

- Dump images of the whole flash (a full backup before flashing). ngdump
  reads only what the dumper can map (see above); the firmware areas are in
  Nokia's files anyway.
- Flashing without the Twister box and flashing the emulator, see
  docs/ACCURACY.md (service mode).
- fwtool: a ROM linker, so that executables (apps, dlls) can be changed and
  added to drive Z: (bundled apps); and a C: drive image with default
  contents (preinstalled apps and settings on the user drive).

## fwtool: edit drive Z: (files in the ROM)

    py fwtool.py extract nem440.3c1 nem440.303 work
    (change work\Z with Explorer: replace, delete or add files and folders)
    py fwtool.py build work out
    py ngflash.py flash --dir out --ppm nem440.303

extract unpacks both files (work\_unpacked) and writes every file of the
phone's drive Z: to work\Z, as normal files and folders. build compares
work\Z with what was extracted and changes the ROM to match:

  - a changed file that is not bigger is written where it was;
  - a bigger or new file goes to the free flash after the main ROM (about
    490 KB in V4.03, flash 0x046B5000-0x0472FFFF, which no NEM-4 file
    uses); the MCU file's last area grows to cover it;
  - deleted files and folders are taken out of the directory;
  - the directory is written back (in place if it fits, else in the free
    space), then both files are packed as with pack, MD5s included.

Always flash both output files. Only data files can be changed or added
(resources, bitmaps, ini, txt, sounds, ...). Executables (exe, dll, app and
the other XIP images) can be deleted but not changed or added yet: in ROM
they are linked to their address and to the other ROM files, which needs a
ROM linker that is not written yet. build refuses them. V3.30 (nem433)
cannot be built, because its DSP area coding and so its ROM check is not
known.

The phone uses the language pack's directory, which lists every file of the
main ROM plus the language and variant files; the main ROM's own directory
is left as it is. Checked in the emulator: deleting EStart.exe this way makes
the phone restart over and over, and a bigger SplashScreen.mbm placed in the
free space shows on the start-up screen. Not yet checked on a phone: that
the bootstrap maps the free space after the main ROM like the rest of the
flash (the emulator maps all of it).

## fwtool: unpack and repack firmware files

    py fwtool.py info   nem440.3c1
    py fwtool.py unpack nem440.3c1 mcu
    py fwtool.py unpack nem440.303 ppm
    (edit mcu\area_*.bin or ppm\area_*.bin)
    py fwtool.py pack   mcu nem440.3c1 --with ppm
    py fwtool.py pack   ppm nem440.303 --with mcu

unpack writes the header fields and block layout (manifest.json), one file
per programmed area with the flash contents as the phone holds them (the
MCU file's coded DSP area decoded, V4.03 only) and the Bluetooth module
firmware (bt.bin). pack rebuilds the file in the original block layout and
fixes the block checksums, codes the DSP area again and updates the
bootstrap's ROM check MD5s in sector 0. After changing the MCU file, repack
and flash both files: the phone keeps the language pack's sector 0, which
holds the main image's MD5 too.

Checked: every NEM-4 file at hand (MCU 4.03 and 3.30 and their language
packs) packs back byte for byte. A changed V4.03 image (one string in the
ROM) repacked this way boots in the emulator to the Nokia screen; the same
change without the MD5 update stops in the bootstrap and the UEM watchdog
switches the phone off after 32 s, as the ROM check predicts.

Not yet known, kept as they were: D3 (64 bytes UFS sends as message 17;
unknown whether the algorithm checks it against the data), the Symbian ROM
header checksum at 0xA8 (nothing found that reads it), the Bluetooth block's
header checksum (a changed bt.bin is refused), and V3.30's DSP area coding
(its MD5s are not updated). Test a changed image in the emulator before
flashing it to a phone.
