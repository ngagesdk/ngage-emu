cmake_minimum_required(VERSION 3.16)

# The oldest macOS the program runs on: the first on Apple silicon. Has to
# be known before project().
if(CMAKE_HOST_APPLE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS version to run on")
endif()

project(ngage-emu VERSION 0.1.0 LANGUAGES C)

# libaaruformat goes by the system's processor, not by the one built for,
# and even sets CMAKE_OSX_ARCHITECTURES from it for everything after it.
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
  if(CMAKE_OSX_ARCHITECTURES MATCHES ";")
    message(FATAL_ERROR "Build for one processor at a time and join the builds (docs/BUILD.md, macOS build)")
  endif()
  set(CMAKE_SYSTEM_PROCESSOR "${CMAKE_OSX_ARCHITECTURES}")
endif()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# SDL3 is always fetched from the official repository, pinned to a release,
# and linked statically, so a build needs nothing preinstalled.
set(NGEMU_SDL_TAG "release-3.4.22" CACHE STRING "SDL3 git tag to fetch")

include(FetchContent)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG        ${NGEMU_SDL_TAG}
  GIT_SHALLOW    TRUE
  GIT_PROGRESS   TRUE)
FetchContent_MakeAvailable(SDL3)

# SDL3_net serves the GDB remote protocol (ngage-emu run --gdb), fetched the
# same way, pinned to a release and linked statically.
set(NGEMU_SDLNET_TAG "release-3.2.0" CACHE STRING "SDL3_net git tag to fetch")
set(SDLNET_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDLNET_INSTALL OFF CACHE BOOL "" FORCE)
set(SDLNET_SHARED OFF CACHE BOOL "" FORCE)
set(SDLNET_STATIC ON CACHE BOOL "" FORCE)
set(SDLNET_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
if(NOT TARGET SDL3::SDL3)
  add_library(SDL3::SDL3 ALIAS SDL3-static)
endif()
FetchContent_Declare(SDL3_net
  GIT_REPOSITORY https://github.com/libsdl-org/SDL_net.git
  GIT_TAG        ${NGEMU_SDLNET_TAG}
  GIT_SHALLOW    TRUE
  GIT_PROGRESS   TRUE)
FetchContent_MakeAvailable(SDL3_net)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # It takes over the C99 without extensions set above, with which glibc
  # hides getaddrinfo from it.
  target_compile_definitions(SDL3_net-static PRIVATE _GNU_SOURCE)
endif()

# Memory cards from AaruFormat images (a real card's blocks with its CID,
# CSD and OCR), read with libaaruformat (LGPL 2.1), fetched the same way,
# pinned to a release and linked statically. NGEMU_AARUFORMAT=OFF builds
# without it; such images are then refused.
option(NGEMU_AARUFORMAT "Read memory card images in AaruFormat (libaaruformat)" ON)
set(NGEMU_AARUFORMAT_TAG "v1.0.0-beta.4.3" CACHE STRING "libaaruformat git tag to fetch")
if(NGEMU_AARUFORMAT)
  set(AARU_BUILD_PACKAGE ON CACHE BOOL "" FORCE) # no tests, tool or documentation
  # FLAC's hand-written assembly (for audio discs) needs NASM; not needed.
  set(WITH_ASM OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF)
  FetchContent_Declare(aaruformat
    GIT_REPOSITORY https://github.com/aaru-dps/libaaruformat.git
    GIT_TAG        ${NGEMU_AARUFORMAT_TAG}
    GIT_SUBMODULES 3rdparty/flac 3rdparty/uthash 3rdparty/xxHash 3rdparty/BLAKE3 3rdparty/zstd
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
    # Two fixes for building it with cl and clang-cl (see the script).
    PATCH_COMMAND  ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/aaruformat-windows.cmake)
  FetchContent_MakeAvailable(aaruformat)
endif()

if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(STATUS "Note: built with clang-cl instead of cl, the emulator runs about a third faster (README, Build)")
endif()
# Warnings for our own code; it compiles without any, so fix a new one at its
# cause. The dependencies' headers are system headers: no warnings from them.
set(NGEMU_WARN_STRICT -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes
  -Wmissing-prototypes -Wold-style-definition -Wundef -Wpointer-arith -Wcast-qual -Wwrite-strings
  -Wformat=2 -Wnull-dereference -Wdouble-promotion)
if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
  # clang-cl: MSVC's options (its -Wall would mean every warning there is).
  set(NGEMU_WARN /W4 ${NGEMU_WARN_STRICT})
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(NGEMU_WARN -Wall -Wextra ${NGEMU_WARN_STRICT})
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    list(APPEND NGEMU_WARN -Wduplicated-cond -Wduplicated-branches -Wlogical-op)
  endif()
elseif(MSVC)
  set(NGEMU_WARN /W4)
endif()
foreach(lib SDL3-static SDL3_Headers SDL3_net-static aaruformat)
  if(TARGET ${lib})
    # Not the target property SYSTEM, which needs CMake 3.25.
    get_target_property(dirs ${lib} INTERFACE_INCLUDE_DIRECTORIES)
    if(dirs)
      set_property(TARGET ${lib} APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${dirs})
    endif()
  endif()
endforeach()

# The dependencies are pinned and not ours to change: theirs would only hide
# the warnings of our own code.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  foreach(lib SDL3-static SDL3_net-static aaruformat blake3 xxhash zstd_static)
    if(TARGET ${lib})
      target_compile_options(${lib} PRIVATE -w)
    endif()
  endforeach()
endif()

# The front-end, ngage-emu-gui, draws its window with Nuklear and its SDL3
# backend, and Clay works out where things go: headers only, fetched the same
# way and pinned to a release.
option(NGEMU_GUI "Build the front-end ngage-emu-gui" ON)
set(NGEMU_NUKLEAR_TAG "v4.13.4" CACHE STRING "Nuklear git tag to fetch")
set(NGEMU_CLAY_TAG "v0.14" CACHE STRING "Clay git tag to fetch")
if(NGEMU_GUI)
  FetchContent_Declare(nuklear
    GIT_REPOSITORY https://github.com/Immediate-Mode-UI/Nuklear.git
    GIT_TAG        ${NGEMU_NUKLEAR_TAG}
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE)
  # SOURCE_SUBDIR: a folder that is not there, as Clay's own CMakeLists.txt
  # only builds its examples.
  FetchContent_Declare(clay
    GIT_REPOSITORY https://github.com/nicbarker/clay.git
    GIT_TAG        ${NGEMU_CLAY_TAG}
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
    SOURCE_SUBDIR  none)
  FetchContent_MakeAvailable(nuklear clay)
endif()

# Whole-program optimisation where the toolchain has it: the interpreter's
# small helpers sit in several files and need inlining across them.
include(CheckIPOSupported)
check_ipo_supported(RESULT NGEMU_IPO OUTPUT NGEMU_IPO_MSG LANGUAGES C)
option(NGEMU_FUZZ "Build the fuzzer ngfuzz (Clang on Linux)" OFF)
if(NGEMU_IPO AND NOT NGEMU_FUZZ)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
  # GCC splits a large program into partitions and places the code of each
  # on its own: past a certain size the ARM interpreter's hot code lands
  # differently and runs some 20% slower with the same instructions. One
  # partition keeps its layout.
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_link_options($<$<CONFIG:Release,RelWithDebInfo>:-flto-partition=one>)
  endif()
endif()

# Emulation core: plain C99, no SDL, no platform headers.
add_library(ngcore STATIC
  src/core/adsp.c
  src/core/cdsp.c
  src/core/air.c
  src/core/gsm.c
  src/core/c55x.c
  src/core/c55x_idle.c
  src/core/c5509.c
  src/core/bus.c
  src/core/cp15.c
  src/core/arm920t.c
  src/core/arm_block.c
  src/core/arm_jit_mem.c
  src/core/arm_jit_make.c
  src/core/arm_jit_a64.c
  src/core/arm_jit_x64.c
  src/core/arm_jit_sh4.c
  src/core/arm_exec.c
  src/core/thumb_exec.c
  src/core/romimage.c
  src/core/asic.c
  src/core/btmod.c
  src/core/btcpu.c
  src/core/tone.c
  src/core/cell.c
  src/core/pnlog.c
  src/core/testpoint.c
  src/core/tasks.c
  src/core/gprs.c
  src/core/sms.c
  src/core/battery.c
  src/core/fault.c
  src/core/flash.c
  src/core/simcard.c
  src/core/imei.c
  src/core/mmccid.c
  src/core/mmc.c
  src/core/nokiafw.c
  src/core/model.c
  src/core/machine.c
  src/core/log.c)
target_include_directories(ngcore PUBLIC src/core)

# The JIT's SH-4 half in a program for another processor of 32 bits, with a
# simulator that runs its code (docs/BUILD.md, "The SH-4 JIT").
option(NGEMU_SH4_SIM "Run the JIT's SH-4 half in a simulator (32-bit builds only)" OFF)
if(NGEMU_SH4_SIM)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "NGEMU_SH4_SIM needs a 32-bit build")
  endif()
  target_sources(ngcore PRIVATE tests/sh4sim.c)
  target_compile_definitions(ngcore PUBLIC NG_JIT_SH4=1)
  add_executable(sh4check tests/sh4check.c tests/sh4sim.c)
  target_link_libraries(sh4check PRIVATE ngcore)
  target_compile_options(sh4check PRIVATE ${NGEMU_WARN})
