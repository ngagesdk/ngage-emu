# ngbench: measures instruction timings and checks instruction results in
# supervisor mode on a real N-Gage, so ngage-emu's timing comes from the
# hardware. See src/ngbench.cpp for the test format.
#
#   cmake --preset ngage-release
#   cmake --build out/build/ngage-release
#   python tests/mkbench.py tests/cpu.txt bench.txt
#   ngage-link put bench.txt E:\ngbench\bench.txt
#   ngage-link run out/build/ngage-release/ngbench.exe
#   ngage-link get E:\ngbench\results.txt
cmake_minimum_required(VERSION 3.19)
project(ngbench C CXX)

# Our code compiles without warnings; fix a new one at its cause. For Symbian's
# GCC 2.9, which has -W for -Wextra.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-W;-pedantic;-Wshadow;-Wconversion;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings>")
add_compile_options("$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Wpedantic;-Wshadow;-Wconversion;-Wsign-conversion;-Wstrict-prototypes;-Wmissing-prototypes;-Wold-style-definition;-Wundef;-Wpointer-arith;-Wcast-qual;-Wwrite-strings;-Wformat=2;-Wnull-dereference>")

# Kernel side, in two parts (as ngpeek): ngbenchk.dll runs the jobs, and
# ngbench.ldd, a stub driver written by ngpeek's make_ldd.py, imports it.
add_executable(ngbench_k src/ngbench_k.c)
set_target_properties(ngbench_k PROPERTIES OUTPUT_NAME ngbenchk SUFFIX ".dll")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ngbench_k.exports" "ngbench_kernel\n")
target_compile_options(ngbench_k PRIVATE -marm -O1)
target_link_options(ngbench_k PRIVATE --dll -nostdlib "--uid1=0x10000079" "--uid2=0x1000008D"
                    "--uid3=0x0E4E504A" "--exports=${CMAKE_CURRENT_BINARY_DIR}/ngbench_k.exports")

set(_ngpeek "${CMAKE_CURRENT_SOURCE_DIR}/../ngpeek/cmake")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_ldd "${CMAKE_CURRENT_BINARY_DIR}/ngbench.ldd")
add_custom_command(OUTPUT "${_ldd}"
  COMMAND Python3::Interpreter -I "${_ngpeek}/make_ldd.py" "${_ldd}"
          "$ENV{NGAGESDK}/python" 0x0E4E5048 "NGBENCHK[0e4e504a].DLL"
  DEPENDS "${_ngpeek}/make_ldd.py" VERBATIM)

set(_img_h "${CMAKE_CURRENT_BINARY_DIR}/ngbench_ldd_image.h")
set(_dll_h "${CMAKE_CURRENT_BINARY_DIR}/ngbench_dll_image.h")
add_custom_command(OUTPUT "${_img_h}"
  COMMAND "${CMAKE_COMMAND}" -DIN=${_ldd} -DOUT=${_img_h} -DSYM=ngbench_ldd
          -P "${_ngpeek}/bin2h.cmake"
  DEPENDS "${_ldd}" "${_ngpeek}/bin2h.cmake" VERBATIM)
add_custom_command(OUTPUT "${_dll_h}"
  COMMAND "${CMAKE_COMMAND}" -DIN=$<TARGET_FILE:ngbench_k> -DOUT=${_dll_h} -DSYM=ngbench_dll
          -P "${_ngpeek}/bin2h.cmake"
  DEPENDS ngbench_k "${_ngpeek}/bin2h.cmake" VERBATIM)
add_custom_target(ngbench_images DEPENDS "${_img_h}" "${_dll_h}")

add_executable(ngbench src/ngbench.cpp)
ngage_gcc2_sources(src/ngbench.cpp)
ngage_exe(ngbench UID3 0x0E4E5049 STACK 0x4000 HEAP 0x1000 0x100000)
target_link_options(ngbench PRIVATE "--uid2=0")
target_include_directories(ngbench PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(ngbench PRIVATE efsrv)
add_dependencies(ngbench ngbench_images)
set_source_files_properties(src/ngbench.cpp PROPERTIES OBJECT_DEPENDS "${_img_h};${_dll_h}")
