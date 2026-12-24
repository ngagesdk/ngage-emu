/* The C55x core's idle loops, counted instead of run.
 *
 * The audio DSP's firmware never executes IDLE: with nothing to do its
 * lowest task goes round a loop that looks over the other tasks' stacks
 * [IMG: 0x452570], some 45000 instructions a pass, at 60 million a second.
 * That loop does nothing but take time, and this file finds out so by
 * watching rather than by knowing the address:
 *
 * - now and then the core records what it runs: each access to RAM, and
 *   the registers every CHECK steps. Anything whose result or effect lies
 *   outside of the registers and RAM (I/O, the flash, the interrupt flags)
 *   ends the recording, as an interrupt does;
 * - when all registers are back at their values from the start, and so are
 *   the words of RAM the loop writes and later reads, the core is in a
 *   loop: from the same state it can only do the same again. Its state at
 *   any later cycle follows from the recording;
 * - from then on it idles: only its cycle count moves. What the loop
 *   depends on is marked: a write from outside to a word it uses, or an
 *   interrupt, brings registers and memory up to the current cycle first
 *   (c55x_settle), from the nearest recorded state on;
 * - after an interrupt the core runs as always. When it comes back to the
 *   instruction it left the loop at with the same registers, and no word
 *   the loop reads has changed, it is in the loop again.
 *
 * Nothing is estimated: registers, memory and cycles are those of running
 * every instruction (tests/test_c55x.c compares the two). Only the log of
 * the last jumps misses the ones skipped. */
#include "c55x_int.h"

#include <stdlib.h>
#include <string.h>

#define CHECK      128u     /* steps from one recorded state to the next */
#define MAX_PERIOD 131072u  /* the longest loop, in steps */
#define MAX_LOG    65536u   /* accesses in a loop */
#define MAX_OWN    4096u    /* accesses to words the loop writes */
#define RETRY      4000u    /* cycles to the next try after a failed one, */
#define RETRY_MAX  12       /* doubled this many times at most */
#define AWAY       2000000u /* cycles away from the loop before looking for another */

/* Everything a step depends on or changes, but for memory and the
 * interrupt flags. */
typedef struct State
{
    u16 mmr[C55X_MMRS];
    u8 arh[8];
    u32 reta, pc;
    int rpt_state, rpt_cond, skip;
    u16 dbstat;
    u8 cfct, loops;
} State;

typedef struct Access
{
    u32 step; /* since the recording's start */
    u32 word; /* bit 31: a write */
    u32 v;    /* the value read or written */
} Access;

#define IS_WRITE 0x80000000u

struct C55xIdle
{
    u8 *mark;
    u32 period; /* steps of the loop known, 0 for none */
    u32 step;   /* recording: steps so far */
    int bad;    /* recording: not a loop to skip */
    int fails;
    u32 off;    /* idling: the step of the loop at c->idle_at; else the one
                   it was left at */
    State left; /* the state there */
    u32 nlog, nown;
    Access log[MAX_LOG];
    Access own[MAX_OWN]; /* those to words the loop writes, by word */
    State at[MAX_PERIOD / CHECK + 1];
};

C55xIdle *c55x_idle_new(u8 *mark)
{
    C55xIdle *l = (C55xIdle *)calloc(1, sizeof *l);
    if (l) {
        l->mark = mark;
    }
    return l;
}

static void get_state(const C55x *c, State *s)
{
    memset(s, 0, sizeof *s); /* the padding too: they are compared whole */
    memcpy(s->mmr, c->mmr, sizeof s->mmr);
    s->mmr[C55X_IFR0] = s->mmr[C55X_IFR1] = 0;
    memcpy(s->arh, c->arh, sizeof s->arh);
    s->reta = c->reta;
    s->pc = c->pc;
    s->rpt_state = c->rpt_state;
    s->rpt_cond = c->rpt_cond;
    s->skip = c->skip;
    s->dbstat = c->dbstat;
    s->cfct = c->cfct;
    s->loops = c->loops;
}

