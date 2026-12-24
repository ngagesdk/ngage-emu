# ngfill: fills the phone's internal memory (C:) to model the white screen
# a real N-Gage shows when C: is full. See README.md.
#
#   cmake --preset ngage-release
#   cmake --build out/build/ngage-release
cmake_minimum_required(VERSION 3.19)
project(ngfill C CXX)

# Our code compiles without warnings; fix a new one at its cause. For Symbian's
# GCC 2.9, which has -W for -Wextra.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-W;-pedantic;-Wshadow;-Wconversion;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings>")

add_executable(ngfill src/ngfill.cpp)
ngage_gcc2_sources(src/ngfill.cpp)
ngage_exe(ngfill UID3 0x0E4E5050 STACK 0x4000 HEAP 0x1000 0x100000)
target_link_options(ngfill PRIVATE "--uid2=0")
target_link_libraries(ngfill PRIVATE efsrv)
