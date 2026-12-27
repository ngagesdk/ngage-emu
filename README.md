# ngage-emu

[![Continuous Integration](https://github.com/ngagesdk/ngage-emu/actions/workflows/continuous-integration.yml/badge.svg)](https://github.com/ngagesdk/ngage-emu/actions/workflows/continuous-integration.yml)

A Nokia N-Gage emulator for the N-Gage (NEM-4) and the N-Gage QD (RH-29), running Symbian OS 6.1 / Series 60 v1. It boots the genuine system ROM on an emulated ARM processor and emulates the phone hardware underneath.

[![Screenshot PTG](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-ptg.png)](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-ptg.png?raw=true "Screenshot PTG")

## Status

It boots to the home screen and runs games from a memory card.

| Part | Status |
| --- | --- |
| ARM9 processor (ARM, Thumb, MMU) | Done; cycle counts measured on a real N-Gage |
| Caches, write buffer, RAM and flash timing | Done; measured on a real N-Gage |
| Timers and interrupts | Done |
| N-Gage QD | Boots V4.60 to the home screen and runs games from a memory card (Glimmerati, SonicN and One tried); timing and many register values measured on a real QD |
| Screen | Works |
| Keypad | Works |
| Memory card (MMC) | Works |
| Audio DSP and sound | Works; ring tone volume is a guess |
| SIM card | A made-up test card, with a PIN if wanted |
| Phone network (cellular DSP) | Simulated cell: signal shows, data connections work and can reach the Internet; calls connect, with two test tones in place of a voice; text messages both ways (from the monitor). The DSP's own firmware can run instead of the stand-in: registers with the cell, no data connections yet |
| Bluetooth | Stand-in, or a host Bluetooth controller passed through; the module's own firmware is being brought up |
| Battery, charger, power sensors | Fixed values, which can be changed while it runs, or a model of the battery (BL-5C, on the QD BL-6C) with a charger |
| Linux | Starts in the place of Symbian, with a menu of its own; starts on a real NEM-4 too. See [Linux](#linux) |

Details: [Accuracy and limitations](docs/ACCURACY.md) and [Known issues](docs/KNOWN-ISSUES.md).

## Download

Download the [CI pre-release](https://github.com/ngagesdk/ngage-emu/releases/tag/continuous-integration) for the latest build:

- Windows x64: extract `ngage-emu-windows-x64.zip` and run `ngage-emu.exe`, or `ngage-emu-gui.exe` for the front-end. The Visual C++ Redistributable may be required.
- macOS 11 or newer, Apple silicon and Intel: extract `ngage-emu-macos-universal.zip` and open `ngage-emu.app`. The application is not notarized by Apple, so macOS refuses the first start: go to System Settings, Privacy & Security, and choose Open Anyway.

Without a phone's firmware the emulator starts [Linux](#linux) for the N-Gage, which comes with it.

The same pre-release has the N-Gage programs from `device/` built for the phone, one zip each: `ngbench.zip`, `ngfill.zip`, `ngpeek.zip`, `ngreset.zip` and `ngromdump.zip`, and `ngbox.zip` with the firmware for the open flasher box (docs/PICO-BOX.md, phone side not verified yet).

## Build

Requirements:

- CMake 3.16 or newer (3.21 or newer for presets)
- A C99 compiler
- Git
- Ninja, or Visual Studio's CMake generator

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

For a Visual Studio Release build:

```sh
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
```

See [Building the project](docs/BUILD.md) for presets, Windows clang-cl builds, and dependencies.

## Install firmware

Obtain the official firmware package for the device you want to emulate:

| File | Role | MD5 |
|---|---|---|
| `nem440.3c1` | MCU | `90c1f921fd833c45a3c8434dd4fbd14b` |
| `nem440.326` | Language pack | `ca1d2e809b2eced4fb2ebfabdc006563` |
| `E403A400H450.USB` | Audio DSP firmware | `fdc81bed746245621f1e4cb677aac589` |

For the N-Gage QD:

| File | Role | MD5 |
|---|---|---|
| `RH2946.0C1` | MCU | `d75d37cb4a3cffe48c881c1754de5810` |
| `RH2946.0S5` | Language pack (Spanish, Movistar) | `d65fdde7287947efb66cec137f1378e7` |

Which phone the emulator is follows from the installed firmware. The QD has no audio DSP and needs no file for one.

```sh
ngage-emu install <folder-containing-firmware>
ngage-emu info
```

Several firmwares can be installed side by side, each with its own saved phone state. `ngage-emu firmware` lists them and selects the one to run, as does the Launch tab of `ngage-emu-gui`. See [Several firmwares](docs/USAGE.md#several-firmwares).

This project does not include firmware or games.

## Run

```sh
ngage-emu                             # run the phone; without a firmware, Linux
ngage-emu run                         # empty temporary memory card
ngage-emu run <folder-or-zip>         # memory card made from a folder or zip
ngage-emu run <card.aaruf>            # AaruFormat memory card image
```

`ngage-emu-gui` is a front-end with a window: it starts the emulator with the options chosen there, and shows and changes the running phone's memory, voltages and other sensor readings. It shows the state of the service manual's test points. It also sets the modem, Bluetooth and network connections, can inject hardware faults, shows the messages between the phone and its radio side, and has a console for a GSM modem. See [Front-end](docs/USAGE.md#front-end).

See [Running and using ngage-emu](docs/USAGE.md) for command-line options (on macOS, the command is `ngage-emu.app/Contents/MacOS/ngage-emu`), controls, applications, memory cards, sound, GDB, and troubleshooting.

## Linux

[device/nglinux](device/nglinux/README.md) is Linux 6.18 for the N-Gage (NEM-4), with a user interface of its own. The aim is a replacement for Symbian that works as an everyday phone, if possible without flashing it.

[![Screenshot Linux](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-linux.png)](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-linux.png?raw=true "Screenshot Linux")

- **Without a firmware:** the emulator starts the Linux it comes with (`nglinux.bin`) when no firmware is installed. With one installed, choose Linux on the Launch tab of `ngage-emu-gui`, or use `ngage-emu run --linux <image>`. It has the menu, contacts, files and Snake, but no telephone.
- **With the firmware:** started from the memory card by [ngboot](device/ngboot/README.md), Linux can run Nokia's own cellular software (V4.03) beside it. It then makes and takes calls, and sends and receives text messages. This needs an image built for it: see [With the phone's cellular software](device/nglinux/README.md#with-the-phones-cellular-software-unfinished).

Contacts and text messages are kept on the memory card. On a real phone (NEM-4) the menu and the keys work so far; the rest has run in the emulator only. Symbian's programs and N-Gage games do not run on it. How it works and what is missing: [Linux on the N-Gage](docs/LINUX.md).

## Debug your own programs

Together with the [N-Gage SDK](https://github.com/ngagesdk/ngage-toolchain), the emulator can be used for source-level debugging. It has a GDB server built in, so no phone or Bluetooth is needed: set breakpoints in the C or C++ source, step through it and look at variables. The SDK's example projects have "Debug ... on emulator" entries for Visual Studio and VS Code. To connect GDB yourself, start a debug build with:

```sh
ngage-emu run --gdb-app --app <program.exe>
```

This works for `.exe` programs, not for `.app` files. The debugger controls the whole phone, not only the program, so pausing or stepping can stop in other code. See [Debugging](docs/USAGE.md#debugging) and the SDK's [ngage-link guide](https://github.com/ngagesdk/ngage-toolchain/blob/main/docs/NGAGE-LINK.md).

## Phone tools

Python tools in [tools/ngflash](tools/ngflash/README.md) for a real NEM-4 on a Twister (UFS3) box:

| Tool | Does |
|---|---|
| `ngflash.py` | flash firmware, `format` drive C:, read `msid`/`faid`, restart in `normal` mode, `diag` how far the phone starts |
| `ngdump.py` | read the phone's PM and drive C:; `cdrive` makes a clean C: from the emulator |
| `fwtool.py` | unpack and repack firmware files, extract and rebuild drive Z: |
| `romdump.py` | rebuild a phone's firmware from what [ngromdump](device/ngromdump/README.md) copied to its memory card, with no flash writes and no box |

ngflash and ngdump show short steps and progress on screen; `-v` shows every detail, which their log files always keep. See [Flashing](docs/FLASHING.md).

A phone stuck at a white screen because its drive C: will not mount can be revived with a clean C: that the emulator formats: see [A phone with a white screen](tools/ngflash/README.md#a-phone-with-a-white-screen).

## Documentation

- [Build guide](docs/BUILD.md)
- [Usage guide](docs/USAGE.md)
- [Keypad codes](docs/CODES.md)
- [Releases](docs/RELEASING.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Accuracy and limitations](docs/ACCURACY.md)
- [Hardware facts of the NEM-4 and the N-Gage QD](docs/HARDWARE.md)
- [Flashing and the ngflash recovery tool](docs/FLASHING.md)
- [Known issues](docs/KNOWN-ISSUES.md)
- [Pulse analysis](docs/PULSE.md)
- [Linux on the N-Gage](docs/LINUX.md)

## Credits

- **RazvanG** did the initial research into how the ECP, the copy protection of some N-Gage games, works. The FeatureLab research note, "N-Gage FeatureLab: ECP MMC ID Token Recovery", showed how a game's memory card token is recovered from the game's own files, and RazvanG's review of the integration here explained how a game reads and checks that token. The emulator's support for ECP-protected games is built on this work.
- **Project ITERUM** ("N-Gage Once More"), RazvanG's own N-Gage emulator, pointed out several things that were missing or wrong here. Each was checked against the firmware before it was added: the power key's interrupt, the cellular DSP's answer to a band scan, which roaming needs, a message that sets the transmitter's timing advance and power (its meaning here differs from ITERUM's), and memory card IDs whose manufacturer, not their checksum, is wrong.

## Acknowledgements and Community Contributions

This project builds upon an area of ongoing research and development within the Nokia N-Gage community. I want to acknowledge and express my appreciation to everyone who has contributed preliminary research, shared findings, documentation, tools, ideas, and technical insights that have helped advance our collective understanding of the platform.

The work presented here was approached as an independent investigation into an existing problem, using Claude as an AI-assisted development and research tool, together with access to actual Nokia N-Gage hardware and service equipment. These resources made it possible to conduct experiments, investigate device behavior, explore previously undocumented aspects, and develop approaches of my own.

I want to especially acknowledge RazvanG and BeardoGuy for their prior research, contributions, and shared knowledge, along with everyone else whose work has helped build the foundation for further exploration and development. Their efforts are appreciated and deserve recognition.

I also want to sincerely apologize if the development or presentation of this project has given anyone the impression that their previous work, discoveries, or contributions were being overlooked, appropriated, or presented as entirely new discoveries of my own. That was never my intention, and I regret any frustration or disappointment this may have caused.

Reverse engineering and preservation are rarely efforts that happen in isolation. They are built on shared knowledge, previous discoveries, experimentation, and the willingness of people to document and share what they learn. I genuinely appreciate everyone who has invested their time and effort into this field, whether their contributions are preliminary, ongoing, or already well established.

My intention has never been to diminish anyone else's work or turn this into a competition over who discovered something first. I simply wanted to explore the platform, experiment with the hardware, and contribute something useful to an existing body of research.

I hope this project can be viewed in that spirit: as another contribution to an ongoing community effort, rather than a replacement for, or dismissal of, the work that came before it.

Thank you to everyone who has helped move Nokia N-Gage research and preservation forward.

## License

Copyright 2026 Michael Fitzmayer. Released under the MIT license. See [LICENSE.md](LICENSE.md).

The libraries it is built with have their own licenses: see [Third-party notices](THIRD-PARTY-NOTICES.md).

[![Co-created with AI](https://madebyhuman.iamjarl.com/badges/co-created-white.svg)](https://madebyhuman.iamjarl.com)
