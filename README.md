# ngage-emu

A dedicated Nokia N-Gage emulator (NEM-4 and RH-29, Symbian OS 6.1 /
Series 60 v1) written in portable C99 with SDL3. Accuracy first: it boots
the genuine system ROM on an emulated ARM9 (the N-Gage's TI ARM915T) and emulates the hardware
underneath, instead of reimplementing the operating system.

Status: early. The CPU and MMU are complete and tested; the Nokia ASIC is
being mapped from the ROM. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Build

Needs CMake 3.16+, a C99 compiler and git. SDL3 and libaaruformat (for
memory card images, see Use; LGPL 2.1) are fetched and linked statically
by CMake; `-DNGEMU_AARUFORMAT=OFF` builds without libaaruformat.

```
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

With Visual Studio's own generator, build with `--config Release`:
without it the build is a debug build, many times slower.

On Windows, build with clang-cl rather than MSVC's own `cl`: the emulator
runs about a third faster. Visual Studio installs it with its "C++ Clang
tools for Windows" component. From a developer prompt:

```
cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build
```

or, with Visual Studio's own generator, add `-T ClangCL` (and build with
`--config Release`).

### A faster build

A profile-guided build is some 10% faster. The compiler arranges the
code after a run that records which paths are taken; what the emulator
computes stays the same. Train it on what should be fast, such as a game:

```
cmake -S . -B build -G Ninja -DNGEMU_PGO=generate
cmake --build build
build/ngage-emu run game.zip     # boot, play a few minutes, quit (runs slower)
cmake -DNGEMU_PGO=use build
cmake --build build
```

On Windows, CMakePresets.json has both steps as presets (clang-cl, one
build folder, `out/build/x64-release-pgo`), also for Visual Studio's
configuration list:

```
cmake --preset x64-release-pgo-generate
cmake --build out/build/x64-release-pgo
out\build\x64-release-pgo\ngage-emu.exe run game.zip
cmake --preset x64-release-pgo-use
cmake --build out/build/x64-release-pgo
```

With clang or clang-cl, each run of the training build leaves a profile
in `build/pgo/`, and configuring with `use` merges them (delete the folder
to start a new profile). With MSVC's `cl`, run these from a Visual Studio
developer prompt: the training build needs the compiler's `pgort140.dll`.
Configure with `-DNGEMU_PGO=` to go back to a plain build.

## Use

```
ngage-emu install <folder>         # once: the folder with nem440.3c1 and nem440.326
ngage-emu info                     # shows the installed firmware
ngage-emu adsp [--io] [--discover] # boots the audio DSP alone, shows where it stops
ngage-emu adsp --dump W N          # ...and prints N data words from word W when it stops
ngage-emu adsp --disasm B N        # ...and lists N instructions from program byte B first
ngage-emu adsp --send C HEX        # ...and sends it the bytes HEX over its link at cycle C
ngage-emu run <folder|file.zip>    # boots with a memory card (E:) made from a folder or zip
ngage-emu run <card.aaruf>         # ...or with a real card, from an AaruFormat image of it
ngage-emu imei 490154203237518     # sets the virtual phone's IMEI (kept)
ngage-emu cid 02544D4E47414745311012345678378D  # sets the memory card's CID (kept)
```

Run options: `--headless`, `--cycles N`, `--scale N`, `--fullscreen`, `--imei IMEI`, `--cid CID`, `--mmc-writable`, `--fresh`, `--screenshot FILE.bmp`, `--verbose` (also logs each message and setting
between the chips: the DSPs' mailbox and serial-line frames, the codec's
registers, Bluetooth commands, keys), `--trace`, `--lenient`,
`--adsp-firmware` (runs the audio DSP's own firmware next to the phone's
instead of its stand-in; slower), `--no-idle-skip` (runs every pass of the
phone's idle loop instead of counting the ones that cannot differ: the
same run, only slower; for checking).
With `--headless`, `--press C KEY` (up to 32 times) holds a key, named as
`ngage-emu keys` lists it, for 100 ms from CPU cycle C. `--wav FILE.wav`
also writes the phone's sound (16-bit mono, 48 kHz) to a file.

`ngage-emu run --app FILE --recognizer FILE.mdl` stages an `.exe` or
`.app` and the ngage-toolchain boot recognizer on a temporary card; Symbian
starts the app during boot. Build the recognizer with `ngage-setup
--ngage-link-only`. If `NGAGESDK` names that toolchain, `--recognizer` defaults
to its `lib/ngagelink/ngagelink.mdl`. For `.app` files, matching `.rsc`,
`_caption.rsc`, `.aif` and `.mbm` files alongside the app are staged too.
An optional card folder or zip supplies additional files and takes precedence
for companion resources; application, recognizer and request paths must not
already exist. A real card image and `--mmc-writable` cannot be combined with
`--app`. Changes to the temporary card are discarded. Launch failures are shown
in the guest log and on screen.
`.app` launch has not yet been verified end to end.

For a debug-built SDK `.exe`, `--gdb-app --app FILE` boots the phone and stops
at application startup, before connecting GDB. It reports the relocated code and
data addresses for source breakpoints. The executable must contain the current
SDK debug stub; rebuild it after updating the SDK. Application breakpoints are
matched in its address space, but stepping and pausing still control the whole
phone. `.app` debugging is not supported. Alternatively, `--gdb-wait` pauses
at boot and the recognizer runs only after GDB continues the phone.

`--gdb [PORT]` (default 2345) starts a GDB remote-protocol server on
127.0.0.1 (SDL3_net), so gdb, VS Code or Visual Studio can attach with
`target remote :2345` and no Bluetooth or on-device agent. `--gdb-wait
[PORT]` also keeps the phone stopped until a debugger connects. While
gdb has the phone stopped, its time stops too. The target is the whole
phone, not one process: addresses are virtual through the current MMU,
breakpoints (`break`, `hbreak`) match the PC in any process and also work
in ROM, and memory writes reach RAM only. Registers are r0-r12, sp, lr,
pc and cpsr of the current mode; Ctrl-C stops the phone. `--gdb-app` requires
`--app` and uses the guest startup notification to relocate symbols. Thread-aware
debugging is not supported.
`--profile` reports, when the run ends, where the time went: the build,
the speed reached and the phone's clock, how much of the run was idle,
the host's time split between emulation, sound, the window and waiting,
how often the emulation took its slower paths, which device registers
were busy, and the code that took the emulation's time (sampled once a
millisecond).
When a game runs slower than the phone, run it with `--profile` for a
minute and send the report.

Sound: the window plays the phone's key tones, its ring tones and other
DevSound sound (MIDI, mixed on the main processor and streamed to the
cellular DSP's stand-in) and, with `--adsp-firmware`, what the audio DSP's
codec plays (nothing the phone does so far makes it play). The ringing volume
follows the profile, by a guessed curve (3 dB a level).

The IMEI is 15 digits; given 14, the check digit is added. Without one the
phone has 000000000000000. `ngage-emu imei` shows the current one, and
`--imei` overrides it for one run. The emulator does not model the phone's
permanent memory yet, where the guest reads the IMEI from, so for now the
setting is kept and logged but not yet visible to programs (\*#06#).

The memory card: `run` takes a folder or a zip file and makes a FAT16 card
of it in memory (32 MB to 2 GB, with at least 16 MB free), whose root is
the folder's or the zip's root; a zip whose entries all sit in one folder
other than `System` has that folder taken away. The card is read-only by
default: the phone can write to it while it runs, but nothing reaches the
host. `--mmc-writable` writes the phone's changes back to the folder when
the run ends (new and changed files; files the phone deleted are removed).
A zip file is never written, with or without it.

A real card: `run` also takes an AaruFormat image of a card (made with
Aaru, read with libaaruformat), which keeps the card's blocks together
with its registers. The card is then that card: its blocks, its CID, its
CSD (and with it its size and write protection) and its OCR. A register
whose CRC byte is not set (dumps through some card readers) gets it; an
image without a CSD gets one made from its size. The image is never
written: what the phone writes is gone when the run ends. It is used as
the card it is: the ECP handling below does not apply to it.

`--trace-mmcif` logs what games ask the phone's memory card driver
(GD1DRV.ldd, the "MmcIf" device an ECP game checks its card through) and
what it answers, as `[info] MmcIf: ...` lines; it costs nothing when off.

If the emulator itself crashes, it says so on stderr with what the phone
was doing: its CPU's instruction address, mode and cycle count, and the
memory card's last command and state. Every log line is written out at
once, so none is lost to a crash.

The memory card's CID (the 16-byte card identification register that
copy-protected game cards are tied to) works like the IMEI: 32 hex digits,
or 30 and the CRC byte is added; a wrong CRC is reported with the right
one. `ngage-emu cid` shows it decoded (manufacturer, name, serial, date).
For a run the CID is, in this order: `--cid`; a card image's own; an `(MMC-ID w0-w1-w2-w3)` in
the folder's or zip file's name, as game archives carry the card they were
taken from (four hex words, the CID's last word first); the kept one. An
MMC-ID whose last byte (its CRC) is wrong is used with the CRC corrected.
Then, if the card holds an ECP-protected game (a folder with `nc.dat`,
`cwivenc.dat`, `cis.dat`, `cwp.dat` and one `.app`), the game's own card
token is decrypted from its files (method from RazvanG's FeatureLab
research note on ECP MMC ID token recovery) and the log shows it. It
belongs in CID bytes 1-8, the part the game checks. A CID that carries it
is used as it is; otherwise the token goes into bytes 1-8, a real card's
other fields (from its image or MMC-ID) kept, and the kept CID's with revision 0.1,
as on the real ECP cards known; with `--cid` a CID without the token is
only reported. An ECP game's card is a write-protected ROM card, as a
retail game card is (the game checks), unless `--mmc-writable` is given:
that comes first and keeps the card writable (the game may then refuse
it). A card image is used as the real card is: none of this applies.

F11 toggles fullscreen. The window can be resized; the picture uses the
largest whole-number scale that fits, centred, with sharp pixels. In a window
the whole frame fits; in fullscreen the game screen fits and the surrounding
frame may be clipped. If the display is smaller than the game screen,
fullscreen scales it down.

## Controls

`ngage-emu keys` prints the full list. Gamepads can be plugged in at any time.

| N-Gage | Keyboard | Gamepad |
|---|---|---|
| Navigation | W A S D, arrow keys | D-pad, left stick |
| Rocker press | Space, Enter | X / Square, left stick click |
| 1–9, 0 | Numpad in phone order (7 8 9 → 1 2 3, 1 2 3 → 7 8 9), number row | 5: A / Cross, 7: B / Circle, 0: Y / Triangle, 2 4 6 8: right stick |
| \* and # | Numpad / and * | Left / right trigger |
| Left / right softkey | Q / E, F1 / F2 | Left / right shoulder (Start is left softkey too) |
| Green / red | F3 / F4, Escape | |
| Menu, C, pencil | Tab, Backspace, Shift | Guide, Back, – |
| Power | F12 | |

Keys reach the emulated keypad as a set of held keys; the guest's own
keypad scanning decides what it sees, as on the device.

`install` takes the two files of the phone's official firmware package,
the MCU file and the language pack (for NEM-4 V4.03 `nem440.3c1` and
`nem440.326`), or the folder that holds them. It checks every block and
writes the contents of the phone's three flash chips to the user data
directory (on Windows `%APPDATA%\ngage-emu\FLASH.BIN`). A `SYM.ROM` dump
is still accepted, but it fills only the first chip, so the boot stops
early with it.

What the phone writes to its flash, its C: drive and its settings, is
kept next to it in `FLASH-CHANGES.BIN` and used by the next run, like a
real phone keeps it. `run --fresh` starts from the installed firmware and
keeps nothing; installing firmware again deletes the file. On the first
boot the phone formats its C: drive itself, which takes a while on the
logo screen.

Hardware facts from the NEM-4 service manual and the ROM: `docs/HARDWARE.md`.
Problems seen when running the phone, waiting to be fixed: `docs/KNOWN-ISSUES.md`.
