#include "tasks.h"

#include <string.h>

/* Kernel data: the containers of all processes, threads and chunks, and
 * the current thread. */
#define PROCESSES      0x80000398u
#define THREADS        0x8000039Cu
#define CHUNKS         0x800003A0u
#define CURRENT_THREAD 0x80006740u

/* A container */
#define CON_USED  0x08u
#define CON_SLOTS 0x10u
#define SLOTS_MAX 1024u /* more are taken for something else */

/* Every object */
#define OBJ_CONTAINER 0x0Cu
#define OBJ_NAME      0x10u

#define PROCESS_ID 0x78u

#define THREAD_PROCESS  0x18u
#define THREAD_CHUNK    0x2Cu
#define THREAD_ID       0x98u
#define THREAD_STATE    0xFCu /* a byte */
#define THREAD_PRIORITY 0x10Cu

#define CHUNK_PROCESS 0x14u /* 0: shared */
#define CHUNK_BYTES   0x18u
#define CHUNK_STACK   0x20u /* of a thread's: the stack's bytes, its heap comes after it; ~0: all of it is stack */

typedef struct List
{
    u32 con, slots, n;
} List;

static int word(ArmCpu *cpu, u32 va, u32 *out)
{
    return !(va & 3u) && arm_peek(cpu, va, 4, out);
}

static int container(ArmCpu *cpu, u32 at, List *l)
{
    return word(cpu, at, &l->con) && l->con && word(cpu, l->con + CON_USED, &l->n) && l->n && l->n <= SLOTS_MAX &&
           word(cpu, l->con + CON_SLOTS, &l->slots);
}

/* Is it an object of this container? */
static int member(ArmCpu *cpu, const List *l, u32 obj)
{
    u32 con;
    return obj && word(cpu, obj + OBJ_CONTAINER, &con) && con == l->con;
}

/* The object in slot i, 0 for an empty one. */
static u32 object(ArmCpu *cpu, const List *l, u32 i)
{
    u32 obj;
    return word(cpu, l->slots + 4u * i, &obj) && member(cpu, l, obj) ? obj : 0;
}

static void name(ArmCpu *cpu, u32 obj, char *out)
{
    u32 at, len, ch, i;
    out[0] = 0;
    if (!word(cpu, obj + OBJ_NAME, &at) || !at || !word(cpu, at, &len)) {
        return;
    }
    len &= 0x0FFFFFFFu; /* above it: the descriptor's type */
    for (i = 0; i < len && i < NG_TASK_NAME - 1u && arm_peek(cpu, at + 4u + 2u * i, 2, &ch); i++) {
        out[i] = ch >= 0x20u && ch < 0x7Fu ? (char)ch : '?';
    }
    out[i] = 0;
}

/* A chunk's bytes, -1 if it is none. */
static s32 chunk_bytes(ArmCpu *cpu, const List *chunks, u32 chunk)
{
    u32 bytes;
    return member(cpu, chunks, chunk) && word(cpu, chunk + CHUNK_BYTES, &bytes) && bytes <= 0x7FFFFFFFu ? (s32)bytes : -1;
}

/* What the chunks of a process have together; 0 for the shared ones. */
static u32 owned_bytes(ArmCpu *cpu, const List *chunks, u32 process)
{
    u32 i, owner, sum = 0;
    for (i = 0; i < chunks->n; i++) {
        u32 chunk = object(cpu, chunks, i);
        if (chunk && word(cpu, chunk + CHUNK_PROCESS, &owner) && owner == process) {
            s32 bytes = chunk_bytes(cpu, chunks, chunk);
            sum += bytes > 0 ? (u32)bytes : 0;
        }
    }
    return sum;
}

static int thread(ArmCpu *cpu, u32 obj, const List *chunks, u32 current, const NgTaskTimes *times, NgTask *t)
{
    u32 state, priority, chunk, stack;
    int i;
    memset(t, 0, sizeof *t);
    if (!word(cpu, obj + THREAD_ID, &t->id) || !arm_peek(cpu, obj + THREAD_STATE, 1, &state) ||
        !word(cpu, obj + THREAD_PRIORITY, &priority)) {
        return 0;
    }
    t->state = (int)state;
    t->priority = (int)(s32)priority;
    t->current = obj == current;
    t->bytes = t->stack = t->heap = -1;
    if (word(cpu, obj + THREAD_CHUNK, &chunk)) {
        t->bytes = chunk_bytes(cpu, chunks, chunk);
    }
    if (t->bytes >= 0) {
        t->stack = t->bytes; /* one without a heap of its own */
        if (word(cpu, chunk + CHUNK_STACK, &stack) && stack <= (u32)t->bytes) {
            t->stack = (s32)stack;
            t->heap = t->bytes - t->stack;
        }
    }
    for (i = 0; times && i < times->n; i++) {
        if (times->time[i].obj == obj && times->time[i].id == t->id) {
            t->cycles = times->time[i].cycles;
        }
    }
    name(cpu, obj, t->name);
    return 1;
}

/* ---- CPU time ---- */

/* Where the scheduler makes a thread the current one: once in each firmware
 * looked at, at different addresses:
 *
 *   mov r1, #5             the new thread, in r2, is running now
 *   strb r1, [r2, #0xFC]
 *   ldr r1, =CURRENT_THREAD
 *   str r2, [r1]           <- watched
 *   ldr r0, [r2, #0x168]
 *   mcr p15, 0, r0, c3, c0 */
