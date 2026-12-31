/* ngage-emu: the processes and threads of the Symbian kernel, or of Linux
 * (device/phantomos), read from the running phone's memory, and the CPU time
 * each thread gets. Nothing of the phone changes by it.
 *
 * Where the Symbian kernel keeps them is in docs/KERNEL-OBJECTS.md. The addresses
 * are the same in NEM-4 V3.30, V3.46, V3.47 and V4.03. What is found there
 * is checked before it is used, so another firmware gives no tasks rather
 * than wrong ones. Linux has a table that says where (its mach-ngage/tasks.c). */
#ifndef NG_TASKS_H
#define NG_TASKS_H

#include "arm915t.h"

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

typedef enum
{
    NG_TASKS_NONE = 0,
    NG_TASKS_SYMBIAN,
    NG_TASKS_LINUX
} NgTasksOs;

/* Of Linux: the kernel's own threads, the idle one with id 0 among them, are
 * those of a "process" with id 0. A process's bytes are those it has in
 * memory, -1 for the kernel; a thread's are not known (-1). Priorities are as
 * in top: 20 is the usual one, less goes first. */
typedef struct NgTasks
{
    int os; /* NgTasksOs */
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
    int on;     /* NgTasksOs whose threads are counted */
    int failed; /* this firmware's scheduler was not found */
    u32 id_at;  /* a thread's id, from its object */
    u32 table;  /* where Linux's table was last */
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
