/* Shared by c55x.c (the core) and c55x_idle.c (its idle loops); not for
 * other files. */
#ifndef NG_C55X_INT_H
#define NG_C55X_INT_H

#include "c55x.h"

/* What a RAM word is to the core, in C55xFast.mark. */
#define MARK_CODE  1u /* part of an instruction in the decode cache */
#define MARK_GUARD 2u /* the idle loop reads it and never writes it */
#define MARK_OWN   4u /* the idle loop writes it */

/* ---- c55x.c ---- */

/* Runs one instruction (pair); 0 once the core has stopped. */
int c55x_step(C55x *c);
/* Enabled interrupts are flagged; whether one is taken: take_interrupt. */
int c55x_interrupt_waits(const C55x *c);
struct C55xIdle *c55x_idle_of(const C55x *c);

/* ---- c55x_idle.c ---- */

typedef struct C55xIdle C55xIdle;

C55xIdle *c55x_idle_new(u8 *mark);
/* Forgets the loop known and any recording. */
void c55x_idle_drop(C55x *c);
/* Runs with recording on for up to the cycle end, if it is time to look
 * for a loop; returns when a loop was found, the recording ended or end
 * is reached. */
void c55x_idle_record(C55x *c, u64 end);
/* The core is at the instruction where it left the loop: 1 when it is
 * back in it (c->idling set). */
int c55x_idle_resume(C55x *c);
/* While idling: runs to the cycle end by counting. */
void c55x_idle_skip(C55x *c, u64 end);
/* The accesses of a recorded step: a read, a write (before it is done),
 * and one a loop must not make. */
void c55x_idle_read(C55x *c, u32 a);
void c55x_idle_write(C55x *c, u32 a, u16 v);
void c55x_idle_spoil(C55x *c);

#endif
