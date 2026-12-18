# Run in libaaruformat's source folder after it is fetched (PATCH_COMMAND
# in CMakeLists.txt), for building it on Windows with cl or clang-cl.
# Running it again changes nothing.
#
# 1. Its x86 SIMD functions carry GCC's target attributes (avx2, ssse3,
#    pclmul) unless _MSC_VER is defined. clang-cl defines it but, like
#    clang, needs the attributes to compile the intrinsics: kept for it.
# 2. Its zstd build adds zstd's GNU assembly on any x86-64 system, which
#    MSVC's tools cannot assemble (and zstd uses it on ELF and Mach-O
#    only): not for MSVC-style compilers.
function(aaru_fix file from to done)
  file(READ ${file} s)
  string(REGEX REPLACE "${from}" "${to}" t "${s}")
  if(NOT t STREQUAL s)
    file(WRITE ${file} "${t}")
  elseif(NOT s MATCHES "${done}")
    message(WARNING "libaaruformat: ${file} is not as expected; a Windows build may fail")
  endif()
endfunction()

aaru_fix(include/aaruformat/simd.h
  "#ifdef _MSC_VER(\r?\n#define AVX2)"
  "#if defined(_MSC_VER) && !defined(__clang__)\\1"
  "#if defined\\(_MSC_VER\\) && !defined\\(__clang__\\)\r?\n#define AVX2")
aaru_fix(3rdparty/zstd.cmake
  "if\\(CMAKE_SYSTEM_PROCESSOR MATCHES \"x86_64\\|AMD64\"\\)"
  "if(CMAKE_SYSTEM_PROCESSOR MATCHES \"x86_64|AMD64\" AND NOT MSVC)"
  "MATCHES \"x86_64\\|AMD64\" AND NOT MSVC\\)")