static void set_state(C55x *c, const State *s)
{
    u16 ifr0 = c->mmr[C55X_IFR0], ifr1 = c->mmr[C55X_IFR1];
    memcpy(c->mmr, s->mmr, sizeof c->mmr);
    c->mmr[C55X_IFR0] = ifr0;
    c->mmr[C55X_IFR1] = ifr1;
    memcpy(c->arh, s->arh, sizeof c->arh);
    c->reta = s->reta;
    c->pc = s->pc;
    c->rpt_state = s->rpt_state;
    c->rpt_cond = s->rpt_cond;
    c->skip = s->skip;
    c->dbstat = s->dbstat;
    c->cfct = s->cfct;
    c->loops = s->loops;
}

static int same_state(const C55x *c, const State *s)
{
    State now;
    if (c->mmr[C55X_SP] != s->mmr[C55X_SP]) {
        return 0;
    }
    get_state(c, &now);
    return !memcmp(&now, s, sizeof now);
}

static void try_again(C55x *c, C55xIdle *l)
{
    c->idle_next = c->cycles + ((u64)RETRY << l->fails);
    if (l->fails < RETRY_MAX) {
        l->fails++;
    }
}

void c55x_idle_drop(C55x *c)
{
    C55xIdle *l;
    u32 i;
    if (!c->fast) {
        return;
    }
    l = c55x_idle_of(c);
    if (c->logging) { /* a recorded step's own write: record ends it */
        l->bad = 1;
        return;
    }
    if (l->nlog || l->period || c->recording) {
        try_again(c, l);
    }
    for (i = 0; i < l->nlog; i++) {
        u8 *m = &l->mark[l->log[i].word & ~IS_WRITE];
        *m = (u8)(*m & ~(MARK_GUARD | MARK_OWN));
    }
    l->nlog = l->nown = l->period = 0;
    c->recording = 0;
    c->idling = 0;
    c->watch = C55X_NO_PC;
}

/* ---- recording ---- */

static void note(C55xIdle *l, u32 word, u16 v)
{
    if (l->nlog == MAX_LOG) {
        l->bad = 1;
        return;
    }
    l->log[l->nlog].step = l->step;
    l->log[l->nlog].word = word;
    l->log[l->nlog++].v = v;
}

void c55x_idle_read(C55x *c, u32 a)
{
    C55xIdle *l = c55x_idle_of(c);
    note(l, a, c->ram[a]);
    if (!(l->mark[a] & MARK_OWN)) {
        l->mark[a] |= MARK_GUARD;
    }
}

void c55x_idle_write(C55x *c, u32 a, u16 v)
{
    C55xIdle *l = c55x_idle_of(c);
    note(l, a | IS_WRITE, v);
    if (l->mark[a] & MARK_CODE) {
        l->bad = 1;
    }
    l->mark[a] = (u8)((l->mark[a] & ~MARK_GUARD) | MARK_OWN);
}

void c55x_idle_spoil(C55x *c)
{
    c55x_idle_of(c)->bad = 1;
}

static int by_word(const void *pa, const void *pb)
{
    const Access *a = (const Access *)pa, *b = (const Access *)pb;
    u32 wa = a->word & ~IS_WRITE, wb = b->word & ~IS_WRITE;
    if (wa != wb) {
        return wa < wb ? -1 : 1;
    }
    return a->step < b->step ? -1 : a->step > b->step;
}

/* The end of a word's accesses in own[] that start at i. */
static u32 own_end(const C55xIdle *l, u32 i)
{
    u32 w = l->own[i].word & ~IS_WRITE;
    while (i < l->nown && (l->own[i].word & ~IS_WRITE) == w) {
        i++;
    }
    return i;
}

/* Collects the accesses to the words the loop writes. A step that
 * accesses a word more than once would need their order: 0 for one, as
 * for too many. */
static int own_words(C55xIdle *l)
{
    u32 i;
    l->nown = 0;
    for (i = 0; i < l->nlog; i++) {
        if (l->mark[l->log[i].word & ~IS_WRITE] & MARK_OWN) {
            if (l->nown == MAX_OWN) {
                return 0;
            }
            l->own[l->nown++] = l->log[i];
        }
    }
    qsort(l->own, l->nown, sizeof l->own[0], by_word);
    for (i = 1; i < l->nown; i++) {
        if (!by_word(&l->own[i - 1], &l->own[i])) {
            return 0;
        }
    }
    return 1;
}

