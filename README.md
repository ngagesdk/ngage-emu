# ngage-emu

[![Continuous Integration](https://github.com/ngagesdk/ngage-emu/actions/workflows/continuous-integration.yml/badge.svg)](https://github.com/ngagesdk/ngage-emu/actions/workflows/continuous-integration.yml)

A Nokia N-Gage emulator for the N-Gage (NEM-4) and the N-Gage QD (RH-29), running Symbian OS 6.1 / Series 60 v1. It boots the genuine system ROM on an emulated ARM processor and emulates the phone hardware underneath.

[![Screenshot PTG](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-ptg.png)](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-ptg.png?raw=true "Screenshot PTG")

## Features

- Boots the original firmware to the home screen and runs games from a memory card
- Emulates the N-Gage and the N-Gage QD, with timing measured on real phones
- Sound, SIM card, battery and charger, and a simulated cell with calls, text messages and Internet access
- Can hand a Bluetooth controller of the computer to the phone
- `ngage-emu-gui`, a front-end to start, watch and change the phone, and to inject hardware faults
- Source-level debugging of your own programs with GDB
- Runs [Linux](#linux) for the N-Gage in the place of Symbian

Some parts are simplified or unfinished: see [Status](docs/STATUS.md) for each part, and [Known issues](docs/KNOWN-ISSUES.md).

## Download

Get the latest build from the [CI pre-release](https://github.com/ngagesdk/ngage-emu/releases/tag/continuous-integration):

- **Windows x64:** extract `ngage-emu-windows-x64.zip` and run `ngage-emu.exe`, or `ngage-emu-gui.exe` for the front-end. The Visual C++ Redistributable may be required.
- **macOS 11 or newer:** extract `ngage-emu-macos-universal.zip` and open `ngage-emu.app`. macOS refuses the first start: go to System Settings, Privacy & Security, and choose Open Anyway.

The pre-release also has programs for the phone itself. See [Releases](docs/RELEASING.md) for all files.

## Install firmware

This project does not include firmware or games. Without a firmware, the emulator starts the Linux that comes with it.

Get the official firmware package for your model and install the folder with these files:

| Model | Files |
|---|---|
| N-Gage (NEM-4) V4.03 | `nem440.3c1`, `nem440.326`, and `E403A400H450.USB` for the audio DSP |
| N-Gage QD (RH-29) V4.60 | `RH2946.0C1`, `RH2946.0S5` |

```sh
ngage-emu install <folder-containing-firmware>
```

The installed firmware decides which phone is emulated. See [Firmware installation](docs/USAGE.md#firmware-installation) for checksums and for [several firmwares](docs/USAGE.md#several-firmwares) side by side.

## Run

```sh
ngage-emu                       # run the phone with an empty memory card
ngage-emu run <folder-or-zip>   # memory card made from a folder or zip
ngage-emu run <card.aaruf>      # AaruFormat memory card image
```

On macOS, the command is `ngage-emu.app/Contents/MacOS/ngage-emu`.

The [Usage guide](docs/USAGE.md) covers the [controls](docs/USAGE.md#controls), the [front-end](docs/USAGE.md#front-end), all options and [debugging](docs/USAGE.md#debugging).

## Build

With CMake, Ninja, Git and a C99 compiler:

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

See the [Build guide](docs/BUILD.md) for Visual Studio, faster Windows builds with clang-cl, macOS and presets.

## Linux

[![Screenshot Linux](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-linux.png)](https://raw.githubusercontent.com/ngagesdk/ngage-emu/main/media/screenshot-linux.png?raw=true "Screenshot Linux")

[nglinux](device/nglinux/README.md) is Linux for the N-Gage (NEM-4), with a user interface of its own. The goal is to replace Symbian with a Linux system that you can use as your everyday phone. It starts from the memory card (MMC), so the phone does not have to be flashed, and takes Symbian's place: Symbian does not stay in memory and does not run beneath it, so Linux has the whole phone to itself. Nothing in the phone's flash is changed, and without the card the phone starts Symbian as before. On a real phone the display, its light, the keys, the memory card and Bluetooth work so far, the last for [ngage-link](https://github.com/ngagesdk/ngage-toolchain). With firmware V4.03 it also uses the phone software in the flash, and on a real phone finds the network, receives text messages and takes calls, with speech; calling somebody and sending messages have run in the emulator only. The released `nglinux.zip` has this version. The one that the emulator starts without a firmware has no Phone and Messages. Some Symbian programs run on it, on a real phone still with problems, among them four commercial N-Gage games: FIFA 2005, Glimmerati, Pathway to Glory: Ikusa Islands and Tony Hawk's Pro Skater.

For a phone, extract `nglinux.zip` from the [CI pre-release](https://github.com/ngagesdk/ngage-emu/releases/tag/continuous-integration) to the root of a memory card; its [manual](device/nglinux/CARD.md) says how it starts and how to get back to Symbian.

In the emulator, to start it with a firmware installed, choose Linux on the Launch tab of `ngage-emu-gui`, or use `ngage-emu run --linux <image>`. See [Linux on the N-Gage](docs/LINUX.md) for how it works and what is missing.

## Documentation

Using the emulator:

- [Usage guide](docs/USAGE.md)
- [Status of each part](docs/STATUS.md)
- [Known issues](docs/KNOWN-ISSUES.md)
- [Keypad codes](docs/CODES.md)

Development:

- [Build guide](docs/BUILD.md)
- [Releases](docs/RELEASING.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Accuracy and limitations](docs/ACCURACY.md)

Research:

- [Hardware facts of the NEM-4 and the N-Gage QD](docs/HARDWARE.md)
- [Symbian kernel objects](docs/KERNEL-OBJECTS.md)
- [Pulse analysis](docs/PULSE.md)
- [Linux on the N-Gage](docs/LINUX.md)

Real phones:

- [ngflash](tools/ngflash/README.md): tools to flash, read and repair a phone on a Twister (UFS3) box, also [a phone with a white screen](tools/ngflash/README.md#a-phone-with-a-white-screen)
- [Flashing](docs/FLASHING.md): how it works, and what was found
- [ngbox](docs/PICO-BOX.md): an open flasher box on a Raspberry Pi Pico, not working yet
- Programs for the phone: [ngreset](device/ngreset/README.md) wipes drive C: of a phone that stops at a white screen, [ngromdump](device/ngromdump/README.md) copies the firmware to the memory card, [ngpeek](device/ngpeek/README.md) reads processor state and memory, [ngbench](device/ngbench/README.md) measures timing, [ngnet](device/ngnet/README.md) tries Internet connections, [ngboot](device/ngboot/README.md) starts Linux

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
