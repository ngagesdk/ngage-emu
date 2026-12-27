# nglinux

Linux for the N-Gage (NEM-4), started by ngboot (device/ngboot) from the
memory card, with a user interface of its own. What it is for and where it is
going: docs/LINUX.md.

## Create or update

```
python device/nglinux/nglinux.py E:/
```

`E:/` is the card in a reader, or a folder that serves as the emulator's card.
The first run fetches the kernel's source (about 150 MB) from kernel.org,
checks it, and takes 5 to 10 minutes; later ones build what changed. Only
`ngboot/` on the card is written; the system it had before stays there as
`image.old`, to be renamed back if a new one does not start.

Then start `ngboot.exe` in that folder on the phone. In the emulator:

```
ngage-emu run --fbus --app device/ngboot/out/build/ngage-release/ngboot.exe FOLDER
```

It needs Python and, on Windows, WSL with clang, lld, llvm, make, flex, bison,
gcc and perl (it says what is missing). `ngboot.exe` is built if the N-Gage
toolchain is set up (`NGAGESDK`), else the one built before is taken.

| Option | For |
| --- | --- |
| `--files DIR` | puts what is in DIR into the system too |
| `--kernel 6.18.N` | another release of the 6.18 series, checked against the checksums on kernel.org |
| `--work DIR` | where source and build are kept, on Linux; `~/ngage-linux` |

## The user interface

The rocker moves, select or the left softkey opens, the right softkey or C
goes back. The home screen has the programs in `/apps`, then Files, System,
Tasks, Log and Power. The End key ends a running program. Everything is kept
in memory: there is no driver for the memory card yet, so nothing is saved.

Its colours are those of an N-Gage QD: graphite and silver, the orange of its
keys, the red N. `ui/ng.h` has them as `NG_BACK`, `NG_ACCENT` and so on, for
programs too. The icons are [Lucide](https://lucide.dev)'s: to add one, put its
SVG file into `ui/icons`; the build makes `ng_icon_NAME` of it, 24 x 24 with
smooth edges, for `ng_icon()`.

The FBUS port has a prompt with a few commands. A burst of typed characters
can lose one when the phone is busy.

## A new program

One C file in `apps/`; the script builds it into `/apps`, where the launcher
finds it. `ui/ng.h` has the screen, text and keys; `apps/snake.c` is an
example. Programs use the kernel's nolibc, not a full C library.

## Files

| Path | What |
| --- | --- |
| `nglinux.py` | creates or updates a system; `build.sh` is its part on Linux |
| `overlay/` | the N-Gage's files for a Linux 6.18 tree: `arch/arm/mach-ngage` (interrupts, timers, UEM watchdog, restart and power off, FBUS as serial port, display, keys) and the device tree |
| `tools/edit.py` | the lines changed in the tree: build files, start of memory, and the cache cleaning of `proc-arm925.S` |
| `tools/icons.py`, `tools/fonts.py` | make the icons and fonts for `ui/ng.h` |
| `ngage.config` | the configuration, on top of `allnoconfig` |
| `ui/` | `init.c` the first program, `ui.c` the user interface, `phone.h` the telephone behind it, `sms.h` its text messages, `ring.h` its ring tone, `ng.h` for all programs |
| `apps/` | programs |

`overlay/` is GPL-2.0, like the kernel it becomes part of, and so are the
fonts that programs get from the kernel. The icons have their licence beside
them, `ui/icons/LICENSE` (ISC, some MIT).

## In the emulator without a firmware

`ngage-emu` starts `nglinux.bin` next to it when no firmware is installed, and
`--linux FILE` starts any `image.bin`. It then does what ngboot and the phone's
boot code do before Linux: the image at its place in the SDRAM, the processor
at 104 MHz, the UEM's watchdog ready to be set. CI builds the image with every
change and puts it into the packages.

## With the phone's cellular software (unfinished)

Nokia's ENOS can run beside Linux, from the phone's flash (docs/LINUX.md,
"Calls"). The user interface then is a telephone as well: signal bars and the
network's name on top, a Phone tile, and the Send key or a digit on the home
screen to dial. A call that comes in shows over whatever is on the screen; a
program that runs stands still until it is over. The phone rings with a tune of
its own (`ui/ring.h`), and programs can play samples through `/dev/sound`. If the SIM
card has a PIN, it is asked for at the start; a blocked card takes its PUK and
a new PIN. There is no volume setting yet.

The Messages tile lists the text messages, reads, answers, writes and deletes
them. Writing is with the number keys, each press the next character on the key;
`#` changes between capitals and small letters. An envelope in the title bar
shows that there is an unread one. They are kept in memory only, 40 at most, so
they are gone after a restart; a longer message comes in its parts, and
characters that the font does not have show as the nearest letter or `?`.

This has run in the emulator only. `build.sh` takes more lines for the
kernel's configuration:

```
NGLINUX_CONFIG='CONFIG_VMSPLIT_1G=y
CONFIG_NGAGE_ENOS=y' ./build.sh TREE OUT
```

It knows firmware V4.03 of the NEM-4 only, takes 1 MB of memory, and Linux has
no serial console then.
