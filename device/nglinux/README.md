# nglinux

Linux for the N-Gage (NEM-4), started by ngboot (device/ngboot) from the
memory card. What it is for and where it is going: docs/LINUX.md.

| Path | What |
| --- | --- |
| `overlay/` | the N-Gage's files for a Linux 6.18 tree: `arch/arm/mach-ngage` (interrupts, timers, UEM watchdog, restart and power off, FBUS as serial port, display) and the device tree |
| `tools/edit.py` | the lines changed in the tree: build files, and the cache cleaning of `proc-arm925.S` |
| `ngage.config` | the configuration, on top of `allnoconfig` |
| `init/init.c` | the only program: a few commands at a prompt. Built with the kernel's nolibc |
| `build.sh` | builds `image.bin` for ngboot |

`overlay/` is GPL-2.0, like the kernel it becomes part of.

## Build

On Linux or in WSL, with clang, lld, the LLVM tools, make, flex and bison.
Unpack `linux-6.18.x.tar.xz` from kernel.org on a Linux file system; the
build changes that tree.

```
./build.sh ~/linux-6.18.71 ~/ngage-linux-out
```

Copy `image.bin` to `\ngboot\` on the card and start `ngboot.exe`
(device/ngboot/README.md). The FBUS port is the console, the screen shows the
kernel's messages.
