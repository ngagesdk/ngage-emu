/* ngage-emu: memory for the machine code the block engine makes. The one
 * file of the core that asks the operating system for something. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* MAP_ANONYMOUS */
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE /* MAP_JIT */
#endif

#include "arm_jit.h"

#if !NG_JIT

u8 *arm_jit_alloc(size_t size)
{
    NG_UNUSED(size);
    return NULL;
}

void arm_jit_release(u8 *code, size_t size)
{
    NG_UNUSED(code);
    NG_UNUSED(size);
}

#elif defined(__DREAMCAST__) || defined(_arch_dreamcast)

/* KallistiOS: any memory can run code. Not tried yet. */
#include <arch/cache.h>
#include <malloc.h>

u8 *arm_jit_alloc(size_t size) { return (u8 *)memalign(32, size); }

void arm_jit_release(u8 *code, size_t size)
{
    NG_UNUSED(size);
    free(code);
}

#elif defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

u8 *arm_jit_alloc(size_t size)
{
    return (u8 *)VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

void arm_jit_release(u8 *code, size_t size)
{
    NG_UNUSED(size);
    VirtualFree(code, 0, MEM_RELEASE);
}

#else

#include <sys/mman.h>

#ifndef MAP_JIT
#define MAP_JIT 0
#endif

u8 *arm_jit_alloc(size_t size)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    return p == MAP_FAILED ? NULL : (u8 *)p;
}

void arm_jit_release(u8 *code, size_t size) { munmap(code, size); }

#endif

#if NG_JIT && defined(__linux__) && defined(__sh__)
#include <asm/cachectl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#if NG_JIT && defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>

void arm_jit_writable(int on) { pthread_jit_write_protect_np(!on); }
#else
void arm_jit_writable(int on) { NG_UNUSED(on); }
#endif

void arm_jit_flush(u8 *code, size_t size)
{
#if NG_JIT && defined(_M_ARM64)
    FlushInstructionCache(GetCurrentProcess(), code, size);
#elif NG_JIT && defined(__aarch64__)
    __builtin___clear_cache((char *)code, (char *)code + size);
#elif NG_JIT && (defined(__DREAMCAST__) || defined(_arch_dreamcast))
    dcache_flush_range((uintptr_t)code, size);
    icache_flush_range((uintptr_t)code, size);
#elif NG_JIT && defined(__linux__) && defined(__sh__)
    (void)syscall(__NR_cacheflush, code, size, CACHEFLUSH_D_WB | CACHEFLUSH_I);
#else
    NG_UNUSED(code); /* x86 keeps its caches in step */
    NG_UNUSED(size);
#endif
}
