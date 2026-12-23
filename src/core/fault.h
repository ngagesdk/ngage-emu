/* ngage-emu: injected hardware faults.
 *
 * A fault changes what a part does at its pins or in its cells; what the
 * phone makes of it is then the firmware's own doing. Nothing here decides
 * an outcome ("white screen", "switches off"). What each one rests on is in
 * docs/HARDWARE.md, "Injected faults"; in short:
 *
 *   cbus uem|zocus|bt|all low|high
 *       The serial bus's data line held low or high while that chip (or any)
 *       is addressed: reads give all zeros or all ones, writes are lost.
 *   flash CHIP stuck OFFSET BIT 0|1
 *       Bit BIT (0-15) of the 16-bit word at OFFSET always reads so.
 *   flash CHIP lock OFFSET
 *       The sector is protected: programs and erases end early, undone [DS].
 *   flash CHIP fail OFFSET
 *       The sector no longer programs or erases: DQ5 after the longest time
 *       the data sheet gives, until a reset command [DS].
 *   ram stuck ADDRESS BIT 0|1
 *       Bit BIT (0-7) of the SDRAM byte always reads so.
 *   ram flip ADDRESS BIT
 *       Turns that bit over once.
 *   load BIT RATE
 *       An underfed core [PAPER]: a load, or an instruction fetched from
 *       memory, loses bit BIT (0-31) RATE times in a million.
 *   glitch PC COUNT skip | load BIT | code BIT
 *       Once, when the instruction at virtual address PC runs for the
 *       COUNTth time from now: it is skipped, the next word loaded loses the
 *       bit, or the instruction itself does.
 *   sim open, card open
 *       The card's contacts are open: it does not answer.
 *   key NAME stuck|dead
 *       The key's contact is always closed, or never closes.
 *   power cut, power cycle
 *       The battery goes away, or goes away and comes back.
 *
 * "at CYCLE" before any of them puts it off until that CPU cycle. Numbers
 * are decimal, OFFSET, ADDRESS and PC hexadecimal. A fault stays through the
 * phone's resets until it is removed. The same faults give the same run. */
#ifndef NG_FAULT_H
#define NG_FAULT_H

#include "ng_types.h"

#define NG_FAULT_MAX  16
#define NG_FAULT_TEXT 64

struct NgMachine;

typedef struct NgFault
{
    char text[NG_FAULT_TEXT]; /* as given, single spaces */
    int kind;                 /* FAULT_* in fault.c */
    u32 v[4];
    u64 at;      /* starts at this cycle */
    int waiting; /* until then */
} NgFault;

typedef struct NgFaults
{
    NgFault f[NG_FAULT_MAX];
    int n;
    int used; /* one has taken effect in this run */
} NgFaults;

/* Adds a fault. Returns 0 with the reason in err when it makes no sense. Only
 * between two runs of the machine, like the rest here. */
int ng_fault_add(struct NgMachine *m, const char *spec, char *err, int errlen);
/* The same without a machine: does the text make sense? */
int ng_fault_check(const char *spec, char *err, int errlen);
int ng_fault_remove(struct NgMachine *m, int i);
void ng_fault_clear(struct NgMachine *m);

/* For machine.c: the parts' settings from the list, after a reset. */
void ng_fault_apply(struct NgMachine *m);
/* When the next waiting fault starts, ~0 for none; starts those due and
 * drops the ones that have happened. */
u64 ng_fault_next(const struct NgMachine *m);
void ng_fault_advance(struct NgMachine *m);

/* The key names of "key", by NgKey. */
const char *ng_fault_key_name(int key);

#endif