endif()
target_compile_options(ngcore PRIVATE ${NGEMU_WARN})
if(UNIX AND NOT APPLE)
  target_link_libraries(ngcore PUBLIC m)
endif()

# btwsl.c builds tools/bthci.c inside WSL, from this copy of its source.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS tools/bthci.c)
file(READ tools/bthci.c NGEMU_BTHCI HEX)
string(REGEX REPLACE "(..)" "0x\\1," NGEMU_BTHCI "${NGEMU_BTHCI}")
file(CONFIGURE OUTPUT generated/bthci_src.h
  CONTENT "static const unsigned char bthci_src[] = {${NGEMU_BTHCI}};\n" @ONLY)
set_source_files_properties(src/frontend/btwsl.c PROPERTIES INCLUDE_DIRECTORIES
  ${CMAKE_CURRENT_BINARY_DIR}/generated)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Compiled here only to see its warnings.
  add_library(bthci OBJECT tools/bthci.c)
  target_compile_options(bthci PRIVATE ${NGEMU_WARN})
endif()

# Command-line frontend with the SDL3 backend.
add_executable(ngage-emu src/frontend/main.c src/frontend/sdl_host.c src/frontend/input.c
  src/frontend/card.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c src/frontend/nokiadat.c src/frontend/aaruimg.c
  src/frontend/crash.c src/frontend/gdbstub.c src/frontend/gdbnet.c src/frontend/fbusnet.c src/frontend/monitor.c src/frontend/monnet.c
  src/frontend/atcmd.c src/frontend/serial.c src/frontend/modem.c src/frontend/bthost.c src/frontend/btwsl.c src/frontend/netgw.c src/frontend/fwlib.c)
