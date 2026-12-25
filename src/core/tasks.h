/* ngage-emu: the Symbian kernel's processes and threads, read from the
 * running phone's memory, and the CPU time each thread gets. Nothing of the
 * phone changes by it.
 *
 * Where the kernel keeps them is in docs/KERNEL-OBJECTS.md. The addresses
 * are the same in NEM-4 V3.30, V3.46, V3.47 and V4.03. What is found there
 * is checked before it is used, so another firmware gives no tasks rather
 * than wrong ones. */
#ifndef NG_TASKS_H
#define NG_TASKS_H

#include "arm920t.h"

#define NG_TASKS_MAX 256 /* processes and threads together */
#define NG_TASK_NAME 40

typedef enum
{
    NG_TASK_PROCESS = 0, /* not a thread: it has no state */
    NG_TASK_SUSPENDED = 1,
    NG_TASK_WAITING = 2, /* for a semaphore, so for a request, too */
    NG_TASK_MUTEX = 3,
    NG_TASK_READY = 4,
    NG_TASK_RUNNING = 5,
    NG_TASK_DEAD = 6
} NgTaskState;

typedef struct NgTask
{
    u32 id;
    int state;    /* NgTaskState, or another number the kernel has there */
    int current;  /* the thread the CPU is with */
    int priority; /* a thread's absolute one */
    /* Memory committed. A process: all its chunks, so its threads' stacks
     * and heaps and its static data. A thread: its stack, and its heap or
     * -1 if it has none of its own; all -1 without a chunk. */
    s32 bytes, stack, heap;
    u64 cycles;              /* a thread's, since the counting began */
    char name[NG_TASK_NAME]; /* printable ASCII, "?" for the rest, cut to fit */
} NgTask;

typedef struct NgTasks
{
    NgTask task[NG_TASKS_MAX];
    int n;
    u32 shared; /* bytes in chunks that belong to no process */
    u64 cycles; /* the CPU's since the counting began; 0: not counted */
} NgTasks;

typedef struct NgTaskTime
{
    u32 obj, id;
    u64 cycles, seen; /* seen: when it was last switched to */
} NgTaskTime;

/* The threads' CPU time: every switch of the kernel's scheduler is watched
 * (ArmCpu.watch) and the cycles since the last one go to the thread that
 * had the CPU. Interrupts, and what ENOS does in them, count for the thread
 * they come in. */
typedef struct NgTaskTimes
{
    int on, failed; /* failed: this firmware's scheduler was not found */
    u64 began, since;
    int current, n; /* of time[] */
    NgTaskTime time[NG_TASKS_MAX];
} NgTaskTimes;

/* Starts counting at the first call with the kernel up; 0 if not counting. */
int ng_task_times_start(NgTaskTimes *t, ArmCpu *cpu);
void ng_task_times_stop(NgTaskTimes *t, ArmCpu *cpu);

/* Every process, each followed by its threads. Returns how many (out->n),
 * 0 while the kernel is not up or for a layout not known. times: the CPU
 * times, or NULL. */
int ng_tasks_read(ArmCpu *cpu, NgTasks *out, NgTaskTimes *times);

#endif
