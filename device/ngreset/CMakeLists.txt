# ngreset: wipes the phone's internal memory (C:) from the memory card at
# start-up, to recover a phone that stops at a white screen. See README.md.
#
#   cmake --preset ngage-release
#   cmake --build out/build/ngage-release
#
# Copy out/build/ngage-release/SharedDataServer.exe to E:\System\Programs\ on
# a card, and create the file E:\ngreset\armed.txt.
cmake_minimum_required(VERSION 3.19)
project(ngreset CXX)

# Our code compiles without warnings; fix a new one at its cause. For Symbian's
# GCC 2.9, which has -W for -Wextra.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-W;-pedantic;-Wshadow;-Wconversion;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings>")

# The start-up starts SharedDataServer.exe by its bare name, so a program of
# that name on the card runs in place of the one in the ROM.
add_executable(ngreset src/ngreset.cpp)
ngage_gcc2_sources(src/ngreset.cpp)
ngage_exe(ngreset UID3 0x0E4E5052 STACK 0x4000 HEAP 0x1000 0x10000)
set_target_properties(ngreset PROPERTIES OUTPUT_NAME SharedDataServer)
target_link_options(ngreset PRIVATE "--uid2=0")
target_link_libraries(ngreset PRIVATE efsrv)
