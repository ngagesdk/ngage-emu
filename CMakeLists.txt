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

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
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
  src/frontend/card.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c)
target_link_libraries(ngage-emu PRIVATE ngcore SDL3::SDL3-static)
target_compile_options(ngage-emu PRIVATE ${NGEMU_WARN})

# CPU and MMU conformance tests (no SDL).
enable_testing()
add_executable(ngcore-tests tests/test_main.c tests/test_cpu.c tests/test_mmu.c tests/test_imei.c tests/test_mmccid.c tests/test_mmc.c tests/test_nokiafw.c tests/test_flash.c tests/test_simcard.c tests/test_asic.c tests/test_c55x.c tests/test_c5509.c tests/test_tone.c tests/test_cell.c)
target_link_libraries(ngcore-tests PRIVATE ngcore)
target_compile_options(ngcore-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngcore-tests COMMAND ngcore-tests)

# Input mapping tests (keyboard/gamepad to N-Gage keys; needs SDL, no window).
add_executable(ngfront-tests tests/test_input.c src/frontend/input.c
  tests/test_card.c src/frontend/fatimg.c src/frontend/zipread.c src/frontend/ecp.c)
target_include_directories(ngfront-tests PRIVATE src/frontend)
target_link_libraries(ngfront-tests PRIVATE ngcore SDL3::SDL3-static)
target_compile_options(ngfront-tests PRIVATE ${NGEMU_WARN})
add_test(NAME ngfront-tests COMMAND ngfront-tests)
