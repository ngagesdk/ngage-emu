/* ngage-emu: GDB remote serial protocol server for the emulated CPU.
 *
 * The emulator is the debug target: gdb (or VS Code, Visual Studio) connects
 * to a TCP port and sees the phone's ARM920T. No agent, no Bluetooth: the
 * breakpoints, the registers and the memory are the emulator's own.
 *
 * This file is the protocol only (bytes in, bytes out through a callback);
 * gdbnet.c carries it over a socket. The target runs only while gdb has
 * told it to (continue, step): the host's loop asks gdb_runnable() before
 * each slice and reports a stop with gdb_stopped().
 *
 * What gdb sees is the whole machine, not one process: addresses are
 * virtual ones through the MMU as it is when the target stops, and a
 * breakpoint matches the program counter whatever runs there. */
#ifndef NG_GDBSTUB_H
#define NG_GDBSTUB_H

#include "arm920t.h"

#define GDB_BUF 0x4400u

typedef void (*GdbSend)(void *ctx, const u8 *data, size_t len);

typedef struct GdbStub
{
    ArmCpu *cpu;
    GdbSend send;
    void *ctx;
    u8 in[GDB_BUF];
    size_t in_len;
    int in_state; /* 0 between packets, 1 in the data, 2 and 3 the checksum digits */
    int in_sum, in_hi;
    int noack;
    int attached; /* a debugger is connected */
    int running;  /* the target may run */
    int stepping;
    u32 text_offset, data_offset;
} GdbStub;

void gdb_init(GdbStub *g, ArmCpu *cpu, GdbSend send, void *ctx);
/* A debugger connected: the target stops and waits for it. */
void gdb_attach(GdbStub *g);
/* The debugger went away: its breakpoints go, the target runs on. */
void gdb_detach(GdbStub *g);
/* Bytes from the debugger. */
void gdb_input(GdbStub *g, const u8 *data, size_t len);
/* May the target run? */
int gdb_runnable(const GdbStub *g);
/* The target stopped (arm_run returned s other than ARM_STOP_BUDGET);
 * reports it. Returns 1 if the debugger took it (the host's loop goes on
 * once the debugger resumes), 0 if no debugger is attached. */
int gdb_stopped(GdbStub *g, ArmStop s);

#endif
