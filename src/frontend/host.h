/* ngage-emu: SDL3 host (window, input, real-time pacing). */
#ifndef NG_HOST_H
#define NG_HOST_H

#include "machine.h"

#define NG_HOST_PRESSES  64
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
    const char *wav;          /* also write the sound to this WAV file; NULL: none */
    int profile;              /* report where the time went when the run ends */
    int lcd_only;             /* SBC: show only the 176x208 LCD, no bezel (integer scale) */
    int lcd_fit;              /* like lcd_only, but stretch to fill the display (letterboxed) */
    int gdb_port;             /* serve the GDB remote protocol on this port; 0 = no */
    int gdb_wait;             /* 0 = run, 1 = wait at boot, 2 = wait for the application */
    int fbus_port;            /* serve the phone's FBUS port on this TCP port; 0 = no */
    int mon_port;             /* serve the monitor on this port (monnet.h); 0 = no */
    struct NgNetGw *net;      /* the phone's way to the host's network; NULL: none */
    struct NgPad *pad;        /* a real N-Gage as the controller (pad.h); NULL: none */
    struct NgModemNet *modem; /* a real GSM modem, whose calls and messages the phone gets; NULL: none */
} NgHostOptions;

/* Returns the process exit code. */
int ng_host_run(NgMachine *m, const NgHostOptions *opt);

#endif
