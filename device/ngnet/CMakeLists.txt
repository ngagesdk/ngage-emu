# ngnet: makes a GPRS access point and opens Internet connections with it, to
# try the emulator's simulated network (docs/USAGE.md).
#
#   cmake --preset ngage-release
#   cmake --build out/build/ngage-release
#   ngage-emu run --app out/build/ngage-release/ngnet.exe <folder with ngnet.txt>
cmake_minimum_required(VERSION 3.19)
project(ngnet CXX)

# Our code compiles without warnings; fix a new one at its cause. For Symbian's
# GCC 2.9, which has -W for -Wextra.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-W;-pedantic;-Wshadow;-Wconversion;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings>")

add_executable(ngnet src/ngnet.cpp)
ngage_gcc2_sources(src/ngnet.cpp)
ngage_exe(ngnet UID3 0x0E4E5060 STACK 0x4000 HEAP 0x1000 0x100000)
target_link_options(ngnet PRIVATE "--uid2=0")
target_link_libraries(ngnet PRIVATE efsrv esock insock commdb)
