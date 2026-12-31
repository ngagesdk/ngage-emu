"""License texts that go with the packaged programs: name in the package, path in _deps."""

# Files from the project itself.
DOCUMENTS = ("README.md", "LICENSE.md", "THIRD-PARTY-NOTICES.md")

NOTICES = {
    "SDL3.txt": "sdl3-src/LICENSE.txt",
    "SDL3-HIDAPI.txt": "sdl3-src/src/hidapi/LICENSE.txt",
    "SDL3-HIDAPI-original.txt": "sdl3-src/src/hidapi/LICENSE-orig.txt",
    "SDL3-yuv2rgb.txt": "sdl3-src/src/video/yuv2rgb/LICENSE",
    "SDL3_net.txt": "sdl3_net-src/LICENSE.txt",
    "AaruFormat.txt": "aaruformat-src/LICENSE",
    "BLAKE3-Apache.txt": "aaruformat-src/3rdparty/BLAKE3/LICENSE_A2",
    "BLAKE3-LLVM.txt": "aaruformat-src/3rdparty/BLAKE3/LICENSE_A2LLVM",
    "BLAKE3-CC0.txt": "aaruformat-src/3rdparty/BLAKE3/LICENSE_CC0",
    "FLAC-Xiph.txt": "aaruformat-src/3rdparty/flac/COPYING.Xiph",
    "FLAC-LGPL.txt": "aaruformat-src/3rdparty/flac/COPYING.LGPL",
    "FLAC-GPL.txt": "aaruformat-src/3rdparty/flac/COPYING.GPL",
    "FLAC-FDL.txt": "aaruformat-src/3rdparty/flac/COPYING.FDL",
    "LZMA.txt": "aaruformat-src/3rdparty/lzma-21.03beta/DOC/lzma-sdk.txt",
    "uthash.txt": "aaruformat-src/3rdparty/uthash/LICENSE",
    "xxHash.txt": "aaruformat-src/3rdparty/xxHash/LICENSE",
    "zstd.txt": "aaruformat-src/3rdparty/zstd/LICENSE",
}

# With Linux for the phone (device/phantomos), if it is packaged: name in the
# package, path in the folder that the CI job phantomos makes.
LINUX_NOTICES = {
    "Linux.txt": "licenses/Linux.txt",
    "Linux-GPL-2.0.txt": "licenses/GPL-2.0.txt",
    "Lucide.txt": "licenses/Lucide.txt",
}

# What only the front-end uses.
GUI_NOTICES = {
    "Clay.txt": "clay-src/LICENSE.md",
    "Nuklear.txt": "nuklear-src/LICENSE",
}
