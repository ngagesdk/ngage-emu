# Build guide

## Requirements

- CMake 3.16 or newer
- CMake 3.21 or newer for presets
- A C99 compiler
- Git

SDL3 and libaaruformat are fetched and linked statically by CMake. Use `-DNGEMU_AARUFORMAT=OFF` to build without libaaruformat.

The front-end `ngage-emu-gui` draws its window with [Nuklear](https://github.com/Immediate-Mode-UI/Nuklear) and its SDL3 backend, and lays it out with [Clay](https://github.com/nicbarker/clay). Both are fetched the same way. Use `-DNGEMU_GUI=OFF` to build without it.

## Standard build

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

A Visual Studio generator build should use a Release configuration:

```sh
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
```

A debug build is much slower.

## Comparing the two engines

`nglockstep` runs the installed firmware twice, side by side, once with the interpreter and once with the JIT, and stops at the first difference in a register, a cycle, the caches, the memory, the flash or the screen:

```sh
cmake --build build --target nglockstep
build/nglockstep <data folder>/FLASH.BIN --adsp <data folder>/ADSP.USB --cycles 6000000000
```

`--slice N` sets how often it compares (after 1 to N cycles, at random), `--press C KEY` holds a key from cycle C, and `--time` runs one engine alone and tells its speed. Run it without arguments for all options.

## The SH-4 JIT

The JIT's back half for the Hitachi SH-4 (`src/core/arm_jit_sh4.c`) is used when the core is built for a little-endian SH-4. To work on it without one, `NGEMU_SH4_SIM` builds it into a program for another processor, where a simulator of the SH-4 (`tests/sh4sim.c`) runs the code it makes. As its addresses have 32 bits, the program has to be a 32-bit one, for example from an x86 developer prompt:

```sh
cmake -S . -B build-sh4 -G Ninja -DCMAKE_BUILD_TYPE=Release -DNGEMU_SH4_SIM=ON
cmake --build build-sh4 --target ngcore-tests nglockstep sh4check
build-sh4/ngcore-tests
```

`ngcore-tests` and `nglockstep` then compare the SH-4 code with the interpreter. The simulator stops at what a real SH-4 would refuse, such as an address that is not aligned. It is much slower than the interpreter and says nothing about speed on an SH-4.

`tests/sh4check.py` compares the simulator with QEMU's SH-4, one instruction after another with random registers. QEMU 9.0.0 and older get ADDV and SUBV wrong; the script counts those apart:

```sh
python tests/sh4check.py --qemu qemu-system-sh4 --sim build-sh4/sh4check
```

The core and its tests also build for Linux on SH-4 and run in QEMU's user mode, here with Debian's packages `gcc-sh4-linux-gnu`, `libc6-dev-sh4-cross` and `qemu-user`. The core needs nothing but the C library, so no CMake is needed:

```sh
mkdir sh4
sh4-linux-gnu-gcc -std=c99 -O0 -Isrc/core -c src/core/c55x.c -o sh4/c55x.o
sh4-linux-gnu-gcc -std=c99 -O2 -static -Isrc/core tests/lockstep.c \
  $(ls src/core/*.c | grep -v 'c55x\.c') sh4/c55x.o -lm -o sh4/nglockstep
qemu-sh4 sh4/nglockstep <data folder>/FLASH.BIN --cycles 30000000
```

`c55x.c`, the audio DSP, is built by itself because GCC 16 did not get done with it at `-O2` within three minutes. QEMU does not model the caches, so it cannot show a missing flush of the instruction cache.

## Windows clang-cl build

clang-cl is generally faster than MSVC `cl`. Install the `C++ Clang tools for Windows` Visual Studio component, open a developer prompt, and run:

```sh
cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build
```

With Visual Studio's generator, add `-T ClangCL` and build with `--config Release`.

## Warnings

The code of this project is built with strict warnings (`NGEMU_WARN` in `CMakeLists.txt`) and gives none with clang-cl, MSVC, GCC and Clang. Fix a new warning at its cause instead of turning it off. The dependencies are built without these flags, and their headers are system headers.

## Fuzzing

With Clang on Linux, `NGEMU_FUZZ` builds `ngfuzz` ([tests/fuzz](../tests/fuzz)), which gives the parts that read files, packets, commands and the phone's own accesses made-up input:

```sh
cmake -S . -B build-fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DNGEMU_FUZZ=ON
cmake --build build-fuzz
ctest --test-dir build-fuzz
```

As a test, each part gets a short run with a fixed seed. For a longer one, name the part in `NGFUZZ` and give a folder that keeps the inputs found:

```sh
mkdir -p corpus-asic
NGFUZZ=asic build-fuzz/ngfuzz -max_len=2048 -max_total_time=600 corpus-asic
```

An input that fails is written to a file; `NGFUZZ=asic build-fuzz/ngfuzz <file>` runs it again. Without `NGFUZZ`, it lists the parts.

## macOS build

The standard build makes the application `build/ngage-emu.app`, which runs on macOS 11 or newer. Xcode's command line tools provide the compiler. To use the command line, run the program inside it:

```sh
build/ngage-emu.app/Contents/MacOS/ngage-emu --help
```

A build is for one processor, that of the Mac it is made on. libaaruformat does not build for two at once, so `CMAKE_OSX_ARCHITECTURES` cannot name both. For one application with both, as CI makes it, build each and join them:

```sh
cmake -S . -B build-arm64 -G Ninja -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build-arm64
cmake -S . -B build-x86_64 -G Ninja -DCMAKE_OSX_ARCHITECTURES=x86_64
cmake --build build-x86_64
python3 tools/package-macos.py --build build-arm64 build-x86_64 --output dist
```

## CMake presets

List the available presets with:

```sh
cmake --list-presets
```

Build the standard Windows x64 preset:

```sh
cmake --preset x64-release
cmake --build --preset x64-release
```

## Profile-guided builds

For a shared Windows x64 profile:

```sh
cmake --preset x64-release-pgo-shared
cmake --build out/build/x64-release-pgo-shared
```

This profile is included for clang-cl 22.1.3 and is intended to improve builds that match representative workloads. It does not include firmware or games. See [profiles/README.md](../profiles/README.md) for collection and sharing instructions.

To train and use a profile for your own workload:

```sh
cmake -S . -B build -G Ninja -DNGEMU_PGO=generate
cmake --build build
build/ngage-emu run game.zip
cmake -DNGEMU_PGO=use build
cmake --build build
```

Training builds run more slowly. To use an existing Clang profdata file:

```sh
cmake -S . -B build -G Ninja -DNGEMU_PGO=use -DNGEMU_PGO_PROFILE=<path-to-profdata>
cmake --build build
```

Use a compiler and target compatible with the profile. Relative profile paths are resolved from the source directory.

## CI source packages

A CI source package contains the project source and the patched AaruFormat source used for that build. Unpack it and configure with:

```sh
cmake -S . -B build -G Ninja -DFETCHCONTENT_SOURCE_DIR_AARUFORMAT=<source-directory>/third-party/aaruformat
cmake --build build
```

SDL3, SDL3_net, Nuklear and Clay are fetched separately at pinned versions.
