/* ngage-emu: a report when the emulator itself crashes.
 *
 * If the host process faults (an access violation, an illegal
 * instruction, an abort), the report names the fault and what the phone
 * was doing at that moment: its CPU's instruction address, mode and cycle
 * count, and the memory card's last command and state. It goes to
 * stderr, then the process ends as it would have. */
#ifndef NG_CRASH_H
#define NG_CRASH_H

#include "machine.h"

/* Reports on m from now on (NULL: the fault only). */
void ng_crash_watch(const NgMachine *m);

#endif
