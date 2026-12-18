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
# 3. Clang 18's MSVC-mode immintrin.h omits AVX headers unless globally
#    enabled; include them without enabling AVX2 outside dispatched functions.
# 4. Use MSVC-style optimization flags for clang-cl; SSE2 is already the
#    x64 baseline and /arch:SSE2 is only a valid x86 option.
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
aaru_fix(src/lib/gf256.c
  "#include <immintrin\\.h> /\\* AVX2: _mm256_shuffle_epi8 \\*/(\r?\n\r?\nAVX2 static)"
  "#include <immintrin.h> /* AVX2: _mm256_shuffle_epi8 */\n#if defined(_MSC_VER) && defined(__clang__)\n#include <avxintrin.h>\n#include <avx2intrin.h>\n#endif\\1"
  [=[#include <avx2intrin\.h>]=])
aaru_fix(3rdparty/lzma-21.03beta/C/LzFind.c
  "#include <immintrin\\.h> // avx(\r?\n\r?\n#define SASUB_256)"
  "#include <immintrin.h> // avx\n#if defined(_MSC_VER) && defined(__clang__)\n#include <avxintrin.h>\n#include <avx2intrin.h>\n#endif\\1"
  [=[#include <avx2intrin\.h>]=])
aaru_fix(CMakeLists.txt
  [=[if\("\$\{CMAKE_C_COMPILER_ID\}" MATCHES "MSVC"\)]=]
  "if(MSVC)"
  [=[if\(MSVC\)]=])
aaru_fix(CMakeLists.txt
  [=[if\(\$\{CMAKE_C_COMPILER_ARCHITECTURE_ID\} MATCHES "X86" OR \$\{CMAKE_C_COMPILER_ARCHITECTURE_ID\} MATCHES "x64"\)]=]
  [=[if(${CMAKE_C_COMPILER_ARCHITECTURE_ID} MATCHES "X86")]=]
  [=[if\(\$\{CMAKE_C_COMPILER_ARCHITECTURE_ID\} MATCHES "X86"\)]=])