/* Whether the words the loop writes hold what it goes on to read from
 * step off on. A word it writes first may hold anything. */
static int own_live_same(const C55x *c, const C55xIdle *l, u32 off)
{
    u32 i, end, k;
    for (i = 0; i < l->nown; i = end) {
        end = own_end(l, i);
        for (k = i; k < end && l->own[k].step < off; k++) {
        }
        if (k == end) {
            k = i; /* the first one of the next pass */
        }
        if (!(l->own[k].word & IS_WRITE) && c->ram[l->own[k].word] != l->own[k].v) {
            return 0;
        }
    }
    return 1;
}

void c55x_idle_record(C55x *c, u64 end)
{
    C55xIdle *l = c55x_idle_of(c);
    int found = 0;
    if (!c->recording) {
        int fails = l->fails;
        c55x_idle_drop(c);
        l->fails = fails;
        c->recording = 1;
        c->idle_next = 0;
        l->step = 0;
        l->bad = 0;
    }
    c->logging = 1;
    while (c->cycles < end && !l->bad) {
        if (l->step && c->pc == l->at[0].pc && same_state(c, &l->at[0])) {
            found = 1;
            break;
        }
        if (l->step == MAX_PERIOD) {
            l->bad = 1;
            break;
        }
        if (l->step % CHECK == 0) {
            get_state(c, &l->at[l->step / CHECK]);
        }
        if (!c55x_step(c) || c->yield || c55x_interrupt_waits(c)) {
            l->bad = 1;
        }
        l->step++;
    }
    c->logging = 0;
    if (found) {
        l->period = l->step;
        if (own_words(l) && own_live_same(c, l, 0)) {
            c->recording = 0;
            c->idling = 1;
            c->idle_at = c->cycles;
            c->idle_next = ~(u64)0;
            l->off = 0;
            return;
        }
        l->bad = 1;
    }
    if (l->bad) {
        c55x_idle_drop(c);
    }
}

/* ---- idling ---- */

void c55x_idle_skip(C55x *c, u64 end)
{
    c->cycles = end;
}

/* The words the loop writes, as they are at its step off after n steps
 * of it. */
static void own_at(C55x *c, const C55xIdle *l, u32 off, u64 n)
{
    u32 i, end, k;
    for (i = 0; i < l->nown; i = end) {
        const Access *w = NULL;
        u64 ago = 0;
        end = own_end(l, i);
        for (k = i; k < end; k++) {
            if (l->own[k].word & IS_WRITE) {
                /* steps ago, the last pass's for one still to come */
                u64 d = l->own[k].step < off ? off - l->own[k].step
                                             : (u64)off + l->period - l->own[k].step;
                if (!w || d < ago) {
                    w = &l->own[k];
                    ago = d;
                }
            }
        }
        if (w && ago <= n) {
            c->ram[w->word & ~IS_WRITE] = (u16)w->v;
        }
    }
}

void c55x_settle(C55x *c)
{
    C55xIdle *l;
    u64 n, now = c->cycles;
    u32 off, back;
    if (!c->idling) {
        return;
    }
    l = c55x_idle_of(c);
    c->idling = 0;
    n = now - c->idle_at;
    off = (u32)((l->off + n) % l->period);
    back = off % CHECK;
    if (n > back) {
        set_state(c, &l->at[off / CHECK]);
        own_at(c, l, off - back, n - back);
        n = back;
    }
    for (c->cycles = now - n; c->cycles < now;) {
        c55x_step(c);
    }
    l->off = off;
    get_state(c, &l->left);
    c->watch = c->pc;
    c->idle_next = now + AWAY;
}

int c55x_idle_resume(C55x *c)
{
    C55xIdle *l = c55x_idle_of(c);
    if (!same_state(c, &l->left) || !own_live_same(c, l, l->off)) {
        return 0;
    }
    c->watch = C55X_NO_PC;
    c->idling = 1;
    c->idle_at = c->cycles;
    c->idle_next = ~(u64)0;
    l->fails = 0;
    return 1;
}
