/* ngage-emu: a report when the emulator itself crashes. See crash.h. */
#include "crash.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#endif

static const NgMachine *volatile watched;

/* The phone's state. Read without stopping the emulation, which is all
 * there is once the process has faulted. */
static void report_machine(void)
{
    const NgMachine *m = watched;
    const NgMmc *c;
    if (!m) {
        return;
    }
    c = &m->asic.mmc;
    fprintf(stderr, "  phone: CPU at %08X (cpsr %08X), cycle %llu\n", (unsigned)m->cpu.pc, (unsigned)m->cpu.cpsr,
            (unsigned long long)m->cpu.cycles);
    fprintf(stderr,
            "  memory card: last command %u (argument %08X), card state %d, controller status %08X,"
            " %s, transfer %s at %08X with %u bytes left%s\n",
            (unsigned)(c->reg[0x1C / 4] & 0x3Fu), (unsigned)c->reg[0x20 / 4], c->state, (unsigned)c->status,
            c->read_only ? "write-protected" : "writable",
            c->data_dir == NG_MMC_READ    ? "reading"
            : c->data_dir == NG_MMC_WRITE ? "writing"
                                          : "none",
            (unsigned)c->data_addr, (unsigned)c->data_left, c->multi ? " (multiple blocks)" : "");
}

#ifdef _WIN32

static LONG WINAPI on_fault(EXCEPTION_POINTERS *e)
{
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    HMODULE self = GetModuleHandleW(NULL);
    fflush(stdout);
    fprintf(stderr, "ngage-emu crashed: exception %08lX at %p (ngage-emu.exe+%llX)", (unsigned long)r->ExceptionCode,
            r->ExceptionAddress, (unsigned long long)((const char *)r->ExceptionAddress - (const char *)self));
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        fprintf(stderr, ", %s %p", r->ExceptionInformation[0] == 1 ? "writing" : "reading",
                (void *)r->ExceptionInformation[1]);
    }
    fprintf(stderr, ", thread %lu\n", (unsigned long)GetCurrentThreadId());
    report_machine();
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void ng_crash_watch(const NgMachine *m)
{
    watched = m;
    SetUnhandledExceptionFilter(on_fault);
}

#else

static void on_fault(int sig)
{
    fflush(stdout);
    fprintf(stderr, "ngage-emu crashed: signal %d (%s)\n", sig,
            sig == SIGSEGV  ? "invalid memory access"
            : sig == SIGBUS ? "bus error"
            : sig == SIGILL ? "illegal instruction"
            : sig == SIGFPE ? "arithmetic fault"
                            : "abort");
    report_machine();
    fflush(stderr);
    signal(sig, SIG_DFL);
    raise(sig);
}

void ng_crash_watch(const NgMachine *m)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    size_t i;
    watched = m;
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        signal(sigs[i], on_fault);
    }
}

#endif