target_link_libraries(ngage-emu PRIVATE ngcore SDL3::SDL3-static SDL3_net::SDL3_net-static)
if(WIN32)
  target_link_libraries(ngage-emu PRIVATE setupapi winusb) # serial.c: listing the serial ports; bthost.c: USB Bluetooth
endif()
if(NGEMU_AARUFORMAT)
  target_link_libraries(ngage-emu PRIVATE aaruformat)
  target_compile_definitions(ngage-emu PRIVATE NGEMU_AARUFORMAT)
endif()
target_compile_options(ngage-emu PRIVATE ${NGEMU_WARN})
if(APPLE)
  # An application to start from the Finder. The command line's program is
  # ngage-emu.app/Contents/MacOS/ngage-emu.
  set_target_properties(ngage-emu PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in
    MACOSX_BUNDLE_BUNDLE_NAME ngage-emu
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.ngagesdk.ngage-emu
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_COPYRIGHT "Copyright 2026 Michael Fitzmayer")
endif()

# The front-end: a window that starts ngage-emu and talks to it.
if(NGEMU_GUI)
  # The code of Nuklear and Clay, apart from ours: built without our warnings.
  add_library(ngguilibs STATIC src/gui/nk.c src/gui/clay.c)
  target_include_directories(ngguilibs SYSTEM PUBLIC ${nuklear_SOURCE_DIR} ${nuklear_SOURCE_DIR}/demo/sdl3_renderer ${clay_SOURCE_DIR})
  target_link_libraries(ngguilibs PUBLIC SDL3::SDL3-static)
  add_executable(ngage-emu-gui WIN32 src/gui/main.c src/gui/run.c src/gui/ui.c src/gui/layout.c src/gui/battview.c src/gui/connview.c src/gui/faultview.c src/gui/memview.c src/gui/msgview.c src/gui/pointview.c src/gui/taskview.c src/gui/modemview.c src/gui/msgname.c
    src/gui/options.c src/gui/client.c src/gui/readings.c src/gui/theme.c src/gui/fwview.c src/frontend/atcmd.c src/frontend/fwlib.c)
  target_include_directories(ngage-emu-gui PRIVATE src/frontend)
  target_link_libraries(ngage-emu-gui PRIVATE ngcore ngguilibs SDL3::SDL3-static SDL3_net::SDL3_net-static)
  target_compile_options(ngage-emu-gui PRIVATE ${NGEMU_WARN})
  add_dependencies(ngage-emu-gui ngage-emu) # it starts the one next to it
