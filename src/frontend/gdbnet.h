/* ngage-emu: the GDB server's TCP side, with SDL3_net.
 * Listens on the loopback address only; one debugger at a time. Everything
 * runs on the emulation thread, between slices, so the machine is never
 * touched from two threads. */
#ifndef NG_GDBNET_H
#define NG_GDBNET_H

#include "gdbstub.h"

#define NG_GDB_DEFAULT_PORT 2345

typedef struct GdbNet GdbNet;

/* Starts listening. With wait, the target stays stopped until a debugger
 * has connected and continued. NULL (and a log line) on failure. */
GdbNet *gdbnet_open(ArmCpu *cpu, int port, int wait);
void gdbnet_close(GdbNet *n);
/* Accepts a debugger and serves what it sent; call between slices. */
void gdbnet_poll(GdbNet *n);
/* May the target run now? */
int gdbnet_runnable(const GdbNet *n);
/* The target stopped: tells the debugger. 0 if none is attached. */
int gdbnet_stopped(GdbNet *n, ArmStop s);

#endif
