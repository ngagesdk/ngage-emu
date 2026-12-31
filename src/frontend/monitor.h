/* ngage-emu: the monitor, a line protocol to watch and change the running
 * phone from another program (ngage-emu-gui, or a script).
 *
 * This file is the protocol only (bytes in, bytes out through a callback);
 * monnet.c carries it over a socket. Everything runs on the emulation's
 * thread between slices, so no instruction is ever cut in two.
 *
 * Text lines, each ended by \n, both ways. The first line must be
 * "NGMON 1"; anything else ends the connection, so that a web page cannot
 * talk to the port with an HTTP request. After it every line gets one
 * answer line, in order, "ok ..." or "err <reason>". Numbers are decimal,
 * addresses, registers and bytes hexadecimal.
 *
 *   status                 ok status state=S cycles=N hz=N ticks=N model=NEM-4|RH-29
 *   regs                   ok regs R0 ... R15 CPSR SPSR
 *   mem v|p ADDR LEN       ok mem ADDR BYTES
 *   poke v|p ADDR BYTES    ok poke N
 *   sense                  ok sense adc=V,... reads=N,... zocus=REF,SAMPLE,READS
 *   adc CHANNEL VALUE      as sense
 *   zocus REF SAMPLE       as sense
 *   sense default          as sense
 *   battery                ok battery on=1 charge=P capacity=N load=N auto=A
 *                              speed=N open=MV mv=MV charger=C
 *                              volts=V limit=N charging=N
 *   battery SPEC           as battery; changes it, see battery.h
 *   faults                 ok faults used=U bits=N n=N FAULT|FAULT...
 *   fault SPEC             as faults; adds one, see fault.h
 *   fault remove N         as faults; the N-th of the list, from 0
 *   fault clear            as faults
 *   msgs N                 ok msgs first=N next=N [CYCLE,TICKS,WAY,BYTES ...]
 *   msg BYTES              ok msg
 *   level [DBM]            ok level DBM
 *   call                   ok call state=S way=W number=N
 *   call from [NUMBER]     as call; the network calls the phone
 *   call end               as call; the other side hangs up
 *   points                 ok points ticks=N J=STATE J=STATE ...
 *   tasks                  ok tasks more=0 cycles=N shared=N [os=linux] [TASK|TASK ...]
 *   pause, run             as status
 *   quit                   ok quit
 *
 * msgs gives the messages between the phone's operating system and its
 * cellular DSP (pnlog.h) from number N on, as many as fit in a line: first
 * is the first one's number, next what to ask for then. WAY is 0 from the
 * phone, 1 to it, 2 to it by msg, which puts one in the phone's mailbox.
 * level is the signal's strength at the phone, -110 to -47.
 *
 * call: S is none, paging, setup, ringing, active or ending, W in, out or -.
 * Calls have their signalling only, no sound (cell.c).
 *
 * points gives the service manual's test points by their J numbers
 * (testpoint.h): 0 or 1 for a level, a raw reading, a rate in Hz or a
 * count, as each one's kind says, and "-" for one without a state now.
 *
 * tasks gives the Symbian kernel's processes, each followed by its threads
 * (tasks.h): "p,ID,BYTES,NAME" and
 * "t,ID,STATE,PRIORITY,STACK,HEAP,CYCLES,CURRENT,NAME". The three sizes are
 * bytes committed, -1 for none; "|" in a name becomes "?". There are none
 * while the kernel is not up. more=1: there are others that did not fit.
 * The first "tasks" starts the counting of CPU time: cycles is the CPU's
 * since then (0: not counted), CYCLES the thread's share of it. shared:
 * bytes in chunks that belong to no process. With os=linux they are Linux's
 * (device/phantomos); tasks.h says what differs.
 *
 * With the battery model on, "adc 9, 10, 12" and "zocus" are refused: they
 * are its to set. on=0: the readings are fixed ones.
 *
 * U is 1 once a fault has taken effect in this run, bits how many bits an
 * underfed core has lost. S is running, paused (by "pause"), debugger (a GDB client holds the
 * phone) or stopped (it switched off or the emulation cannot go on).
 * ticks counts the phone's 32768 Hz clock since its last reset. v takes
 * virtual addresses as the MMU maps them at that moment, for whichever
 * process runs; p physical ones. mem gives "--" for a byte that is not
 * RAM or flash: device registers are left out, since reading one can
 * change it. poke changes RAM only and says how many bytes it changed;
 * it stops at the first it cannot. */
#ifndef NG_MONITOR_H
#define NG_MONITOR_H

#include "machine.h"
#include "pnlog.h"
#include "tasks.h"
#include "testpoint.h"

#define NG_MON_GREETING "NGMON 1"
#define NG_MON_MAX_MEM  4096u /* bytes a mem or poke line can carry */
#define NG_MON_LINE     (2u * NG_MON_MAX_MEM + 64u)

typedef void (*NgMonSend)(void *ctx, const char *data, size_t len);

typedef struct NgMonitor
{
    NgMachine *m;
    NgMonSend send;
    void *ctx;
    char line[NG_MON_LINE];
    size_t len;
    int greeted;
    int refused; /* the client does not speak the protocol: drop it */
    int paused;  /* "pause" was sent */
    int quit;    /* "quit" was sent: end the run */
    /* Set by the host. */
    int debugger, stopped;
    NgTaskTimes times; /* from the first "tasks" until the client goes */
    NgPnLog pn;        /* filled in while the monitor is there */
} NgMonitor;

void ng_mon_init(NgMonitor *mon, NgMachine *m, NgMonSend send, void *ctx);
/* A client connected, or went away: the phone runs on. */
void ng_mon_attach(NgMonitor *mon);
void ng_mon_detach(NgMonitor *mon);
/* Bytes from the client. */
void ng_mon_input(NgMonitor *mon, const char *data, size_t len);

#endif