#define KERNEL_FROM 0x50300000u
#define KERNEL_TO   0x50380000u
#define SWITCH_LEN  6
#define SWITCH_LDR  2 /* the instruction with the offset of its literal */
#define SWITCH_AT   3
static const u32 switch_code[SWITCH_LEN] = { 0xE3A01005u, 0xE5C210FCu, 0xE59F1000u, 0xE5812000u, 0xE5920168u, 0xEE030F10u };

static u32 find_switch(ArmCpu *cpu)
{
    u32 at, v, k, found = 0;
    for (at = KERNEL_FROM; at < KERNEL_TO; at += 4u) {
        u32 literal = 0;
        for (k = 0; k < SWITCH_LEN && word(cpu, at + 4u * k, &v); k++) {
            if (k == SWITCH_LDR) {
                literal = at + 4u * k + 8u + (v & 0xFFFu);
                v &= ~0xFFFu;
            }
            if (v != switch_code[k]) {
                break;
            }
        }
        if (k == SWITCH_LEN && word(cpu, literal, &v) && v == CURRENT_THREAD) {
            if (found) {
                return 0; /* two: not what it is taken for */
            }
            found = at + 4u * SWITCH_AT;
        }
    }
    return found;
}

/* The cycles so far go to the thread that has the CPU. */
static void charge(NgTaskTimes *t, u64 now)
{
    t->time[t->current].cycles += now - t->since;
    t->since = now;
}

static void give(NgTaskTimes *t, ArmCpu *cpu, u32 obj)
{
    NgTaskTime *e;
    u32 id = 0;
    int i, oldest = 0;
    word(cpu, obj + THREAD_ID, &id);
    for (i = 0; i < t->n && t->time[i].obj != obj; i++) {
        if (t->time[i].seen < t->time[oldest].seen) {
            oldest = i;
        }
    }
    if (i == t->n) {
        if (t->n < NG_TASKS_MAX) {
            t->n++;
        } else {
            i = oldest;
        }
        t->time[i].obj = 0;
    }
    e = &t->time[i];
    if (e->obj != obj || e->id != id) { /* also another thread where one has ended */
        e->obj = obj;
        e->id = id;
        e->cycles = 0;
    }
    e->seen = cpu->cycles;
    t->current = i;
}

static void switched(ArmCpu *cpu, void *ctx)
{
    NgTaskTimes *t = (NgTaskTimes *)ctx;
    charge(t, cpu->cycles);
    give(t, cpu, cpu->r[2]);
}

int ng_task_times_start(NgTaskTimes *t, ArmCpu *cpu)
{
    List threads;
    u32 current, at;
    if (t->on || t->failed) {
        return t->on;
    }
    if (!container(cpu, THREADS, &threads) || !word(cpu, CURRENT_THREAD, &current) || !member(cpu, &threads, current)) {
        return 0;
    }
    at = find_switch(cpu);
    if (!at) {
        t->failed = 1;
        return 0;
    }
    t->on = 1;
    t->n = 0;
    t->began = t->since = cpu->cycles;
    give(t, cpu, current);
    cpu->watch = switched;
    cpu->watch_ctx = t;
    cpu->watch_pc = at;
    return 1;
}

void ng_task_times_stop(NgTaskTimes *t, ArmCpu *cpu)
{
    if (t->on) {
        cpu->watch = NULL;
        cpu->watch_ctx = NULL;
        cpu->watch_pc = 0;
    }
    t->on = t->failed = 0;
}

/* ---- the list ---- */

int ng_tasks_read(ArmCpu *cpu, NgTasks *out, NgTaskTimes *times)
{
    List processes, threads, chunks;
    u32 i, k, current, owner;
    int n = 0;
    out->n = 0;
    out->shared = 0;
    out->cycles = 0;
    if (!container(cpu, PROCESSES, &processes) || !container(cpu, THREADS, &threads) || !container(cpu, CHUNKS, &chunks) ||
        !word(cpu, CURRENT_THREAD, &current) || !member(cpu, &threads, current)) {
        return 0;
    }
    if (times && times->on) {
        charge(times, cpu->cycles);
        out->cycles = cpu->cycles - times->began;
    } else {
        times = NULL;
    }
    for (i = 0; i < processes.n && n < NG_TASKS_MAX; i++) {
        u32 process = object(cpu, &processes, i);
        NgTask *t = &out->task[n];
        if (!process) {
            continue;
        }
        memset(t, 0, sizeof *t);
        t->stack = t->heap = -1;
        if (!word(cpu, process + PROCESS_ID, &t->id)) {
            continue;
        }
        t->bytes = (s32)owned_bytes(cpu, &chunks, process);
        name(cpu, process, t->name);
        n++;
        for (k = 0; k < threads.n && n < NG_TASKS_MAX; k++) {
            u32 obj = object(cpu, &threads, k);
            if (obj && word(cpu, obj + THREAD_PROCESS, &owner) && owner == process) {
                n += thread(cpu, obj, &chunks, current, times, &out->task[n]);
            }
        }
    }
    out->shared = owned_bytes(cpu, &chunks, 0);
    out->n = n;
    return n;
}
