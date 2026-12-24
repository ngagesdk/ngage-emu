# ngromdump: copies the firmware the phone maps for reading to files on the
# memory card, in user mode, without writing to flash. See README.md.
#
#   cmake --preset ngage-release
#   cmake --build out/build/ngage-release
#
# Copy ngromdump.exe to E:\ngromdump\ and ngromdump.mdl to E:\system\recogs\
# on a card; the phone starts it at boot. In the emulator: run --app.
cmake_minimum_required(VERSION 3.19)
project(ngromdump CXX)

# Our code compiles without warnings; fix a new one at its cause. For Symbian's
# GCC 2.9, which has -W for -Wextra.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-W;-pedantic;-Wshadow;-Wconversion;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings>")

add_executable(ngromdump src/ngromdump.cpp)
ngage_gcc2_sources(src/ngromdump.cpp)
ngage_exe(ngromdump UID3 0x0E4E5052 STACK 0x4000 HEAP 0x1000 0x200000)
target_link_options(ngromdump PRIVATE "--uid2=0")
target_link_libraries(ngromdump PRIVATE efsrv)

# A recognizer that starts E:\ngromdump\ngromdump.exe at boot, so nothing
# is installed on C: (apparc loads every ?:\system\recogs\*.mdl).
add_executable(ngromdump_rec src/ngromdump_rec.cpp)
ngage_gcc2_sources(src/ngromdump_rec.cpp)
set_target_properties(ngromdump_rec PROPERTIES OUTPUT_NAME ngromdump SUFFIX ".mdl")
target_compile_definitions(ngromdump_rec PRIVATE __DLL__)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ngromdump_rec.exports" "CreateRecognizer__Fv\n")
target_link_options(ngromdump_rec PRIVATE --dll "--uid2=0x10003A19" "--uid3=0x0E4E5053"
                    "--exports=${CMAKE_CURRENT_BINARY_DIR}/ngromdump_rec.exports")
target_link_libraries(ngromdump_rec PRIVATE apmime efsrv)
