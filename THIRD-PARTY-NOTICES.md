# Third-party notices

ngage-emu itself is under the MIT license, see [LICENSE.md](LICENSE.md). It is built with the software listed here, which belongs to its authors and stays under their licenses.

This repository has no copies of these libraries: CMake fetches them, at the versions below, when the project is built. The downloads contain them in compiled form. The full license texts are in the `licenses` folder of the Windows and macOS downloads and of `ngbox.zip`, and in the source of each project.

## Emulator and front-end

| Software | Version | License | Copyright | Used for |
| --- | --- | --- | --- | --- |
| [SDL3](https://github.com/libsdl-org/SDL) | 3.4.22 | zlib | 1997-2026 Sam Lantinga | Window, input, sound |
| [SDL3_net](https://github.com/libsdl-org/SDL_net) | 3.2.0 | zlib | 1997-2026 Sam Lantinga | Network connections |
| [libaaruformat](https://github.com/aaru-dps/libaaruformat) | 1.0.0-beta.4.3, patched | LGPL 2.1 or later | 2019-2026 Natalia Portillo | Memory card images in AaruFormat |
| [Nuklear](https://github.com/Immediate-Mode-UI/Nuklear) | 4.13.4 | MIT or public domain | 2017 Micha Mettke | Front-end only: widgets |
| [Clay](https://github.com/nicbarker/clay) | 0.14 | zlib | 2024 Nic Barker | Front-end only: layout |

### Code inside these libraries

| Software | Part of | License | Copyright |
| --- | --- | --- | --- |
| [HIDAPI](https://github.com/libusb/hidapi) | SDL3 | GPL 3, BSD or the original HIDAPI license; used here under the original one | 2009 Alan Ott, Signal 11 Software; 2022 libusb/hidapi Team |
| yuv2rgb | SDL3 | BSD 3-Clause | 2016 Adrien Descamps |
| Math functions from fdlibm | SDL3 | [Sun's notice](#sun-notice) | 1993 Sun Microsystems, Inc. |
| Controller type list | SDL3 | zlib | Valve Corporation |
| stb_image, miniz | SDL3 | Public domain | Sean Barrett; Rich Geldreich |
| stb_truetype, stb_rect_pack | Nuklear | [MIT](#mit-license) or public domain | 2017 Sean Barrett |
| [ProggyClean](https://github.com/bluescan/proggyfonts) font | Nuklear | [MIT](#mit-license) | 2004, 2005 Tristan Grimmer |
| [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) | libaaruformat | CC0, Apache 2.0 or Apache 2.0 with LLVM exception | The BLAKE3 authors |
| [FLAC](https://github.com/xiph/flac) (libFLAC) | libaaruformat | BSD 3-Clause | 2000-2009 Josh Coalson; 2011-2025 Xiph.Org Foundation |
| [LZMA SDK](https://www.7-zip.org/sdk.html) 21.03 beta | libaaruformat | Public domain | Igor Pavlov |
| [uthash](https://github.com/troydhanson/uthash) | libaaruformat | BSD 1-Clause | 2005-2026 Troy D. Hanson |
| [xxHash](https://github.com/Cyan4973/xxHash) | libaaruformat | BSD 2-Clause | 2012-2021 Yann Collet |
| [Zstandard](https://github.com/facebook/zstd) | libaaruformat | BSD 3-Clause or GPL 2; used here under BSD | Meta Platforms, Inc. and affiliates |
| SpamSum | libaaruformat | LGPL 2.1 or later | 2002 Andrew Tridgell; 2006 ManTech International Corporation; 2013 Helmut Grohne |
| MD5 | libaaruformat | Public domain | Alexander Peslyak |
| [sse2neon](https://github.com/DLTcollab/sse2neon) (parts, ARM only) | libaaruformat | [MIT](#mit-license) | sse2neon.h contributors |

### libaaruformat and the LGPL

libaaruformat is linked statically into `ngage-emu`. Its license is in `licenses/AaruFormat.txt` in the downloads. You may change the library and build the emulator with your changed version:

- `ngage-emu-windows-x64-source.zip`, next to the downloads, has the complete source of the emulator and of the patched library used for the Windows and macOS downloads. The changes to the library are in [cmake/aaruformat-windows.cmake](cmake/aaruformat-windows.cmake).
- [Building the project](docs/BUILD.md) shows how to build with a library source folder of your own (`FETCHCONTENT_SOURCE_DIR_AARUFORMAT`).

A build with `-DNGEMU_AARUFORMAT=OFF` does not contain the library.

## Programs for the phone

The programs in `device/` are built with the [N-Gage SDK](https://github.com/ngagesdk/ngage-toolchain), whose toolchain is under the MIT license, copyright 2025 Michael Fitzmayer. Its runtime library has parts of LLVM's compiler-rt, under Apache 2.0 with LLVM exception.

`phantomos.bin` in the packages is the [Linux](https://kernel.org) kernel 6.18.71 with the N-Gage's part from `device/phantomos/overlay`, under the GNU General Public License, version 2 (`licenses/Linux.txt`). Its source is `linux-6.18.71.tar.xz` in the same release together with `device/phantomos`. The programs in it use the kernel's nolibc (LGPL-2.1 or MIT) and fonts.

`nglinux.zip` has the GameComms libraries of [PhantomLink](https://github.com/ngagesdk/PhantomLink), unchanged from its release, under the MIT license, copyright 2023-2026 Michael Fitzmayer; its Bluetooth search for a bridge is based on an example of Nokia's SDK, copyright 2002 Nokia. They are not in this repository. Linux's games layer and user interface are built with PhantomLink's message code and its table for Blowfish, under the same MIT license: a copy is in `device/phantomos/symbian/phantomlink`.

`nglinux/bin/busybox` in `nglinux.zip` is [BusyBox](https://busybox.net) 1.37.0, unchanged, under the GNU General Public License, version 2 (`licenses/BusyBox.txt`), linked with the C library [musl](https://musl.libc.org) 1.2.5, unchanged, under the MIT license, copyright 2005-2020 Rich Felker and others (`licenses/musl.txt`). The sources of both, `busybox-1.37.0.tar.bz2` and `musl-1.2.5.tar.gz`, are in the same release; how it is built and configured is in `device/phantomos/busybox`.

`nglinux/bin/gnuboy` in `nglinux.zip` is [gnuboy](https://github.com/rofl0r/gnuboy) 1.0.3 (commit 4c2f6c4) by Laguna, Gilgamesh and others, under the GNU General Public License, version 2 or later (`licenses/gnuboy.txt`), linked with musl. Changed in December 2026: `device/phantomos/gnuboy` has the N-Gage's screen, keys, sound and menu in place of its own, and ARM code for its processor and display; its `build.sh` says what is changed in the rest. The source, `gnuboy-4c2f6c4.tar.gz`, is in the same release.

`nglinux/bin/nanojava` in `nglinux.zip` is [Nano-Java](https://github.com/mostazaniikkkk/Nano-Java) (commit 12e4f9b), dedicated to the public domain under CC0 1.0 (`licenses/Nano-Java.txt`), linked with musl. Its font comes from DejaVu and Bitstream Vera, copyright 2003 Bitstream, Inc. (`licenses/DejaVu.txt`). `device/phantomos/nanojava` has the N-Gage's screen, keys, sound and menu, and its `build.sh` says what is changed in the rest.

The user interface of `device/phantomos` has icons of [Lucide](https://lucide.dev) 1.96.0, under the ISC license, copyright 2026 Lucide Icons and Contributors; some come from Feather, under the MIT license, copyright 2013-present Cole Bemis. The icons and the full text are in `device/phantomos/ui/icons`.

The word files in `nglinux.zip` (`nglinux/words/*.ngw`) are made by `device/phantomos/tools/words.py` out of the word lists of [FrequencyWords](https://github.com/hermitdave/FrequencyWords) by Hermit Dave, from the subtitles of [OpenSubtitles](https://www.opensubtitles.org) 2018 (corpus by [OPUS](https://opus.nlpl.eu)). The lists are under the [Creative Commons Attribution-ShareAlike 4.0 International](https://creativecommons.org/licenses/by-sa/4.0/) license, and so are these files. Changed: words left out, some capitals and English short forms added, frequencies as logarithms, another format. They are not in this repository.

## ngbox firmware

| Software | License | Copyright |
| --- | --- | --- |
| [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk) 2.3.0 | BSD 3-Clause | 2020 Raspberry Pi (Trading) Ltd. |
| [TinyUSB](https://github.com/hathach/tinyusb), at the version the Pico SDK names | MIT | Ha Thach (tinyusb.org) |
| [newlib](https://sourceware.org/newlib/) | Several BSD-style licenses | Red Hat, Inc. and others |

## Python tools

`tools/ngflash` can use [pyftdi](https://github.com/eblot/pyftdi), [libusb-package](https://github.com/pyocd/libusb-package) and [pyserial](https://github.com/pyserial/pyserial) if you install them. They are not part of this project or its downloads.

## License texts

The texts here are those that the libraries' own license files do not include.

### MIT license

For stb_truetype, stb_rect_pack, ProggyClean and sse2neon, each with its copyright from the table above:

```text
Copyright (c) 2017 Sean Barrett
Copyright (c) 2004, 2005 Tristan Grimmer
Copyright sse2neon.h contributors

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### Sun notice

```text
Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.

Developed at SunPro, a Sun Microsystems, Inc. business.
Permission to use, copy, modify, and distribute this
software is freely granted, provided that this notice
is preserved.
```
