# Releases

## Pre-release downloads

The [CI pre-release](https://github.com/ngagesdk/ngage-emu/releases/tag/continuous-integration) provides the latest successful Windows x64 build and macOS application from `main`. It is only replaced when every build succeeds. The tests must pass too, except those on Apple silicon when GitHub has no machine for them; the release notes then say that they did not run. It is not an official release and contains no firmware or games.

On Windows, extract `ngage-emu-windows-x64.zip` and run `ngage-emu.exe`, or `ngage-emu-gui.exe` for the front-end. The Visual C++ x64 Redistributable may be required.

On macOS 11 or newer, extract `ngage-emu-macos-universal.zip` and open `ngage-emu.app`. It holds programs for Apple silicon and Intel. It is signed ad hoc, not with an Apple Developer ID, and not notarized, so macOS refuses the first start of a downloaded copy. Go to System Settings, Privacy & Security, and choose Open Anyway, or remove the download mark in a terminal:

```sh
xattr -dr com.apple.quarantine ngage-emu.app
```

The source zip contains the project source and the patched AaruFormat source used for both builds. Build it with the source-directory override described in [BUILD.md](BUILD.md). SDL3, SDL3_net, Nuklear and Clay are fetched separately at pinned versions. The macOS application does not contain the front-end yet.

Every zip with a program has `LICENSE.md` and [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md). The license texts of the libraries go into its `licenses` folder, for the emulator from the list in `tools/package_notices.py`. When a dependency is added, removed or moved to another version, update both files.

The N-Gage programs from `device/` come one zip each: `ngbench.zip`, `ngpeek.zip`, `ngreset.zip` and `ngromdump.zip`. `ngreset.zip` is laid out as the memory card: extract it to the card's root, which puts `SharedDataServer.exe` in `\System\Programs\` and `armed.txt`, its README and `BUILD-INFO.txt` in `\ngreset\`. It wipes C: once on the next start. `ngromdump.zip` likewise puts `ngromdump.mdl` in `\system\recogs\`, `ngromdump.exe`, its README and `BUILD-INFO.txt` in `\ngromdump\`, and `ngpeek.exe` in `\ngpeek\`. The others, which run through ngage-link, each hold the program's folder as it is in the repository, with the built files in `out/build/ngage-release/`, where its README expects them, and a `BUILD-INFO.txt`. CI builds them with the Linux package of the ngage-toolchain release named by `NGAGESDK_RELEASE` in the workflow, checked against `NGAGESDK_SHA256`. To move to a newer toolchain release, update both values.

The `ngbox` job is switched off for the time being (`if: false`), so releases have no `ngbox.zip`. With the job on, `ngbox.zip` holds `ngbox.uf2`, the firmware for ngbox (tools/ngflash/pico, docs/PICO-BOX.md), with `PICO-BOX.md` and a `BUILD-INFO.txt`. The `ngbox` job builds it with the Pico SDK tag named by `PICO_SDK_TAG` and Ubuntu's `gcc-arm-none-eabi`, after running the host test of its command parser and checking its sources with clang-format `CLANG_FORMAT_VERSION` (pip). Keep that version the one used locally, so CI and local formatting agree.
