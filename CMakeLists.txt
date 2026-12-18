cmake_minimum_required(VERSION 3.16)
project(ngage-emu VERSION 0.1.0 LANGUAGES C)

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
  # Its headers are someone else's: no warnings from them in ours.
  set_target_properties(aaruformat PROPERTIES SYSTEM ON)
endif()

if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(STATUS "Note: built with clang-cl instead of cl, the emulator runs about a third faster (README, Build)")
endif()
if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
  # clang-cl: MSVC's options (its -Wall would mean every warning there is).
  set(NGEMU_WARN /W4 -Wno-unused-parameter)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(NGEMU_WARN -Wall -Wextra -pedantic -Wno-unused-parameter)
elseif(MSVC)
  set(NGEMU_WARN /W4 /wd4100)
endif()

# Whole-program optimisation where the toolchain has it: the interpreter's
# small helpers sit in several files and need inlining across them.
include(CheckIPOSupported)
check_ipo_supported(RESULT NGEMU_IPO OUTPUT NGEMU_IPO_MSG LANGUAGES C)
if(NGEMU_IPO)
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
  src/core/c55x.c
  src/core/c5509.c
  src/core/bus.c
  src/core/cp15.c
  src/core/arm920t.c
  src/core/arm_exec.c
  src/core/thumb_exec.c
  src/core/romimage.c
  src/core/asic.c
  src/core/tone.c
  src/core/cell.c
  src/core/flash.c
  src/core/simcard.c
  src/core/imei.c
  src/core/mmccid.c
  src/core/mmc.c
  src/core/nokiafw.c
  src/core/machine.c
  src/core/log.c)
target_include_directories(ngcore PUBLIC src/core)
target_compile_options(ngcore PRIVATE ${NGEMU_WARN})

# Command-line frontend with the SDL3 backend.
add_executable(ngage-emu src/frontend/main.c src/frontend/sdl_host.c src/frontend/input.c
  src/frontend/card.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c src/frontend/aaruimg.c
  src/frontend/crash.c src/frontend/gdbstub.c src/frontend/gdbnet.c)
target_link_libraries(ngage-emu PRIVATE ngcore SDL3::SDL3-static SDL3_net::SDL3_net-static)
if(NGEMU_AARUFORMAT)
  target_link_libraries(ngage-emu PRIVATE aaruformat)
  target_compile_definitions(ngage-emu PRIVATE NGEMU_AARUFORMAT)
endif()
target_compile_options(ngage-emu PRIVATE ${NGEMU_WARN})

# Profile-guided optimisation (README, "A faster build"): configure with
# NGEMU_PGO=generate, build, run the emulator the way it is meant to be
# fast (boot, play a game), then configure the same build folder with
# NGEMU_PGO=use and build again. Only the compiler's arrangement of the
# code changes, not what it computes. The emulator's own code only, not
# SDL's.
set(NGEMU_PGO "" CACHE STRING "Profile-guided optimisation: generate, use, or empty for none")
set(NGEMU_PGO_DIR "${CMAKE_BINARY_DIR}/pgo")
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
  elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    # clang and clang-cl: each run writes a .profraw file into pgo/; the
    # use step merges them with llvm-profdata when it is configured.
    get_filename_component(NGEMU_CLANG_BIN "${CMAKE_C_COMPILER}" DIRECTORY)
    file(MAKE_DIRECTORY "${NGEMU_PGO_DIR}")
    if(NGEMU_PGO STREQUAL "generate")
      set(NGEMU_PGO_FLAGS "-fprofile-instr-generate=${NGEMU_PGO_DIR}/ngage-emu-%p.profraw")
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
      # The one of the compiler's own version: next to the compiler (where
      # a link such as /usr/bin/clang leads), or with its version number.
      get_filename_component(NGEMU_CLANG_REAL "${CMAKE_C_COMPILER}" REALPATH)
      get_filename_component(NGEMU_CLANG_REAL "${NGEMU_CLANG_REAL}" DIRECTORY)
      string(REGEX MATCH "^[0-9]+" NGEMU_CLANG_MAJOR "${CMAKE_C_COMPILER_VERSION}")
      find_program(NGEMU_LLVM_PROFDATA NAMES llvm-profdata llvm-profdata-${NGEMU_CLANG_MAJOR}
                   HINTS "${NGEMU_CLANG_REAL}" "${NGEMU_CLANG_BIN}")
      file(GLOB NGEMU_PROFRAW "${NGEMU_PGO_DIR}/*.profraw")
      if(NOT NGEMU_LLVM_PROFDATA)
        message(FATAL_ERROR "NGEMU_PGO=use: llvm-profdata not found next to ${CMAKE_C_COMPILER}")
      endif()
      if(NOT NGEMU_PROFRAW)
        message(FATAL_ERROR "NGEMU_PGO=use: no profile in ${NGEMU_PGO_DIR}: build with NGEMU_PGO=generate and run the emulator first")
      endif()
      execute_process(COMMAND "${NGEMU_LLVM_PROFDATA}" merge -o "${NGEMU_PGO_DIR}/ngage-emu.profdata" ${NGEMU_PROFRAW}
                      RESULT_VARIABLE NGEMU_MERGE_RESULT)
      if(NOT NGEMU_MERGE_RESULT EQUAL 0)
        message(FATAL_ERROR "NGEMU_PGO=use: llvm-profdata could not merge the profile")
      endif()
      # Code changed since the run keeps its profile only where it still fits.
      set(NGEMU_PGO_FLAGS "-fprofile-instr-use=${NGEMU_PGO_DIR}/ngage-emu.profdata"
          -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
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
add_executable(ngcore-tests tests/test_main.c tests/test_cpu.c tests/test_mmu.c tests/test_imei.c tests/test_mmccid.c tests/test_mmc.c tests/test_nokiafw.c tests/test_flash.c tests/test_simcard.c tests/test_asic.c tests/test_c55x.c tests/test_c5509.c tests/test_tone.c tests/test_cell.c tests/test_gdb.c src/frontend/gdbstub.c)
target_include_directories(ngcore-tests PRIVATE src/frontend)
target_link_libraries(ngcore-tests PRIVATE ngcore)
target_compile_options(ngcore-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngcore-tests COMMAND ngcore-tests)

# Input mapping tests (keyboard/gamepad to N-Gage keys; needs SDL, no window).
add_executable(ngfront-tests tests/test_input.c src/frontend/input.c
  tests/test_card.c src/frontend/card.c src/frontend/aaruimg.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c)
target_include_directories(ngfront-tests PRIVATE src/frontend)
target_link_libraries(ngfront-tests PRIVATE ngcore SDL3::SDL3-static)
target_compile_options(ngfront-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngfront-tests COMMAND ngfront-tests)