endif()

# Profile-guided optimisation (README, "A faster build"): configure with
# NGEMU_PGO=generate, build, run the emulator the way it is meant to be
# fast (boot, play a game), then configure the same build folder with
# NGEMU_PGO=use and build again. Only the compiler's arrangement of the
# code changes, not what it computes. The emulator's own code only, not
# SDL's.
set(NGEMU_PGO "" CACHE STRING "Profile-guided optimisation: generate, use, or empty for none")
set(NGEMU_PGO_PROFILE "" CACHE FILEPATH "Pre-merged Clang profile for NGEMU_PGO=use (empty for local training)")
set(NGEMU_PGO_DIR "${CMAKE_BINARY_DIR}/pgo")
if(NGEMU_PGO_PROFILE AND (NOT NGEMU_PGO STREQUAL "use" OR NOT CMAKE_C_COMPILER_ID MATCHES "^(AppleClang|Clang)$"))
  message(FATAL_ERROR "NGEMU_PGO_PROFILE requires NGEMU_PGO=use and Clang or clang-cl")
endif()
if(NGEMU_PGO)
  if(NOT NGEMU_PGO MATCHES "^(generate|use)$")
    message(FATAL_ERROR "NGEMU_PGO must be generate, use or empty, not ${NGEMU_PGO}")
  endif()
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    file(MAKE_DIRECTORY "${NGEMU_PGO_DIR}")
    if(NGEMU_PGO STREQUAL "generate")
      set(NGEMU_PGO_FLAGS -fprofile-generate -fprofile-update=single "-fprofile-dir=${NGEMU_PGO_DIR}")
      target_link_options(ngcore INTERFACE -fprofile-generate)
    else()
      # Code changed since the run keeps its profile only where it still fits.
      set(NGEMU_PGO_FLAGS -fprofile-use -fprofile-partial-training -Wno-coverage-mismatch "-fprofile-dir=${NGEMU_PGO_DIR}")
    endif()
    target_compile_options(ngcore PRIVATE ${NGEMU_PGO_FLAGS})
    target_compile_options(ngage-emu PRIVATE ${NGEMU_PGO_FLAGS})
  elseif(CMAKE_C_COMPILER_ID MATCHES "^(AppleClang|Clang)$")
    # clang and clang-cl: each run writes a .profraw file into pgo/; the
    # use step merges them with llvm-profdata when it is configured.
    get_filename_component(NGEMU_CLANG_BIN "${CMAKE_C_COMPILER}" DIRECTORY)
    file(MAKE_DIRECTORY "${NGEMU_PGO_DIR}")
    set(NGEMU_PGO_MERGE_ARGS "-DPGO_DIR=${NGEMU_PGO_DIR}"
        "-DPGO_COMPILER=${CMAKE_C_COMPILER}"
        "-DPGO_COMPILER_VERSION=${CMAKE_C_COMPILER_VERSION}"
        -P "${CMAKE_SOURCE_DIR}/cmake/merge-clang-pgo.cmake")
    if(NGEMU_PGO STREQUAL "generate")
      set(NGEMU_PGO_FLAGS "-fprofile-instr-generate=${NGEMU_PGO_DIR}/ngage-emu-%p.profraw")
      add_custom_target(pgo-export
        COMMAND "${CMAKE_COMMAND}" "-DPGO_OUTPUT=${NGEMU_PGO_DIR}/ngage-emu.profdata" ${NGEMU_PGO_MERGE_ARGS}
        VERBATIM)
      if(WIN32 AND MSVC AND CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        add_custom_target(pgo-update-shared
          COMMAND "${CMAKE_COMMAND}" "-DPGO_OUTPUT=${CMAKE_SOURCE_DIR}/profiles/windows-clang-x64.profdata"
                  "-DPGO_REQUIRED_COMPILER_VERSION=22.1.3" ${NGEMU_PGO_MERGE_ARGS}
          VERBATIM)
      endif()
      if(MSVC)
        # clang-cl links through lld-link, which does not add the
        # profiling runtime by itself.
        file(GLOB NGEMU_CLANG_PROFILE_RT
             "${NGEMU_CLANG_BIN}/../lib/clang/*/lib/windows/clang_rt.profile-x86_64.lib")
        if(NOT NGEMU_CLANG_PROFILE_RT)
          message(FATAL_ERROR "NGEMU_PGO: clang_rt.profile-x86_64.lib not found next to ${CMAKE_C_COMPILER}")
        endif()
        list(GET NGEMU_CLANG_PROFILE_RT 0 NGEMU_CLANG_PROFILE_RT)
        target_link_libraries(ngcore INTERFACE "${NGEMU_CLANG_PROFILE_RT}")
      else()
        target_link_options(ngcore INTERFACE -fprofile-instr-generate)
      endif()
    else()
      if(NGEMU_PGO_PROFILE)
        get_filename_component(NGEMU_CLANG_PROFILE "${NGEMU_PGO_PROFILE}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
        if(NOT EXISTS "${NGEMU_CLANG_PROFILE}" OR IS_DIRECTORY "${NGEMU_CLANG_PROFILE}")
          message(FATAL_ERROR "NGEMU_PGO=use: profile not found: ${NGEMU_CLANG_PROFILE}")
        endif()
        message(STATUS "Using Clang profile: ${NGEMU_CLANG_PROFILE}")
      else()
        set(NGEMU_CLANG_PROFILE "${NGEMU_PGO_DIR}/ngage-emu.profdata")
        execute_process(COMMAND "${CMAKE_COMMAND}" "-DPGO_OUTPUT=${NGEMU_CLANG_PROFILE}" ${NGEMU_PGO_MERGE_ARGS}
                        RESULT_VARIABLE NGEMU_MERGE_RESULT)
        if(NOT NGEMU_MERGE_RESULT STREQUAL "0")
          message(FATAL_ERROR "NGEMU_PGO=use: profile merge failed")
        endif()
      endif()
      set(NGEMU_PGO_FLAGS "-fprofile-instr-use=${NGEMU_CLANG_PROFILE}" -Wno-profile-instr-unprofiled)
      if(NOT NGEMU_PGO_PROFILE)
        # Keep the existing local-training behaviour for changed code.
        list(APPEND NGEMU_PGO_FLAGS -Wno-profile-instr-out-of-date)
      endif()
      foreach(NGEMU_PGO_TARGET ngcore ngage-emu)
        get_target_property(NGEMU_PGO_SOURCES ${NGEMU_PGO_TARGET} SOURCES)
        set_property(SOURCE ${NGEMU_PGO_SOURCES} APPEND PROPERTY OBJECT_DEPENDS "${NGEMU_CLANG_PROFILE}")
      endforeach()
    endif()
    target_compile_options(ngcore PRIVATE ${NGEMU_PGO_FLAGS})
    target_compile_options(ngage-emu PRIVATE ${NGEMU_PGO_FLAGS})
  elseif(MSVC)
    if(NOT NGEMU_IPO)
      message(FATAL_ERROR "NGEMU_PGO needs whole-program optimisation (/GL), which is off: ${NGEMU_IPO_MSG}")
    endif()
    # The profile (ngage-emu.pgd) and the run's counts (ngage-emu!N.pgc)
    # sit next to the executable, where the linker looks for both. The
    # instrumented build needs the compiler's pgort140.dll: run it from a
    # Visual Studio developer prompt.
    if(NGEMU_PGO STREQUAL "generate")
      target_link_options(ngage-emu PRIVATE /LTCG /GENPROFILE)
    else()
      target_link_options(ngage-emu PRIVATE /LTCG /USEPROFILE)
    endif()
  else()
    message(WARNING "NGEMU_PGO: not supported for ${CMAKE_C_COMPILER_ID}; building without it")
  endif()
  target_compile_definitions(ngage-emu PRIVATE NGEMU_PGO_MODE="${NGEMU_PGO}") # for --profile
  message(STATUS "Profile-guided optimisation: ${NGEMU_PGO}")
endif()

# CPU and MMU conformance tests (no SDL).
enable_testing()
add_executable(ngcore-tests tests/test_main.c tests/test_cpu.c tests/test_mmu.c tests/test_mem.c tests/test_imei.c tests/test_mmccid.c tests/test_mmc.c tests/test_nokiafw.c tests/test_flash.c tests/test_simcard.c tests/test_asic.c tests/test_c55x.c tests/test_c5509.c tests/test_tone.c tests/test_cell.c tests/test_gsm.c tests/test_gprs.c tests/test_btmod.c tests/test_gdb.c src/frontend/gdbstub.c tests/test_monitor.c tests/test_fault.c tests/test_battery.c tests/test_model.c tests/test_jit.c src/frontend/monitor.c)
target_include_directories(ngcore-tests PRIVATE src/frontend)
target_link_libraries(ngcore-tests PRIVATE ngcore)
target_compile_options(ngcore-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngcore-tests COMMAND ngcore-tests)

# Input mapping tests (keyboard/gamepad to N-Gage keys; needs SDL, no window).
add_executable(ngfront-tests tests/test_input.c src/frontend/input.c
  tests/test_card.c src/frontend/card.c src/frontend/aaruimg.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c src/frontend/nokiadat.c
  tests/test_modem.c tests/test_bthost.c tests/test_netgw.c src/frontend/atcmd.c src/frontend/serial.c src/frontend/modem.c src/frontend/bthost.c src/frontend/btwsl.c src/frontend/netgw.c
  tests/test_gui.c src/gui/options.c src/gui/client.c src/gui/msgname.c src/gui/readings.c src/frontend/monitor.c src/frontend/monnet.c)
target_include_directories(ngfront-tests PRIVATE src/frontend src/gui)
target_link_libraries(ngfront-tests PRIVATE ngcore SDL3::SDL3-static SDL3_net::SDL3_net-static)
if(WIN32)
  target_link_libraries(ngfront-tests PRIVATE setupapi winusb)
endif()
target_compile_options(ngfront-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngfront-tests COMMAND ngfront-tests)

# First-run and replacement tests use a private data directory and mock dialogs.
add_executable(ngsetup-tests tests/test_setup.c src/frontend/sdl_host.c src/frontend/input.c
  src/frontend/card.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c src/frontend/nokiadat.c src/frontend/aaruimg.c
  src/frontend/crash.c src/frontend/gdbstub.c src/frontend/gdbnet.c src/frontend/fbusnet.c src/frontend/monitor.c src/frontend/monnet.c
  src/frontend/atcmd.c src/frontend/serial.c src/frontend/modem.c src/frontend/bthost.c src/frontend/btwsl.c src/frontend/netgw.c src/frontend/fwlib.c)
target_include_directories(ngsetup-tests PRIVATE src/frontend)
target_link_libraries(ngsetup-tests PRIVATE ngcore SDL3::SDL3-static SDL3_net::SDL3_net-static)
if(WIN32)
  target_link_libraries(ngsetup-tests PRIVATE setupapi winusb)
endif()
if(NGEMU_AARUFORMAT)
  target_link_libraries(ngsetup-tests PRIVATE aaruformat)
  target_compile_definitions(ngsetup-tests PRIVATE NGEMU_AARUFORMAT)
endif()
target_compile_options(ngsetup-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngsetup-tests COMMAND ngsetup-tests)

# The whole phone run by two engines side by side and compared; needs the
# installed firmware, so ctest does not run it (docs/BUILD.md, Lockstep).
add_executable(nglockstep tests/lockstep.c)
target_link_libraries(nglockstep PRIVATE ngcore)
target_compile_options(nglockstep PRIVATE ${NGEMU_WARN})

# Fuzzing with Clang's libFuzzer and its sanitizers (docs/BUILD.md, Fuzzing).
# As tests, each part gets a short run with a fixed seed.
if(NGEMU_FUZZ)
  if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR MSVC)
    message(FATAL_ERROR "NGEMU_FUZZ needs Clang on Linux")
  endif()
  get_target_property(NGEMU_CORE ngcore SOURCES)
  add_executable(ngfuzz tests/fuzz/fuzz.c tests/fuzz/fuzz_net.c ${NGEMU_CORE}
    src/frontend/card.c src/frontend/aaruimg.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c
    src/frontend/gdbstub.c src/frontend/monitor.c src/frontend/atcmd.c)
  target_include_directories(ngfuzz PRIVATE src/core src/frontend)
  target_link_libraries(ngfuzz PRIVATE SDL3::SDL3-static SDL3_net::SDL3_net-static)
  target_compile_options(ngfuzz PRIVATE ${NGEMU_WARN} -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined)
  target_link_options(ngfuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  foreach(part fat zip firmware gdb monitor modem net arm sim asic dsp c5509)
    add_test(NAME ngfuzz-${part} COMMAND ngfuzz -seed=1 -runs=20000 -max_total_time=60 -timeout=30 -max_len=2048
      -artifact_prefix=ngfuzz-${part}-)
    set_tests_properties(ngfuzz-${part} PROPERTIES ENVIRONMENT "NGFUZZ=${part}")
  endforeach()
endif()
