/* ngage-emu: SDL3 host (window, input, real-time pacing). */
#ifndef NG_HOST_H
#define NG_HOST_H

#include "machine.h"

#define NG_HOST_PRESSES  32
#define NG_HOST_PRESS_US 100000u

typedef struct NgHostOptions
{
    int headless;                  /* no window: run flat out for max_cycles */
    unsigned long long max_cycles; /* 0 = unlimited */
    int scale;
    int fullscreen; /* start fullscreen (F11 toggles) */
    /* Headless only: keys pressed at a CPU cycle and held for
     * NG_HOST_PRESS_US, in the order given. */
    int presses;
    unsigned long long press_at[NG_HOST_PRESSES];
    int press_key[NG_HOST_PRESSES];
    const char *wav; /* also write the sound to this WAV file; NULL: none */
    int profile;     /* report where the time went when the run ends */
    int gdb_port;    /* serve the GDB remote protocol on this port; 0 = no */
    int gdb_wait;    /* with gdb_port: hold the phone until a debugger continues it */
} NgHostOptions;

/* Returns the process exit code. */
int ng_host_run(NgMachine *m, const NgHostOptions *opt);

#endif
