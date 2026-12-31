/* The part of the Symbian kernel that a program's threads need: threads,
 * semaphores, mutexes, chunks, timers and requests. For epoc.c.
 *
 * All threads of the program run in one Linux thread, and this file switches
 * between them as Symbian does: the ready thread with the highest priority
 * runs, those of the same priority in turn. A thread is switched when it calls
 * the kernel, or by a signal (SIGALRM, when a timer or its turn ends). A real Linux
 * thread for each would run them in another order, and could not be stopped or
 * ended by another one. How each call answers was compared with Symbian
 * (threads.cpp). */
#include <signal.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>

typedef unsigned long long u64;

enum
{
    E_NOT_FOUND = -1,
    E_CANCEL = -3,
    E_NO_MEMORY = -4,
    E_NOT_SUPPORTED = -5,
    E_ARGUMENT = -6,
    E_BAD_HANDLE = -8,
    E_UNDERFLOW = -10,
    E_ALREADY_EXISTS = -11
};
enum
{
    EXIT_KILL,
    EXIT_TERMINATE,
    EXIT_PANIC,
    EXIT_PENDING
};

enum
{
    FREE,
    THREAD,
    PROCESS,
    SEMAPHORE,
    MUTEX,
    CHUNK,
    TIMER,
    SESSION,
    LIBRARY,
    SERVER,
    CHANNEL,
    NOTIFIER,
    UNDERTAKER /* wants to be told of the end of any thread */
};
#define OBJECT_HANDLE 0x7e000000u /* and an object's place: a handle for any of them */

#define NAME      80
#define OBJECTS   512
#define PROCESSES 32
#define HANDLES   1024
#define TLS       16
#define NORMAL    700         /* a thread's priority, see absolute() */
#define TICK      20000       /* so often is it looked at whether another thread that waits has a turn, in microseconds */
#define SLICE     3           /* of these: a thread's turn beside others of its priority */
#define ON_THREAD 0x40000000u /* in a request's number: the thread owns the handle */

struct object;

/* What was started: the program itself, and those of the phone that it needs */
static struct program
{
    u16 file[256]; /* its name, as Symbian would write it */
    int length;
    u16 command[256]; /* what comes after it in the command line */
    int command_length;
    u32 uids[3];
} programs[PROCESSES];
static char program_path[300]; /* the first one's, for Linux */
static const u16 main_name[] = { 'M', 'a', 'i', 'n' };
static int with_interface; /* Symbian's */
static int only_starts;    /* the first one only starts another, which is the game */

struct timer
{
    u32 worked; /* how long the thread did, before. Of those that wait for the same
                 * tick, the one with the least is first: Symbian also lets a thread
                 * that waits only run in nearly every tick (waits.cpp) */
    u64 at;     /* 0: not running */
    u32 *status;
    struct object *thread;
    int listed; /* in running_timers */
    u64 early;  /* may end then if nobody has anything to do, see soon(); 0: only at its tick */
    u64 ended;
    u32 began, passed; /* see fair() */
};

struct logon
{
    u32 *status;
    struct object *thread;
};

/* What only threads and undertakers have. The others are some 300 of
 * 370 in a large game, and this is most of an object. */
static struct running
{
    struct object *of;
    struct sigcontext_arm
    {
        u32 trap_no, error_code, oldmask, r[16], cpsr, fault;
    } context, before;     /* before: an exception that another thread raised */
    struct object *waited; /* for what it waited then */
    u16 category[16];
    struct
    {
        u32 library, value;
    } tls[TLS];
    struct logon logon[8];
} running[OBJECTS / 4];

struct object
{
    int type, refs;
    u16 name[NAME];
    int length;
    struct object *owner; /* a mutex's holder */
    struct object *process;
    struct program *program; /* a process's */
    int count;               /* a semaphore's or mutex's; below 0: how many wait */
    struct timer timer;
    u32 base, size, max; /* a chunk; a thread's stack */

    /* A thread: */
    int ready, suspended, priority, exit, reason;
    struct object *waits; /* for this one, or for a request if it is itself */
    u32 ran;              /* on the processor since it began to wait last, in microseconds */
    int late;             /* for how long it could not run, in 10 ms, see hurry() */
    u32 turn;             /* of those with the same priority, the lowest is next */
    int requests;
    u32 kept[15]; /* r0-r12, sp and lr, if it called the kernel */
    int whole;    /* or it was interrupted, and context is all of them */
    struct running *run;
    int category_length;
    u32 function, parameter, heap, heap_min, heap_max;
    u32 room;             /* addresses behind the stack, kept for the heap */
    int is_network;       /* the first thread of Symbian's program for connections */
    u32 handler, handles; /* a function of its own for its crashes, and for which (KException..) */
    int is_card;          /* a connection to the card's driver, not to the screen's */
    int is_clock;         /* or to the clock's */
    u32 trap_handler, scheduler;
    u32 trap; /* the innermost TTrap; each has the next one out at 0x40 */
};

static struct object objects[OBJECTS];
static struct
{
    struct object *object, *thread; /* the thread that owns it, or 0: the process */
    u32 number;
    struct object *process; /* it ends with this one */
} handles[HANDLES];
static struct object *running_timers[OBJECTS]; /* and some that have ended since */
static int timers_listed;
static u64 timers_next;                                /* none is due before; 0: none runs */
static struct object *current, *process, *main_thread; /* process: the program's own */
static u32 turns;
static int slice, used; /* objects up to here */
static int changed;     /* which thread is to run may have */
int in_kernel = 1;
u32 kernel_stack[4096] __attribute__((aligned(8)));

static int protect(void *at, u32 size, int how) { return my_syscall3(__NR_mprotect, at, size, how); }

static struct timespec stood; /* how long it stood still behind another program */
static volatile int goes_on, forget_keys, keys_there, clock_set = 1;

/* The counter that Linux takes the time from. It goes down 26 times in a
 * microsecond, on an N-Gage QD 34.67 times, and at some clocks of the processor
 * less often. A program here wants to know the time some 1000 times a second, and
 * asking Linux takes much longer: so that is done ten times a second, which also
 * gives the counter's speed. 0: there is none. */
static const volatile u32 *counter;
static int is_qd; /* an N-Gage QD */

static void open_counter(int memory)
{
    static const char qd[] = "nokia,ngage-rh29";
    char name[sizeof qd];
    int fd = open("/proc/device-tree/compatible", O_RDONLY);
    if (fd >= 0) { /* so this is the phone, not a try on a PC */
        is_qd = read(fd, name, sizeof name) == (long)sizeof name && !memcmp(name, qd, sizeof qd);
        void *at = mmap(0, 0x1000, PROT_READ, MAP_SHARED, memory, 0x0c120000);
        close(fd);
        if (at != MAP_FAILED) {
            counter = (const volatile u32 *)((u32)at + 0xa50);
        }
    }
}

/* (us << 24) / steps, without a division of 64 bits */
static u32 clock_speed(u32 us, u32 steps)
{
    u32 speed = 0, rest = us; /* us < steps < 2^25 */
    int i;

    for (i = 0; i < 24; i++) {
        rest <<= 1;
        speed <<= 1;
        if (rest >= steps) {
            rest -= steps;
            speed |= 1;
        }
    }
    return speed;
}

#define CLOCK_ASK 100000 /* us, after which Linux is asked again */

static void read_clock(struct timespec *t)
{
    static struct timespec asked, last; /* what Linux said, and the last answer here */
    static u32 at, speed;               /* the counter then; us for each of its steps, << 24, or 0 */
    u32 passed, us;

    if (counter && speed) {
        passed = at - *counter;
        us = (u32)((u64)passed * speed >> 24);
        if (us < CLOCK_ASK) {
            t->tv_sec = asked.tv_sec;
            t->tv_nsec = asked.tv_nsec + (long)us * 1000;
            if (t->tv_nsec >= 1000000000) {
                t->tv_nsec -= 1000000000;
                t->tv_sec++;
            }
            goto forward;
        }
    }
    passed = at;
    if (counter) {
        at = *counter;
    }
    clock_gettime(CLOCK_MONOTONIC, t);
    if (counter) {
        /* 10 to 500 ms: long enough to measure by, and the product fits */
        us = t->tv_sec - asked.tv_sec > 1 ? 0 : (u32)((t->tv_sec - asked.tv_sec) * 1000000 + (t->tv_nsec - asked.tv_nsec) / 1000);
        passed -= at;
        if (!asked.tv_sec && !asked.tv_nsec) {
            speed = (1u << 24) / (is_qd ? 35 : 26); /* the first time */
        } else if (us >= 10000 && us <= 500000 && passed / 20 > us && passed / 40 < us) {
            speed = clock_speed(us, passed);
        }
        asked = *t;
    }
forward: /* it never goes back */
    if (t->tv_sec < last.tv_sec || (t->tv_sec == last.tv_sec && t->tv_nsec < last.tv_nsec)) {
        *t = last;
    }
    last = *t;
}

/* The time without that, so that a game does not notice */
static void clock_time(struct timespec *t)
{
    static struct timespec last;
    struct timespec is;

    read_clock(&is);
    if (goes_on) {
        goes_on = 0;
        stood.tv_sec += is.tv_sec - last.tv_sec;
        stood.tv_nsec += is.tv_nsec - last.tv_nsec;
        if (stood.tv_nsec < 0) {
            stood.tv_nsec += 1000000000;
            stood.tv_sec--;
        } else if (stood.tv_nsec >= 1000000000) {
            stood.tv_nsec -= 1000000000;
            stood.tv_sec++;
        }
    }
    last = is;
    t->tv_sec = is.tv_sec - stood.tv_sec;
    t->tv_nsec = is.tv_nsec - stood.tv_nsec;
    if (t->tv_nsec < 0) {
        t->tv_nsec += 1000000000;
        t->tv_sec--;
    }
}

static u64 now(void)
{
    struct timespec t;
    clock_time(&t);
    return (u64)t.tv_sec * 1000000 + (u32)t.tv_nsec / 1000;
}

/* 64 of them a second */
static u32 ticks(void)
{
    struct timespec t;
    clock_time(&t);
    return (u32)t.tv_sec * 64 + (u32)t.tv_nsec / 15625000;
}

/* --- Descriptors --- */

/* See e32des16.h: TBufC, TPtrC, TPtr, TBuf, HBufC's pointer */
static void *text_of(u32 *d)
{
    switch (d[0] >> 28) {
    case 0:
        return d + 1;
    case 1:
        return (void *)d[1];
    case 2:
        return (void *)d[2];
    case 3:
        return d + 2;
    }
    return (void *)(d[2] + 4);
}
static int length_of(u32 *d) { return (int)(d[0] & 0xfffffff); }

static void set_length(u32 *d, int n)
{
    d[0] = (d[0] & 0xf0000000u) | (u32)n;
    if (d[0] >> 28 == 4) {
        *(u32 *)d[2] = (u32)n;
    }
}

static void write16(u32 *d, const u16 *p, int n)
{
    if (n > (int)d[1]) {
        n = (int)d[1];
    }
    memcpy(text_of(d), p, (u32)n * 2);
    set_length(d, n);
}

static void text16(const u16 *p, int n)
{
    char b[256];
    int i;
    for (i = 0; i < n && i < 255; i++) {
        b[i] = (char)p[i];
    }
    b[i] = 0;
    say("\"%s\"\n", b);
}

static void set_name(struct object *o, u32 *d)
{
    o->length = d ? length_of(d) : 0;
    if (o->length > NAME) {
        o->length = NAME;
    }
    memcpy(o->name, d ? text_of(d) : 0, (u32)o->length * 2);
}

/* --- Objects and handles --- */

static struct running *new_running(struct object *o)
{
    struct running *r;
    for (r = running; r < running + OBJECTS / 4; r++) {
        if (!r->of || r->of->run != r || r->of->type == FREE) {
            memset(r, 0, sizeof *r);
            r->of = o;
            return r;
        }
    }
    return 0;
}

static struct object *new_object(int type, u32 *name)
{
    int i;
    for (i = 0; i < OBJECTS; i++) {
        struct object *o = &objects[i];
        if (o->type == FREE) {
            int listed = o->timer.listed;
            memset(o, 0, sizeof *o);
            o->timer.listed = listed;
            if (type == THREAD || type == UNDERTAKER) {
                o->run = new_running(o);
                if (!o->run) {
                    return 0;
                }
            }
            if (i >= used) {
                used = i + 1;
            }
            o->type = type;
            o->process = current ? current->process : 0;
            set_name(o, name);
            return o;
        }
    }
    return 0;
}

static struct object *named(int type, u32 *name)
{
    int i, n = length_of(name);
    for (i = 0; i < used; i++) {
        struct object *o = &objects[i];
        if (o->type == type && n && o->length == n && !memcmp(o->name, text_of(name), (u32)n * 2)) {
            return o;
        }
    }
    return 0;
}

/* What Name or FullName give. Returns the length; to has room for 2 * NAME. */
static int name_of(struct object *o, int full, u16 *to)
{
    char local[20];
    int i, n = 0;
    if (full && o->type != PROCESS && (o->type == THREAD || !o->length)) {
        struct object *p = o->process ? o->process : process;
        memcpy(to, p->name, (u32)p->length * 2);
        n = p->length;
        to[n++] = ':';
        to[n++] = ':';
    }
    memcpy(to + n, o->name, (u32)o->length * 2);
    if (!o->length) {
        snprintf(local, sizeof local, "Local-%08x", (u32)o);
        for (i = 0; local[i]; i++) {
            to[n++] = (u8)local[i];
        }
    }
    return n + o->length;
}

/* The object with this handle, or 0. Bit 15 says "not to be closed". */
static struct object *object(u32 handle, int type)
{
    u32 i = (handle & 0x7fff) - 1;
    struct object *o = 0;
    if ((handle | 0x8000) == 0xffff8001u) {
        o = current;
    } else if ((handle | 0x8000) == 0xffff8000u) {
        o = current->process;
    } else if ((handle & 0xff000000u) == OBJECT_HANDLE && (handle & 0xffffffu) < OBJECTS) {
        o = &objects[handle & 0xffffffu];
    } else if (i < HANDLES && handles[i].number == (handle & ~0x8000u)) {
        o = handles[i].object;
    }
    return o && (!type || o->type == type) ? o : 0;
}

/* Gives the caller a handle, through the descriptor in its first argument */
static int give(struct object *o, u32 *to, u32 request)
{
    static u32 again;
    u32 i;
    if (!o) {
        return E_NO_MEMORY;
    }
    for (i = 0; i < HANDLES; i++) {
        if (!handles[i].object) {
            again = (again + 1) & 0x3fff;
            handles[i].object = o;
            handles[i].thread = request & ON_THREAD ? current : 0;
            handles[i].process = current ? current->process : 0;
            handles[i].number = (again << 16) | (i + 1);
            o->refs++;
            memcpy(text_of(to), &handles[i].number, 4);
            set_length(to, 4);
            return 0;
        }
    }
    if (!o->refs) {
        o->type = FREE;
    }
    return E_NO_MEMORY;
}

/* --- Threads --- */

static void make_ready(struct object *t)
{
    t->ready = 1;
    t->waits = 0;
    t->turn = ++turns;
    changed = 1;
}
static void wait_for(struct object *o)
{
    current->ready = 0;
    current->late = 0;
    current->waits = o;
    changed = 1;
}

/* The next thread that waits for this object */
/* SDL mixes a game's sound in a thread of the next lower priority. Programs are
 * a little slower than on Symbian, and one that is always busy would leave it no
 * time. After 30 ms it has the same priority until it waits. */
#define LATE 3
static int rank(const struct object *t) { return t->late >= LATE ? t->priority + 10 : t->priority; }

static struct object *first(struct object *o)
{
    struct object *t = 0;
    int i;
    for (i = 0; i < used; i++) {
        struct object *q = &objects[i];
        if (q->type == THREAD && q->waits == o && q != o &&
            (!t || rank(q) > rank(t) || (rank(q) == rank(t) && q->turn < t->turn))) {
            t = q;
        }
    }
    return t;
}

static void requested(struct object *t, int n)
{
    t->requests += n;
    if (t->waits == t && t->requests >= 0) {
        make_ready(t);
    }
}
static void done(struct object *t, u32 *status, u32 result)
{
    if (t->exit == EXIT_PENDING) {
        *status = result;
        requested(t, 1);
    }
}

static void signal_semaphore(struct object *s, int n)
{
    while (n-- > 0) {
        if (s->count++ < 0) {
            struct object *t = first(s);
            if (t) {
                make_ready(t);
            }
        }
    }
}
static void signal_mutex(struct object *m)
{
    struct object *t = 0;
    if (m->count++ < 0) {
        t = first(m);
    }
    m->owner = t;
    if (t) {
        make_ready(t);
    }
}

/* Counts the time of the current thread. */
static u32 since;
static u32 *kept_now __attribute__((used)); /* current's, whenever the program runs */
static void switch_to(struct object *t)
{
    u32 time = (u32)now();
    current->ran += time - since;
    since = time;
    current = t;
}

/* The one signal there is while a program computes: for the next timer that is due,
 * or when another thread may have its turn. Each costs Linux some 20,000 cycles. */
static u64 alarm_at;
static volatile int alarm_late; /* it came while in_kernel */
static void set_alarm(u64 at)
{
    struct
    {
        long every[2], first[2];
    } t = { { 0, 0 }, { 0, 1 } };
    u64 time;
    u32 left;
    if (!at || (alarm_at && alarm_at <= at)) {
        return;
    }
    time = now();
    left = at > time ? (at - time > 900000 ? 900000 : (u32)(at - time)) : 1;
    t.first[1] = (long)left;
    alarm_at = time + left;
    my_syscall3(__NR_setitimer, 0, &t, 0); /* ITIMER_REAL */
}

static void start_timer(struct timer *t, u64 at, u32 *status)
{
    if (!t->listed) {
        t->listed = 1;
        running_timers[timers_listed++] = (struct object *)((u32)t - __builtin_offsetof(struct object, timer));
    }
    if (!timers_next || at < timers_next) {
        timers_next = at;
    }
    t->at = at;
    switch_to(current);
    t->worked = current->ran;
    current->ran = 0;
    t->status = status;
    t->thread = current;
}
static u64 timers(void);
/* A tick and what ends with it are one on Symbian: nobody may see the new tick
 * and start to wait before those that waited for it have run. */
static void catch_up(void)
{
    if (alarm_at && alarm_at <= now()) {
        timers();
    }
}

/* When a wait ends on Symbian: at a tick, the next one for less than a tick, the
 * one after that for less than two, and so on (waits.cpp measures it). Games count on it: a loop that waits
 * a moment gives threads of a lower priority a whole tick. */
static u64 after(u32 time)
{
    struct timespec t;
    catch_up();
    clock_time(&t);
    return (u64)t.tv_sec * 1000000 + (u64)((u32)t.tv_nsec / 15625000 + time / 15625 + 1) * 15625;
}

/* On Symbian a game that needs 20 ms for a picture and then waits a moment for the
 * next tick has 32 pictures a second. Here it need not wait if nobody else has
 * anything to do: but at least as long as it asked for, and it does not get more
 * turns than on Symbian if it computed nothing. */
static void soon(struct timer *t, u32 time)
{
    u64 a = now() + time, b = t->ended + (u64)(time / 15625 + 1) * 15625;
    t->early = a > b ? a : b;
}

/* A CPeriodic whose callback takes longer than its interval is always due, and active
 * objects of the same priority that come after it never have their turn: a match of Puyo
 * Pop that paused did not take the choice in its menu, and the next key ended it (its
 * object was still active) [EMU]. There are finished requests left when it starts again,
 * before its callback: if so twice, this round is longer by what the last one took. */
static u32 fair(struct timer *t, u32 time, const u32 *sp)
{
    u32 start = (u32)now();
    int periodic = sp[3] == export(EUSER, 22) + 0x2c && sp[6] == export(EUSER, 967) + 0x10; /* CTimer::After, CPeriodic::RunL [ROM] */
    if (!periodic || current->requests <= 0) {
        t->passed = 0;
    } else if (++t->passed == 2) {
        t->passed = 0;
        time += start - t->began > 1000000 ? 1000000 : start - t->began;
    }
    t->began = start;
    return time;
}

/* Nobody runs: ends such a wait, or says when the first one may end, or 0. */
static void stop_timer(struct timer *t, int result);
static u64 end_early(void)
{
    struct timer *t = 0;
    int i;
    for (i = 0; i < timers_listed; i++) {
        struct object *o = running_timers[i];
        if (o->type != FREE && o->timer.at && o->timer.early && (!t || o->timer.early < t->early)) {
            t = &o->timer;
        }
    }
    if (t && t->early <= now()) {
        stop_timer(t, 0);
    }
    return t ? t->early : 0;
}

static void stop_timer(struct timer *t, int result)
{
    if (t->at) {
        t->at = t->early = 0;
        t->ended = now();
        if (t->status) {
            done(t->thread, t->status, (u32)result);
        } else {
            make_ready(t->thread); /* it is in screen_driver() */
        }
    }
}

/* Ends the timers that are due. Returns when the next one is, or 0. */
static u64 timers(void)
{
    int ended_one = 0, running = current->ready;
    for (;;) {
        u64 time = now();
        struct object *first_one = 0;
        int i;
        if (timers_next > time && !ended_one) {
            return timers_next;
        }
        for (i = 0; i < timers_listed; i++) { /* also a thread has one, for User::After */
            struct object *o = running_timers[i];
            if (o->type == FREE || !o->timer.at) {
                o->timer.listed = 0;
                running_timers[i--] = running_timers[--timers_listed];
                continue;
            }
            if ((!first_one || o->timer.at < first_one->timer.at || (o->timer.at == first_one->timer.at && o->timer.worked < first_one->timer.worked))) {
                first_one = o;
            }
        }
        timers_next = first_one ? first_one->timer.at : 0;
        if (!first_one || first_one->timer.at > time) {
            if (ended_one && running) { /* whose thread runs at once, also beside one of the same priority */
                current->turn = ++turns;
                changed = 1;
            }
            return first_one ? first_one->timer.at : 0;
        }
        ended_one |= first_one->timer.thread != current;
        stop_timer(&first_one->timer, 0);
    }
}

static void end_session(struct object *o);
static void end_own_session(struct object *o);
static void end_server(struct object *o);
struct stream;
static u32 play(struct stream *s, u32 *data);
static u32 link_call(u32 what, u32 *a);
static void link_look(void);
static int link_waits(void);
static u32 link_function(u32 ordinal);
static u32 net_call(u32 what, u32 *a);
static void net_look(void);
static int net_waits(void);
static u32 network_function(u32 library, u32 uid, u32 ordinal);
#define LINK_TIME 15000 /* so often a Bluetooth connection is looked at, in microseconds */
static u64 utc(void);
static void wait_for_keys(u32 time);
static int screen_touched(u32 at);
static void let_touch(void);
static void read_keys(void);
static void settle(void);

static void let_go(struct object *o)
{
    struct object *t;
    if (--o->refs > 0 || (o->type == THREAD && o->exit == EXIT_PENDING)) {
        return;
    }
    while (o->type != THREAD && (t = first(o)) != 0) {
        make_ready(t);
    }
    if (o->type == TIMER) {
        stop_timer(&o->timer, E_CANCEL);
    }
    if (o->type == CHUNK) {
        munmap((void *)o->base, o->max);
    }
    if (o->type == SESSION) {
        if (o->owner) {
            end_own_session(o);
        } else {
            end_session(o);
        }
    }
    if (o->type == SERVER) {
        end_server(o);
    }
    if (o->type == PROCESS && o->program && o->program != programs) {
        o->program->length = 0; /* its place is for another one */
    }
    o->type = FREE;
}

static int close_handle(u32 handle)
{
    struct object *o = object(handle, 0);
    if (!o || handle >> 16 == 0xffff || (handle & 0xff000000u) == OBJECT_HANDLE) { /* the last: a server's name for a client's thread */
        return 0;
    }
    handles[(handle & 0x7fff) - 1].object = 0;
    let_go(o);
    return 0;
}

static int vibra_on; /* see vibra.h */
static void vibrate(int on);

static void ended(int why)
{
    int i, n = 0;
    say("the program ended with %d; the kernel calls it used:", why);
    for (i = 0; i < 0x100; i++) {
        if (calls[i]) {
            say(" %x(%u)", i, calls[i]);
            if (!(++n & 31)) {
                say("\n");
            }
        }
    }
    say("\n");
    for (i = 0; i < used; i++) {
        if (objects[i].type == SESSION) {
            end_session(&objects[i]);
        }
    }
    if (vibra_on) {
        vibrate(0);
    }
    settle();
    exit(0);
}

/* The last request to the kernel server, for the log: EUSER ends a thread with
 * USER 83 if one failed that must not */
static struct
{
    struct object *thread;
    u32 number;
    int error;
} asked;

static u32 upper(u32 c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

/* What only starts the game may end once the game runs (Grand Theft Auto III): from
 * then on the game is what counts. */
static int hand_over(void)
{
    static const char apps[] = "E:\\SYSTEM\\APPS\\";
    int i, k;

    for (i = 0; only_starts && i < used; i++) {
        const struct object *o = &objects[i];
        if (o->type == PROCESS && o->program != programs && o->owner && o->owner->exit == EXIT_PENDING) {
            for (k = 0; apps[k] && upper(o->program->file[k]) == apps[k]; k++) {
            }
            if (!apps[k]) {
                main_thread = o->owner;
                return 1;
            }
        }
    }
    return 0;
}

static void phone_forget(const struct object *t); /* what these three were to tell the thread */
static void link_forget(const struct object *t);
static void net_forget(const struct object *t);

static void end_thread(struct object *t, int type, int reason, const u16 *category, int length)
{
    int i, k;
    if (t->exit != EXIT_PENDING) {
        return;
    }
    if (type == EXIT_PANIC) {
        say("thread ");
        for (i = 0; i < t->length; i++) {
            say("%c", t->name[i]);
        }
        say(" panicked with %d, ", reason);
        text16(category, length);
        if (reason == 83 && asked.thread == t) {
            say("its request %x failed with %d\n", asked.number, asked.error);
        }
    }
    if (t == main_thread && !hand_over()) {
        ended(reason);
    }
    if (t->waits && t->waits != t) {
        t->waits->count++; /* it was in the queue */
    }
    t->ready = 0;
    t->waits = 0;
    t->timer.at = 0;
    t->reason = reason;
    t->category_length = length > 16 ? 16 : length;
    memcpy(t->run->category, category, (u32)t->category_length * 2);
    t->refs++;
    for (i = 0; i < used; i++) {
        struct object *o = &objects[i];
        if (o->type == TIMER && o->timer.thread == t) {
            o->timer.at = 0;
        }
        if (o->type == MUTEX && o->owner == t) {
            signal_mutex(o);
        }
        for (k = 0; k < 8; k++) {
            if ((o->type == THREAD || o->type == UNDERTAKER) && o->run->logon[k].thread == t) {
                o->run->logon[k].status = 0;
            }
        }
    }
    t->exit = type;
    changed = 1;
    for (i = 0; i < used; i++) {
        struct object *o = &objects[i], *was = current;
        if (o->type == UNDERTAKER && o->run->logon[0].status) {
            u32 d[2] = { 0, 0 };
            u32 *status = o->run->logon[0].status;
            current = o->run->logon[0].thread; /* its process gets the handle */
            give(t, d, 0);
            current = was;
            *(u32 *)o->base = d[1];
            o->run->logon[0].status = 0;
            done(o->run->logon[0].thread, status, 0);
        }
    }
    for (i = 0; i < 8; i++) {
        if (t->run->logon[i].status) {
            done(t->run->logon[i].thread, t->run->logon[i].status, (u32)reason);
        }
    }
    if (t->heap && --((u32 *)t->heap)[4] == 0) { /* nobody else has this heap (iAccessCount) */
        k = (int)((u32 *)t->heap)[7];            /* its critical section */
        close_handle(((u32 *)t->heap)[6]);
        close_handle((u32)k);
    }
    for (i = 0; i < HANDLES; i++) {
        if (handles[i].object && handles[i].thread == t) {
            close_handle(handles[i].number);
        }
    }
    phone_forget(t);
    link_forget(t);
    net_forget(t);
    munmap((void *)t->base, t->size + t->room);
    if (t->process && t->process->owner == t) { /* the first thread's end is the process's */
        struct object *p = t->process;
        for (i = 0; i < used; i++) {
            if (objects[i].type == THREAD && objects[i].process == p) {
                end_thread(&objects[i], type, reason, category, length);
            }
        }
        for (i = 0; i < HANDLES; i++) {
            if (handles[i].object && handles[i].process == p) {
                close_handle(handles[i].number);
            }
        }
    }
    let_go(t);
}

static void kill_thread(struct object *t, int type, int reason)
{
    static const u16 names[2][9] = { { 'K', 'i', 'l', 'l' }, { 'T', 'e', 'r', 'm', 'i', 'n', 'a', 't', 'e' } };
    end_thread(t, type, reason, names[type], type == EXIT_KILL ? 4 : 9);
}

/* A new thread begins here, on its own stack */
static u32 export(u32 header, u32 ordinal);
static u32 rom_path(const char *path);

/* A phone enters itself as a modem. Call of Duty's library for the Arena reads the
 * name of its driver, whether there is one or not. Returns an error, or 0. */
static int __attribute__((noinline)) first_modem(u32 commdb, u32 *settings)
{
    static const struct
    {
        u32 length;
        u16 text[14];
    } modem = { 5, u"Modem" }, name = { 4, u"Name" }, driver = { 7, u"TSYName" }, own = { 12, u"phonetsy.tsy" };
    u32 *table = ((u32 * (*)(u32 *, const void *)) export(commdb, 31))(settings, &modem); /* OpenTableLC */
    int error = ((int (*)(u32 *)) export(commdb, 18))(table);                             /* GotoFirstRecord */
    u32 id;
    if (error == E_NOT_FOUND) {
        error = ((int (*)(u32 *, u32 *)) export(commdb, 22))(table, &id); /* InsertRecord */
        if (!error) {
            void (*write)(u32 *, const void *, const void *) = (void (*)(u32 *, const void *, const void *)) export(commdb, 76);
            write(table, &name, &own);
            write(table, &driver, &own);
            error = ((int (*)(u32 *, int, int)) export(commdb, 37))(table, 0, 0); /* PutRecordChanges */
        }
    }
    ((void (*)(void)) export(EUSER, 824))(); /* CleanupStack::PopAndDestroy */
    return error;
}

/* A new phone's telephone program is the first that opens the settings for the
 * Internet (CCommsDatabase), with 1 for their kind: that copies them from the ROM and
 * notes the kind in them. Those who open them without one, as Symbian's network
 * does, need that. Here it is done before the network starts. */
static void __attribute__((noinline)) first_settings(void)
{
    u32 commdb = rom_path("system/libs/commdb.dll"), cleanup, trap[64];
    int error = 0, modem;
    if (!commdb) {
        return;
    }
    cleanup = ((u32 (*)(void)) export(EUSER, 746))();                   /* CTrapCleanup::New */
    if (!((int (*)(u32 *, int *)) export(EUSER, 1148))(trap, &error)) { /* TTrap::Trap */
        u32 *settings = ((u32 * (*)(int)) export(commdb, 27))(1);       /* CCommsDatabase::NewL */
        modem = first_modem(commdb, settings);
        ((void (*)(void)) export(EUSER, 1164))(); /* TTrap::UnTrap */
        ((void (*)(u32 *, int))((u32 *)*settings)[2])(settings, 3);
        error = modem;
    }
    if (error) {
        say("settings for the Internet: error %d\n", error);
    }
    ((void (*)(u32, int))(*(u32 **)cleanup)[2])(cleanup, 3);
}

static void __attribute__((used)) begin(struct object *t)
{
    int r = E_NO_MEMORY;
    if (!t->heap) {
        t->heap = ((u32 (*)(u32, u32, u32, u32)) export(EUSER, 166))(0, t->heap_min, t->heap_max, 0x400);
    }
    if (t->heap) {
        if (t->is_network) {
            first_settings();
        }
        r = ((int (*)(u32))t->function)(t->parameter);
    }
    ((void (*)(int)) export(EUSER, 397))(r); /* User::Exit */
}

static int same(const u16 *a, const u16 *b, int n);

/* Memory where Symbian would have it. There each program has the lowest addresses
 * for itself: its variables at 400000, its stack and heap at 500000, more of it
 * from there on in steps of 1 MB (measured on V4.03). Games count on it: Tony Hawk's
 * Pro Skater keeps addresses in 24 bits. All programs share one space here, so only
 * the game gets these, and those of the phone what is above. Returns 0 if there is
 * none left. */
enum
{
    GAME,
    PHONE,
    CODE
};
static u32 place(int area, u32 size, int how)
{
    static const u32 first[] = { 0x500000, 0x04000000, 0x20000000 }, end[] = { 0x04000000, 0x20000000, 0x30000000 };
    static u32 next[] = { 0, 0x04000000, 0x20000000 };
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | 0x100000 /* MAP_FIXED_NOREPLACE */;
    const u32 step = area == GAME ? 0x100000 : 0x1000;
    u32 at, p;
    int again;

    size = (size + 0xfff) & ~0xfffu;
    for (again = 0; again < 2; again++) {
        for (at = area == GAME || again ? first[area] : next[area]; size <= end[area] - at; at += step) {
            p = (u32)mmap((void *)at, size, how, flags, -1, 0);
            if (p == at) {
                next[area] = at + size;
                return at;
            }
            if (p < 0xfffff000) {
                munmap((void *)p, size);
            }
        }
    }
    say("no place for %x bytes in area %d\n", size, area);
    return 0;
}

static int area_of(const struct object *process)
{
    return (process->program == programs && !only_starts) || upper(process->program->file[0]) == 'E' ? GAME : PHONE;
}

#define HEAP_MOST 0xc00000 /* more than is ever free */
/* Its stack, and right behind it the place for its heap, as on Symbian: The Sims
 * copies more from the end of the stack than there is. */
static int place_stack(struct object *t, int area)
{
    t->room = t->heap ? 0 : ((t->size + t->heap_max + 0xfffff) & ~0xfffffu) - t->size;
    t->base = place(area, t->size + t->room, PROT_NONE);
    return t->base && !protect((void *)(t->base + 0x1000), t->size - 0x1000, PROT_READ | PROT_WRITE);
}

static void begin_at(struct object *t)
{
    t->whole = 1;
    t->run->context.r[0] = (u32)t;
    t->run->context.r[13] = t->base + t->size;
    t->run->context.r[15] = (u32)begin & ~1u;
    t->run->context.cpsr = (u32)begin & 1 ? 0x30 : 0x10;
}

static int new_thread(u32 *a, u32 request)
{
    u32 *d = text_of((u32 *)a[3]); /* function, stack, heap, its sizes, parameter */
    struct object *t;
    int r;

    if (named(THREAD, (u32 *)a[2])) {
        return E_ALREADY_EXISTS;
    }
    t = new_object(THREAD, (u32 *)a[2]);
    if (!t) {
        return E_NO_MEMORY;
    }
    t->size = (d[1] + 0x1fff) & ~0xfffu; /* with a page that nothing may touch */
    t->heap = d[2];
    t->heap_min = d[3];
    t->heap_max = d[4];
    if (!place_stack(t, area_of(current->process))) {
        t->type = FREE;
        return E_NO_MEMORY;
    }
    t->exit = EXIT_PENDING;
    t->priority = NORMAL;
    t->suspended = 1;
    t->ready = 1;
    t->function = d[0];
    t->parameter = d[5];
    if (t->heap) {
        ((u32 *)t->heap)[4]++;
    }
    begin_at(t);
    r = give(t, (u32 *)a[0], request);
    if (r) {
        munmap((void *)t->base, t->size + t->room);
        t->type = FREE;
    }
    return r;
}

/* Up to 1000: absolute (TThreadPriority); a program's own ones are around 350 */
static int absolute(int p) { return p >= 100 ? p * 2 : p == -30 ? 0
                                                                : NORMAL + p; }
static int relative(int p) { return !p ? -30 : p > NORMAL + 30 || p < NORMAL - 30 ? p / 2
                                                                                  : p - NORMAL; }

/* --- Chunks --- */

static u32 memory_free(u32 most);

/* A game may take all it could ever need at once and use little: of Mile High
 * Pinball's heap of 6768 KB 4 MB are not touched in its menu. Such a piece stays
 * empty, as Linux gives the memory only once it is written. So it may also be
 * larger than what is free, by SPARE: Habbo Islands wants 7000 KB and Crash Nitro
 * Kart 6704 KB, a phone had 50 to 120 KB less, and they ended [DEV]; Spider-Man 2
 * wants 6988 KB for its flights, 2264 KB more than were free [DEV]. */
#define LARGE_PIECE 0x100000
#define SPARE       0x260000
/* Atari Masterpieces Vol. 2 asks for 96 pieces of 50 KB, only to see whether it gets
 * them, and says that the memory is full if not; 2.6 MB were missing [DEV]. So pieces
 * from 32 KB on stay empty, too, once less than ROOMY would be left, and may be so
 * much more than what is free, PROMISED, together. */
#define PIECE    0x8000
#define ROOMY    0x280000
#define PROMISED 0x300000

/* What the program has, but has not written to yet: no page of it exists */
static u32 memory_empty(void)
{
    char text[96], *p = text;
    u32 n[7] = { 0 }, i; /* in pages: size, resident, shared, code, 0, data, 0 */
    int fd = open("/proc/self/statm", O_RDONLY), length = fd < 0 ? 0 : (int)read(fd, text, sizeof text - 1);

    if (fd >= 0) {
        close(fd);
    }
    text[length > 0 ? length : 0] = 0;
    for (i = 0; i < 7 && *p; i++) {
        n[i] = (u32)strtoul(p, &p, 10);
    }
    return n[5] + n[2] > n[1] ? (n[5] + n[2] - n[1]) << 12 : 0;
}

/* Linux gives memory away before it is there, and ends the program when it is not.
 * Symbian says no. So this looks what is free, for small pieces not each time. *fill
 * is 0 for a piece that is to stay empty. */
static int memory_there(u32 size, int *fill)
{
    static u32 left;
    u32 empty = 0;
    if (size >= PIECE || left < size + 0x40000) {
        left = memory_free(0x1000000);
    }
    *fill = size < PIECE || (size < LARGE_PIECE && left > size + ROOMY);
    if (!*fill && size < LARGE_PIECE) {
        empty = memory_empty();
    }
    if (left + (size >= LARGE_PIECE ? SPARE : *fill ? 0
                                                    : PROMISED) <
        size + empty) {
        say("no memory for %u KB, %u KB are free\n", size >> 10, left >> 10);
        return 0;
    }
    if (*fill) {
        left -= left < size ? left : size;
    }
    return 1;
}

static int adjust(struct object *c, u32 size)
{
    size = (size + 0xfff) & ~0xfffu;
    if (size > c->max) {
        return E_ARGUMENT;
    }
    if (size > c->size) {
        void *p = (void *)(c->base + c->size);
        int fill;
        if (!memory_there(size - c->size, &fill) || protect(p, size - c->size, PROT_READ | PROT_WRITE | PROT_EXEC)) {
            return E_NO_MEMORY;
        }
        if (fill) {
            memset(p, 0x29, size - c->size); /* like most free memory on Symbian */
        }
    } else if (size < c->size) {
        mmap((void *)(c->base + size), c->size - size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    }
    c->size = size;
    return 0;
}

static int new_chunk(u32 *a, u32 *name, u32 request)
{
    u32 *d = text_of((u32 *)a[2]); /* size, maximum, 1 for code */
    struct object *c;
    /* FIFA 2005 sometimes draws one line above its picture. On Symbian the pictures
     * of other programs are there, here it can be the first one. */
    static const u16 pictures[] = { 'F', 'b', 's', 'L', 'a', 'r', 'g', 'e', 'C', 'h', 'u', 'n', 'k' };
    const u32 before = name && length_of(name) == 13 && same(text_of(name), pictures, 13) ? 0x2000 : 0;
    int r;

    if (name && named(CHUNK, name)) {
        return E_ALREADY_EXISTS;
    }
    c = new_object(CHUNK, name);
    if (!c) {
        return E_NO_MEMORY;
    }
    c->max = (d[1] + 0xfffff) & ~0xfffffu;
    /* RChunk::CreateLocalCode: next to the programs, as on Symbian. Glimmerati jumps
     * from there into its own code, which reaches 32 MB. */
    if (current->room && !current->heap) { /* its heap: begin() */
        c->base = current->base + current->size;
        c->max = current->room;
        current->room = 0;
    } else {
        c->base = place(d[2] == 1 ? CODE : area_of(current->process), c->max + before, PROT_NONE);
    }
    if (!c->base) {
        c->type = FREE;
        return E_NO_MEMORY;
    }
    if (before) {
        protect((void *)c->base, before, PROT_READ | PROT_WRITE);
        c->base += before;
    }
    r = adjust(c, d[0]);
    if (!r) {
        r = give(c, (u32 *)a[0], request);
    }
    if (r) {
        munmap((void *)(c->base - before), c->max + before);
        c->type = FREE;
    }
    return r;
}

/* --- The calls --- */

/* TChar::TCategory, roughly: the letters of Europe, and what is not drawn. The ROM's
 * text layout draws all but separators and control characters, so U+2029, which ends
 * each text in an editor, was a box behind it when it counted as punctuation. */
static u32 category(u32 c)
{
    enum
    {
        CAPITAL = 0x00,
        SMALL = 0x01,
        OTHER_LETTER = 0x10,
        DIGIT = 0x40,
        PUNCTUATION = 0x56,
        SPACE = 0x70,
        LINE_END = 0x71,
        PARAGRAPH_END = 0x72,
        CONTROL = 0x80,
        FORMAT = 0x81,
        PRIVATE_USE = 0xf1
    };

    if (c < 0x80) {
        return c >= 'A' && c <= 'Z'   ? CAPITAL
               : c >= 'a' && c <= 'z' ? SMALL
               : c >= '0' && c <= '9' ? DIGIT
               : c == ' '             ? SPACE
               : c < ' ' || c == 0x7f ? CONTROL
                                      : PUNCTUATION;
    }
    if (c < 0xa0) {
        return CONTROL;
    }
    if (c == 0xa0 || (c >= 0x2000 && c <= 0x200b) || c == 0x3000) {
        return SPACE;
    }
    if (c == 0x2028 || c == 0x2029) {
        return c == 0x2028 ? LINE_END : PARAGRAPH_END;
    }
    if ((c >= 0x200c && c <= 0x200f) || (c >= 0x202a && c <= 0x202e) || c == 0xfeff) {
        return FORMAT;
    }
    if ((c >= 0xc0 && c < 0x250 && c != 0xd7 && c != 0xf7) || (c >= 0x386 && c < 0x530) || (c >= 0x1e00 && c < 0x2000)) {
        /* Most alphabets have a capital and its small letter side by side, these do not */
        const int rows = c < 0x100 || (c >= 0x386 && c < 0x3cf) || (c >= 0x400 && c < 0x460);
        const int small = (c >= 0xdf && c < 0x100) || (c >= 0x3ac && c < 0x3cf) || (c >= 0x430 && c < 0x460);

        return (rows ? small : (int)(c & 1)) ? SMALL : CAPITAL;
    }
    if ((c >= 0x5d0 && c < 0x1e00) || (c >= 0x3041 && c < 0xd7a4)) {
        return OTHER_LETTER;
    }
    return c >= 0xe000 && c < 0xf900 ? PRIVATE_USE : PUNCTUATION;
}

/* What a program has added to the clock: Linux keeps its own. */
static u64 clock_added;

/* Microseconds since the year 0, as Symbian counts them */
#define YEAR_1970 0x00dcddb30f2f8000ull
static u64 utc(void)
{
    static u32 seconds, part;    /* what Linux said */
    static u64 asked_at, synced; /* and when */
    struct timespec c;
    struct timeval t;
    u64 time;
    read_clock(&c);
    time = (u64)c.tv_sec * 1000000 + (u32)c.tv_nsec / 1000;
    if (time - synced > 4000000 || clock_set) {
        u64 is, was = (u64)seconds * 1000000 + part + (time - asked_at);
        gettimeofday(&t, 0);
        is = (u64)t.tv_sec * 1000000 + (u32)t.tv_usec;
        if (clock_set || is > was || was - is > 1000) { /* else it would go back a little */
            seconds = (u32)t.tv_sec;
            part = (u32)t.tv_usec;
            asked_at = time;
        }
        clock_set = 0;
        synced = time;
    }
    part += (u32)(time - asked_at);
    asked_at = time;
    for (; part >= 1000000; part -= 1000000) {
        seconds++;
    }
    /* It goes on with each tick only. */
    return clock_added + YEAR_1970 + (u64)seconds * 1000000 + part / 15625 * 15625;
}

static void panic(const char *what, int reason)
{
    u16 c[16];
    int n;
    for (n = 0; what[n]; n++) {
        c[n] = (u8)what[n];
    }
    end_thread(current, EXIT_PANIC, reason, c, n);
}

#include "files.h"
#include "screen.h"

#include "card.h"
#include "clock.h"

#include "link.h"
#include "modules.h"

/* See vibra.h */
static u32 vibra_driver(void);
static int is_vibra_driver(const u16 *file, int length);

static u32 *request_status; /* where the answer to the request goes */

#include "servers.h"

#include "locale.h"

#include "phone.h"

/* TExcType and the bits of KException.. for each: whether the thread wants to
 * know of it by itself */
static int is_handled(const struct object *t, u32 type)
{
    static const u8 kinds[] = { 0x10, 0x20, 0x40, 0x40, 0x20, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10,
                                0x10, 8, 8, 8, 8, 8, 8, 8, 1, 2, 4 };
    return t->handler && type < sizeof kinds && (t->handles & kinds[type]);
}

/* Where a thread goes on with its handler, and then where it was: see c000ff */
extern void raised(void);
asm(".arm\nraised:\n mov lr,pc\n bx r1\n ldr r12,=0xc000ff\n bl entered\n.ltorg\n");

/* RThread::RaiseException */
static u32 raise_in(struct object *t, u32 type)
{
    struct sigcontext_arm *c = &t->run->context;
    if (t == current) {
        return (u32)-2; /* EUSER calls the handler */
    }
    if (t->exit != EXIT_PENDING) {
        return 0;
    }
    if (!is_handled(t, type)) {
        static const u16 what[] = { 'K', 'E', 'R', 'N', '-', 'E', 'X', 'E', 'C' };
        end_thread(t, EXIT_PANIC, 3, what, 9);
        return 0;
    }
    if (!t->whole) { /* in a call: see "entered" */
        memcpy(c->r, t->kept, sizeof t->kept);
        c->r[15] = c->r[14];
        c->cpsr = c->r[14] & 1 ? 0x30 : 0x10;
        c->r[15] &= ~1u;
        t->whole = 1;
    }
    /* Requiem of Hell ends its sound so, whose thread only waits for sound */
    if (t->waits) {
        t->run->waited = t->waits;
        if (t->waits == t) {
            t->requests++;
        } else {
            t->waits->count++;
        }
        make_ready(t);
    }
    t->run->before = *c;
    c->r[0] = type;
    c->r[1] = t->handler;
    c->r[13] = (c->r[13] - 64) & ~7u;
    c->r[15] = (u32)raised;
    c->cpsr = 0x10;
    return 0;
}

static int thread_request(u32 number, struct object *t, u32 *a);
static int keep(u32 owner, u32 size);

/* The requests to Symbian's kernel server; a: their arguments */
static int request(u32 number, u32 *a)
{
    struct object *o, *t;
    int i;

    switch (number & ~ON_THREAD) {
    case 0x00:
        return new_chunk(a, 0, number);
    case 0x01:
        return new_chunk(a, (u32 *)a[1], number);
    case 0x02:
    case 0x18:
    case 0x1a:
        i = (number & 0xff) == 0x02 ? CHUNK : (number & 0xff) == 0x18 ? MUTEX
                                                                      : SEMAPHORE;
        o = named(i, (u32 *)a[1]);
        return o ? give(o, (u32 *)a[0], number) : E_NOT_FOUND;
    case 0x29: /* a thread, by its full name, or by its own for one of the same program */
        for (o = objects; o < objects + used; o++) {
            for (i = o->type == THREAD ? 1 : -1; i >= (o->process != current->process); i--) {
                u16 full[2 * NAME];
                int n = name_of(o, i, full);
                if (n == length_of((u32 *)a[1]) && !memcmp(full, text_of((u32 *)a[1]), (u32)n * 2)) {
                    return give(o, (u32 *)a[0], number);
                }
            }
        }
        return E_NOT_FOUND;
    case 0x03:
        o = object(a[0], CHUNK);
        return o ? adjust(o, a[1]) : E_BAD_HANDLE;
    case 0x37:
        return keep(a[0], a[1]);
    case 0x4a: /* another language: only the one of locale.h is there */
        return 0;
    case 0x36: /* tells of changes in the system, which never happen here */
        o = new_object(NOTIFIER, 0);
        return o ? give(o, (u32 *)a[0], number) : E_NO_MEMORY;
    case 0x44:
        o = new_object(UNDERTAKER, 0);
        return o ? give(o, (u32 *)a[0], number) : E_NO_MEMORY;
    case 0x45: /* it gets a handle for the thread, too */
    case 0x46:
        o = object(a[0], UNDERTAKER);
        if (!o) {
            return E_BAD_HANDLE;
        }
        if ((number & 0xff) == 0x46) {
            if (o->run->logon[0].status) {
                u32 *status = o->run->logon[0].status;
                o->run->logon[0].status = 0;
                done(o->run->logon[0].thread, status, (u32)E_CANCEL);
            }
            return 0;
        }
        o->run->logon[0].status = (u32 *)a[1];
        o->run->logon[0].thread = current;
        o->base = a[2];
        return 0;
    case 0x0e: /* what one of the TFind... found */
        i = (int)(a[1] & 0xffff) - 1;
        return i >= 0 && i < used && objects[i].type != FREE ? give(&objects[i], (u32 *)a[0], number) : E_NOT_FOUND;
    case 0x0f: /* duplicate; another process's thread is not there */
        o = object(a[2], 0);
        return o ? give(o, (u32 *)a[0], number) : E_BAD_HANDLE;
    case 0x10:
        return close_handle(a[0]);
    case 0x04: /* User::CompressAllHeaps: they give back what they do not use anyway */
    case 0x05: /* load a driver, or free it: what it does is in here */
    case 0x06:
    case 0x08:
        return 0;
    case 0x07: /* RDevice::Open() */
        if (!is_name((u32 *)a[1], "PLD01")) {
            say("no device ");
            text16(text_of((u32 *)a[1]), length_of((u32 *)a[1]));
            return E_NOT_FOUND;
        }
        o = new_object(CHANNEL, 0);
        if (o) {
            o->is_clock = 1;
        }
        return o ? give(o, (u32 *)a[0], number) : E_NO_MEMORY;
    case 0x0a: /* a connection to one: the screen's or the card's */
        i = is_name((u32 *)a[1], "MMCIF");
        if (!i && !is_name((u32 *)a[1], "LCD")) {
            say("no driver ");
            text16(text_of((u32 *)a[1]), length_of((u32 *)a[1]));
            return E_NOT_FOUND;
        }
        o = new_object(CHANNEL, 0);
        if (o) {
            o->is_card = i;
        }
        return o ? give(o, (u32 *)a[0], number) : E_NO_MEMORY;
    case 0x15: /* a server */
        o = new_object(SERVER, (u32 *)a[1]);
        if (!o) {
            return E_NO_MEMORY;
        }
        i = give(o, (u32 *)a[0], number);
        server_is_there();
        return i;
    case 0x1f: /* a process, by its number */
        o = a[1] && a[1] <= OBJECTS ? &objects[a[1] - 1] : 0;
        return o && o->type == PROCESS ? give(o, (u32 *)a[0], number) : E_NOT_FOUND;
    case 0x1e: /* or its name */
        o = named(PROCESS, (u32 *)a[1]);
        return o ? give(o, (u32 *)a[0], number) : E_NOT_FOUND;
    case 0x20:
        o = object(a[0], PROCESS);
        if (o) {
            set_name(o, (u32 *)a[1]);
        }
        return o ? 0 : E_BAD_HANDLE;
    case 0x21:
    case 0x22:
    case 0x23:
    case 0x25:
    case 0x26: /* these are the same as for its first thread */
        o = object(a[0], PROCESS);
        return o ? thread_request((number & 0xff) + (number < 0x24 ? 0xc : 0xb), o->owner, a) : E_BAD_HANDLE;
    case 0x16:
        return connect(a, number);
    case 0x53: /* all threads may use a session here */
        return 0;
    case 0x54:
        i = (int)(a[1] & 0x7fff) - 1;
        if (!object(a[1], SESSION)) {
            return E_BAD_HANDLE;
        }
        handles[i].thread = 0;
        return 0;
    case 0x17:
    case 0x19:
        i = (number & 0xff) == 0x17 ? MUTEX : SEMAPHORE;
        if (a[2] && named(i, (u32 *)a[2])) {
            return E_ALREADY_EXISTS;
        }
        o = new_object(i, (u32 *)a[2]);
        if (o) {
            o->count = i == MUTEX ? 1 : (int)a[3];
        }
        return give(o, (u32 *)a[0], number);
    case 0x1b:
        return give(new_object(TIMER, 0), (u32 *)a[0], number);
    case 0x27:
        return new_thread(a, number);
    case 0x2a:
        for (o = objects; o < objects + OBJECTS; o++) {
            if (o->type == THREAD && (u32)(o - objects) + 1 == a[1]) {
                return give(o, (u32 *)a[0], number);
            }
        }
        return E_NOT_FOUND;
    case 0x2b:
        t = object(a[1], THREAD);
        return t ? give(t->process, (u32 *)a[0], number) : E_BAD_HANDLE;
    case 0x3f: /* RDebug::Open */
        return 0;
    case 0x32: /* RThread::Heap */
        t = object(a[0], THREAD);
        if (!t) {
            return E_BAD_HANDLE;
        }
        *(u32 *)a[1] = t->heap;
        return 0;
    case 0x34:
    case 0x35:
        for (i = 0; i < TLS && current->run->tls[i].library != a[0]; i++) {
        }
        for (; i == TLS && number == 0x34;) {
            for (i = 0; i < TLS && current->run->tls[i].library; i++) {
            }
            break;
        }
        if (i < TLS) {
            current->run->tls[i].library = number == 0x34 ? a[0] : 0;
            current->run->tls[i].value = a[1];
        }
        return i < TLS || number == 0x35 ? 0 : E_NO_MEMORY;
    }
    if (number < 0x28 || number > 0x31) {
        say("request %x is missing: %x %x %x %x\n", number, a[0], a[1], a[2], a[3]);
        return E_NOT_SUPPORTED;
    }

    /* The rest is for a thread */
    t = object(a[0], THREAD);
    return t ? thread_request(number, t, a) : E_BAD_HANDLE;
}

static int thread_request(u32 number, struct object *t, u32 *a)
{
    static const u16 views[] = { 'V', 'i', 'e', 'w', 'S', 'r', 'v' };
    int i;

    switch (number) {
    case 0x28:
        t->parameter = a[1];
        return 0;
    case 0x2c:
        set_name(t, (u32 *)a[1]);
        return 0;
    case 0x2d:
        kill_thread(t, EXIT_KILL, (int)a[1]);
        return 0;
    case 0x2e:
        kill_thread(t, EXIT_TERMINATE, (int)a[1]);
        return 0;
    case 0x2f:
        /* The view server ends a program that does not answer within 10 seconds. X-Men
         * Legends shows its logos for almost as long, and may be slower here. */
        if (t == main_thread && a[1] == 11 && length_of((u32 *)a[2]) == 7 && same(text_of((u32 *)a[2]), views, 7)) {
            say("the game is too busy for the view server\n");
            return 0;
        }
        end_thread(t, EXIT_PANIC, (int)a[1], text_of((u32 *)a[2]), length_of((u32 *)a[2]));
        return 0;
    case 0x30:
        if (t->exit != EXIT_PENDING) { /* on Symbian this one never comes */
            done(current, (u32 *)a[1], (u32)t->reason);
            return 0;
        }
        for (i = 0; i < 8; i++) {
            if (!t->run->logon[i].status) {
                t->run->logon[i].status = (u32 *)a[1];
                t->run->logon[i].thread = current;
                return 0;
            }
        }
        return E_NO_MEMORY;
    case 0x31:
        for (i = 0; i < 8; i++) {
            if (t->run->logon[i].status == (u32 *)a[1] && t->run->logon[i].thread == current) {
                t->run->logon[i].status = 0;
                done(current, (u32 *)a[1], 0);
                return 0;
            }
        }
        return E_NOT_FOUND;
    }
    return E_NOT_SUPPORTED;
}

/* What a library keeps in the kernel, under a number of its own: HAL the settings
 * of the light and the like */
static struct
{
    u32 owner, size;
    u8 data[256];
} kept[4];

static int keep(u32 owner, u32 size)
{
    int i;
    for (i = 0; i < 4; i++) {
        if (!kept[i].owner && size <= sizeof kept[i].data) {
            kept[i].owner = owner;
            kept[i].size = size;
            return 0;
        }
    }
    return E_NO_MEMORY;
}

static u32 what_is_kept(u32 *r, u32 swi)
{
    u32 *d = (u32 *)r[swi == 0x80007e ? 3 : 2], n;
    int i;

    for (i = 0; i < 4 && kept[i].owner != r[0]; i++) {
    }
    if (swi == 0x80007d) {
        return i < 4 ? kept[i].size : 0;
    }
    n = swi == 0x80007e ? r[2] : (u32)length_of(d);
    if (i == 4 || r[1] > kept[i].size || n > kept[i].size - r[1]) {
        return (u32)E_ARGUMENT;
    }
    if (swi == 0x80007e) {
        memcpy(text_of(d), kept[i].data + r[1], n);
        set_length(d, (int)n);
    } else {
        memcpy(kept[i].data + r[1], text_of(d), n);
    }
    return 0;
}

/* Where a text or, for LocateF, a character is in another one, capitals or not */
static u32 find_folded(u32 *in, const void *what, int n, int wide)
{
    const u8 *s = text_of(in), *w = what;
    int i, k, length = length_of(in);

    for (i = 0; i + n <= length; i++) {
        for (k = 0; k < n; k++) {
            u32 a = wide ? ((const u16 *)s)[i + k] : s[i + k], b = wide ? ((const u16 *)w)[k] : w[k];
            if (upper(a) != upper(b)) {
                break;
            }
        }
        if (k == n) {
            return (u32)i;
        }
    }
    return (u32)E_NOT_FOUND;
}

#define KERNEL_KEEPS 160 /* KB: 128 that it does not give away, and for page tables */
/* So much more than there is a program is told of when it asks. The Elder Scrolls
 * Travels ends by itself with 6568 KB and goes on with 7032, where a phone had 5532;
 * 3 MB of those are still free in its intro [DEV]. What is not there it does
 * not get: memory_there says no. */
#define SPARE_TOLD 0x180000
/* The memory that programs can still get, in bytes: what is free, and what only
 * holds files for the next time they are read. Linux' own estimate leaves half of
 * these files out. Some stays with the kernel. */
static u32 memory_free(u32 most)
{
    static const char *const what[] = { "MemFree:", "Active(file):", "Inactive(file):" };
    char text[768], *p;
    u32 n = 0, i;
    int fd = open("/proc/meminfo", O_RDONLY), length = 0;

    if (fd >= 0) {
        length = (int)read(fd, text, sizeof text - 1);
        close(fd);
    }
    text[length > 0 ? length : 0] = 0;
    for (i = 0; i < 3; i++) {
        p = strstr(text, what[i]);
        n += p ? (u32)strtoul(p + strlen(what[i]), 0, 10) : 0;
    }
    n = n > KERNEL_KEEPS ? n - KERNEL_KEEPS : 0;
    return n < most >> 10 ? n << 10 : most;
}

/* What the kernel does for a call. Returns the new r0. */
static u32 call(u32 *r, u32 swi)
{
    static const u8 types[0x100] = {
        [0x01] = CHUNK, [0x02] = CHUNK, [0x03] = CHUNK, [0xb0] = CHUNK, [0xb1] = CHUNK, [0x1b] = PROCESS, [0x20] = PROCESS, [0x21] = PROCESS, [0x23] = PROCESS, [0x25] = PROCESS, [0x18] = MUTEX, [0x19] = MUTEX, [0x1a] = MUTEX, [0x29] = SEMAPHORE, [0x2a] = SEMAPHORE, [0x2b] = SEMAPHORE, [0x32] = THREAD, [0x34] = THREAD, [0x35] = THREAD, [0x36] = THREAD, [0x3c] = THREAD, [0x3d] = THREAD, [0x3e] = THREAD, [0x47] = TIMER
    };
    u32 old, n = swi & 0xff;
    struct object *o = 0;
    int i;

    calls[n]++;
    if (types[n]) {
        o = object(r[0], types[n]);
        if (!o) {
            say("kernel call %x with handle %x, from %x\n", swi, r[0], r[14]);
            panic("KERN-EXEC", 0);
            return 0;
        }
    }
    switch (swi) {
    case 0x01:
    case 0xb0:
        return n == 1 ? o->base : 0;
    case 0x02:
    case 0xb1:
        return o->size;
    case 0x03:
        return o->max;
    case 0x18:
    case 0x29:
        return (u32)o->count;
    case 0x19:
    case 0x2a:
        if (o->count-- <= 0) {
            wait_for(o);
        } else if (n == 0x19) {
            o->owner = current;
        }
        return 0;
    case 0x1a:
        signal_mutex(o);
        return 0;
    case 0xc0002b:
        signal_semaphore(o, 1);
        return 0;
    case 0x80002c:
        o = object(r[1], SEMAPHORE);
        if (!o) {
            panic("KERN-EXEC", 0);
            return 0;
        }
        signal_semaphore(o, (int)r[0]);
        return 0;
    case 0x1b:
    case 0x32:
        return (u32)(o - objects) + 1;
    case 0x20:
        return (u32)o->owner->exit;
    case 0x21:
        return (u32)o->owner->reason;
    case 0xc00022:
        o = object(r[1], PROCESS);
        if (o) {
            write16((u32 *)r[0], o->owner->run->category, o->owner->category_length);
        }
        return 0;
    case 0x23:
        return 350; /* foreground */
    case 0x38:
        return 350; /* the same for a thread's */
    case 0x80004b:
        *(u32 *)r[0] = PENDING;
        return 0;
    case 0x80004c:
    case 0x800013:
    case 0x800014:
    case 0x8000c2: /* how long nobody has pressed a key */
    case 0x8000cb: /* when to warn of too little memory */
    case 0x25:     /* none of the special kinds */
    case 0x3a:
    case 0x71: /* the time until the phone locks its keys */
    case 0x8b: /* no debugger */
    case 0x8c:
    case 0x93:
    case 0xbd:
    case 0xc00069: /* the country's ways stay as the phone has them */
    case 0xc0006a:
    case 0xc00089: /* a beep */
    case 0x8000ae:
    case 0xc00039:
    case 0xc0003b:
    case 0xc00024:
    case 0xc00026:
    case 0xc00027:
        return 0;
    case 0xc0001d:
        o = object(r[0], PROCESS);
        if (!o) {
            panic("KERN-EXEC", 0);
            return 0;
        }
        o = o->owner;
        if (o->suspended == 1) {
            o->suspended = 0;
            o->turn = ++turns;
            changed = 1;
        }
        return 0;
    case 0xc00034:
        if (o->suspended && !--o->suspended) {
            o->turn = ++turns;
            changed = 1;
        }
        return 0;
    case 0xc00035:
        o->suspended++;
        changed = 1;
        return 0;
    case 0x36:
        return (u32)relative(o->priority);
    case 0xc00037:
        o = object(r[1], THREAD);
        if (o) {
            o->priority = absolute((int)r[0]);
            o->turn = ++turns;
            changed = 1;
        }
        return 0;
    case 0x3c:
        return (u32)o->requests;
    case 0x3d:
        return (u32)o->exit;
    case 0x3e:
        return (u32)o->reason;
    case 0xc0003f:
        o = object(r[1], THREAD);
        if (o) {
            write16((u32 *)r[0], o->run->category, o->category_length);
        }
        return 0;
    case 0xc00046:
        o = object(r[2], THREAD);
        old = *(u32 *)r[0];
        *(u32 *)r[0] = 0;
        if (o && old) {
            done(o, (u32 *)old, r[1]);
        }
        return 0;
    case 0xc00047:
        stop_timer(&o->timer, E_CANCEL);
        return 0;
    case 0xc000c1: /* when nobody has pressed a key for some time: never, as c2 says */
        o = object(r[2], TIMER);
        if (o) {
            start_timer(&o->timer, now() + 86400000000ull, (u32 *)r[0]);
        }
        return 0;
    case 0xc00048:
    case 0xc00049:
    case 0xc0004a:
        o = object(r[2], TIMER);
        if (!o) {
            panic("KERN-EXEC", 0);
            return 0;
        }
        if (swi == 0xc00048) {
            r[1] = fair(&o->timer, r[1], (u32 *)r[13]);
            start_timer(&o->timer, after(r[1]), (u32 *)r[0]);
            soon(&o->timer, r[1]);
        } else if (swi == 0xc0004a) { /* at a twelfth of each second */
            struct timeval time;
            u32 part, wanted = r[1] % 12 * 83333;
            gettimeofday(&time, 0);
            part = (u32)time.tv_usec;
            start_timer(&o->timer, now() + (wanted > part ? 0 : 1000000) + wanted - part, (u32 *)r[0]);
        } else {
            u64 at, time = utc();
            memcpy(&at, (void *)r[1], 8);
            if (at <= time) {
                done(current, (u32 *)r[0], (u32)E_UNDERFLOW);
            } else {
                start_timer(&o->timer, now() + (at - time), (u32 *)r[0]);
            }
        }
        return 0;
    case 0x4d: /* wait for any request */
        if (--current->requests < 0) {
            wait_for(current);
        }
        return 0;
    case 0xc0004e:
        requested(current, (int)r[0]);
        return 0;
    case 0x4f:
    case 0x50:
        return upper(r[0]); /* fold, collate */
    case 0x51:
        return r[0] >= 'A' && r[0] <= 'Z' ? r[0] + 32 : r[0];
    case 0x52:
        return upper(r[0]);
    case 0x53:
        return category(r[0]);
    case 0x800056:
    case 0x800057:
        return find_folded((u32 *)r[0], (void *)r[1], (int)r[2], swi == 0x800057);
    case 0x800058:
    case 0x800059:
        return find_folded((u32 *)r[0], &r[1], 1, swi == 0x800059);
    case 0x800054:
    case 0x800055:
    { /* does the text match, with * and ?; from where */
        static u16 wide[2][1024];
        const u16 *w = text_of((u32 *)r[1]), *s = text_of((u32 *)r[0]);
        int k = length_of((u32 *)r[1]), length = length_of((u32 *)r[0]);
        if (swi == 0x800054) { /* the same with 8 bits */
            const u8 *w8 = (const u8 *)w, *s8 = (const u8 *)s;
            k = k > 1024 ? 1024 : k;
            length = length > 1024 ? 1024 : length;
            for (i = 0; i < k; i++) {
                wide[0][i] = w8[i];
            }
            for (i = 0; i < length; i++) {
                wide[1][i] = s8[i];
            }
            w = wide[0];
            s = wide[1];
            i = 0;
        }
        for (i = 0; k && *w == '*'; w++, k--) {
            i = 1;
        }
        if (!i || !k) {
            return match(w, k, s, length, (int)r[2]) || (i && !k) ? 0 : (u32)E_NOT_FOUND;
        }
        for (i = 0; i <= length; i++) {
            if (match(w, k, s + i, length - i, (int)r[2])) {
                return (u32)i;
            }
        }
        return (u32)E_NOT_FOUND;
    }
    case 0x80005a:
    case 0x80005b:
        o = object(r[1], 0);
        if (o) {
            u16 name[2 * NAME];
            i = name_of(o, n == 0x5b, name);
            write16((u32 *)r[0], name, i);
        }
        return 0;
    case 0xc0005e:
        start_timer(&current->timer, after(r[0]), (u32 *)r[1]);
        soon(&current->timer, r[0]);
        return 0;
    case 0x6c:
        return current->heap;
    case 0xc0006d:
        old = current->heap;
        current->heap = r[0];
        return old;
    case 0xc0005f:
    { /* until a time */
        u64 t, is = utc();
        memcpy(&t, (void *)r[0], 8);
        start_timer(&current->timer, after(t > is ? (t - is > 0x7fffffff ? 0x7fffffff : (u32)(t - is)) : 0), (u32 *)r[1]);
        return 0;
    }
    case 0xc0006f: /* User::SetHomeTime */
    {
        u64 t;
        memcpy(&t, (void *)r[0], 8);
        clock_added += t - utc();
        return 0;
    }
    case 0xbe: /* Math::Random */
        my_syscall3(__NR_getrandom, &old, 4, 4 /* GRND_INSECURE: never wait */);
        return old;
    case 0x8000cc: /* the program wrote code there */
        my_syscall3(__ARM_NR_cacheflush, r[0], r[1], 0);
        return 0;
    case 0x80007d:
    case 0x80007e:
    case 0x80007f:
        return what_is_kept(r, swi);
    case 0x80006e: /* the time, and how far the zone is from UTC, which the clock has already */
        old = r[1];
        {
            u64 t = utc();
            memcpy((void *)r[0], &t, 8);
            *(u32 *)old = 0;
        }
        return 0;
    case 0x70:
        catch_up();
        return ticks();
    case 0x72: /* TRAP, and its end or a leave */
        /* Ghost Recon unpacks its files into as much room as an unset variable
         * says, and what stands there is this link. */
        ((u32 *)r[0])[0x40 / 4] = current->trap;
        ((u32 *)r[0])[0x48 / 4] = current->trap_handler;
        current->trap = r[0];
        return 0;
    case 0x73:
        old = current->trap;
        if (old) {
            current->trap = ((u32 *)old)[0x40 / 4];
        }
        return old;
    case 0x74:
        return current->scheduler;
    case 0x75:
        current->scheduler = r[0];
        return 0;
    case 0x80:
        for (i = 0; i < TLS; i++) {
            if (current->run->tls[i].library == r[0]) {
                return current->run->tls[i].value;
            }
        }
        return 0;
    case 0x81:
        return current->trap_handler;
    case 0x82:
        old = current->trap_handler;
        current->trap_handler = r[0];
        return old;
    case 0x8000c9: /* the light stays on */
        return 0;
    case 0x8000b7: /* the state of a driver that may be on a card */
        return 0;
    case 0x800007: /* RDevice::GetCaps() */
        o = object(r[1], CHANNEL);
        if (o && o->is_clock) {
            clock_driver((u32 *)r[0]);
        }
        return 0;
    case 0xc0000e: /* RBusLogicalChannel::DoControl() */
        o = object(r[3], CHANNEL);
        if (o && o->is_card) {
            return (u32)card_driver(o, r[0], (u32 *)r[1]);
        }
        return (u32)screen_driver(r[0], (u32 *)r[1]);
    case 0x80007c:
    { /* where the screen is */
        u32 d[] = { 0, 0, 1, screen(), WIDTH, HEIGHT };
        memcpy(text_of((u32 *)r[0]), d, sizeof d);
        set_length((u32 *)r[0], sizeof d);
        return 0;
    }
    case 0x800083:   /* UserHal, by number */
        if (!r[0]) { /* the machine: version, input, light, screen, processor, colours */
            static const u32 machine[] = { 0x10, 0, 1, 1, WIDTH, HEIGHT, 0, 0, TWIPS_X, TWIPS_Y, 0, 0, 0, 0, 0, 0, 0, 104000, 0, 4096 };
            memcpy(text_of((u32 *)r[1]), machine, sizeof machine);
            set_length((u32 *)r[1], sizeof machine);
        } else if (r[0] == 1) { /* memory: RAM, ROM, free */
            u32 memory[] = { 0x1000000, 0x11c0000, 0, 0, 0, 1 };
            memory[2] = memory[3] = memory_free(memory[0] - SPARE_TOLD) + SPARE_TOLD;
            memcpy(text_of((u32 *)r[1]), memory, sizeof memory);
            set_length((u32 *)r[1], sizeof memory);
        } else if (r[0] == 8 || r[0] == 10) { /* the size of a page, the length of a tick */
            *(u32 *)r[1] = r[0] == 8 ? 4096 : 15625;
        } else {
            say("UserHal %u is missing\n", r[0]);
            return (u32)E_NOT_SUPPORTED;
        }
        return 0;
    case 0x800010: /* a library's function */
        o = object(r[1], LIBRARY);
        i = (int)r[0];
        return o && i > 0 && i <= (int)((u32 *)o->base)[15] ? imported(o->base, (u32)i, 0) : 0;
    case 0x800011:
        o = object(r[0], LIBRARY);
        return o ? ((u32 *)o->base)[4] : 0;
    case 0x800015: /* what to call in a library that is new */
        o = object(r[0], LIBRARY);
        *(u32 *)r[1] = o && is_new(o->base) ? (u32)start_codes(o->base, *(u32 **)r[2], (int)*(u32 *)r[1]) : 0;
        return 0;
    case 0x800016: /* the file's name */
        o = object(r[1], LIBRARY);
        if (o && name_of_library(((u32 *)o->base)[5], (u32 *)r[0]) == 0 && length_of((u32 *)r[0]) > 2) {
            return 0;
        }
        if (o) {
            write16((u32 *)r[0], o->name, o->length);
        }
        return 0;
    case 0x99: /* a profiler, which phones do not have */
    case 0x9a:
        return 0;
    case 0x80009b: /* whether a password is asked for when it is switched on */
        return 0;
    case 0x8000aa: /* a process's UIDs */
    case 0x8000af:
        o = object(r[1], PROCESS);
        if (o && swi == 0x8000aa) {
            memcpy((void *)r[0], o->program->uids, 12);
        } else if (o) {
            memcpy(o->program->uids, (void *)r[0], 12);
        }
        return 0;
    case 0x8000a9: /* its UIDs */
        o = object(r[1], LIBRARY);
        if (o) {
            memcpy((void *)r[0], (void *)o->base, 12);
        }
        return 0;
    case 0x8000c0: /* the command line */
        o = object(r[0], PROCESS);
        return o ? (u32)o->program->command_length : 0;
    case 0x80001f:
        o = object(r[1], PROCESS);
        if (o) {
            write16((u32 *)r[0], o->program->command, o->program->command_length);
        }
        return 0;
    case 0xc000fe: /* not Symbian's: for sound.h and socket.h */
        o = r[0] >= 6 ? 0 : r[0] ? &objects[r[1]]
                                 : new_object(TIMER, 0); /* r[1] is 0 if it is not used */
        switch (r[0]) {
        case 0:
            o->refs = 1;
            return (u32)(o - objects);
        case 1:
            if (r[2]) {
                start_timer(&o->timer, now() + r[2], (u32 *)r[3]);
            } else { /* at once: a game that has a moment for its sound writes all it may */
                done(current, (u32 *)r[3], 0);
            }
            return 0;
        case 2:
            stop_timer(&o->timer, E_CANCEL);
            return 0;
        case 3:
            let_go(o);
            return 0;
        case 5:
            return play((struct stream *)r[2], (u32 *)r[3]);
        case 6:
            return link_call(r[1], (u32 *)r[2]);
        case 7:
            return net_call(r[1], (u32 *)r[2]);
        case 8:
            vibrate((int)r[1]);
            return 0;
        }
        return (u32)now();
    case 0x80005c: /* how often a handle is open; more than once: a library is there already */
        o = object(r[1], LIBRARY);
        ((u32 *)r[0])[0] = ((u32 *)r[0])[1] = o && is_new(o->base) ? 1 : 2;
        ((u32 *)r[0])[2] = ((u32 *)r[0])[3] = 1;
        return 0;
    case 0x8000bb: /* the file of the library with this address in it */
        return (u32)name_of_library(r[0], (u32 *)r[1]);
    case 0x80001e: /* the program's file */
        o = object(r[1], PROCESS);
        if (o) {
            write16((u32 *)r[0], o->program->file, o->program->length);
        }
        return 0;
    case 0x800000: /* TFindChunk and its like: the next one whose name matches */
    case 0x80000f:
    case 0x800017:
    case 0x80001c:
    case 0x800028:
    case 0x80002d:
    case 0x800033:
    {
        u32 *place = (u32 *)r[1], *wild = (u32 *)r[2];
        int type = swi == 0x800000 ? CHUNK : swi == 0x80000f ? LIBRARY
                                         : swi == 0x800017   ? MUTEX
                                         : swi == 0x80001c   ? PROCESS
                                         : swi == 0x800028   ? SEMAPHORE
                                         : swi == 0x80002d   ? SERVER
                                                             : THREAD;
        for (i = (int)*place & 0xffff; i < used; i++) {
            u16 name[2 * NAME];
            o = &objects[i];
            if (o->type == type) {
                int length = name_of(o, type != SERVER, name);
                if (match(text_of(wild), length_of(wild), name, length, 1)) {
                    *place = (u32)i + 1;
                    write16((u32 *)r[0], name, length);
                    return 0;
                }
            }
        }
        if (type != SERVER) {
            return (u32)E_NOT_FOUND;
        }
        /* The server for serial ports is not there, but a program that does not
         * find it starts it, and the C library ends if that fails. The one for
         * Bluetooth starts with the first session: see phone_servers. */
        static const u16 ports[] = { 'C', 'o', 'm', 'm', 'S', 'e', 'r', 'v', 'e', 'r' };
        static const u16 bluetooth[] = { 'B', 'T', 'S', 'e', 'r', 'v', 'e', 'r' };
        for (i = 0; i < 2 && *place <= (u32)used; i++) {
            const u16 *name = i ? bluetooth : ports;
            int length = i ? 8 : 10;
            if (match(text_of(wild), length_of(wild), name, length, 1)) {
                *place = (u32)used + 1;
                write16((u32 *)r[0], name, length);
                return 0;
            }
        }
        say("no server found for ");
        text16(text_of(wild), length_of(wild));
        return (u32)E_NOT_FOUND;
    }
    case 0xc0002e: /* the server's next message */
        o = object(r[0], SERVER);
        if (!o) {
            return (u32)E_BAD_HANDLE;
        }
        o->owner = current;
        o->base = r[1];
        o->size = r[2];
        deliver(o);
        return 0;
    case 0xc0002f:
        o = object(r[0], SERVER);
        if (o && o->base) {
            u32 *status = (u32 *)o->base;
            o->base = 0;
            done(o->owner, status, (u32)E_CANCEL);
        }
        return 0;
    case 0xc00030: /* what the server wants to get with each message of a session */
        if (r[0] - 1 < 64 && messages[r[0] - 1].state == 2 && messages[r[0] - 1].session) {
            messages[r[0] - 1].session->base = r[1];
        }
        return 0;
    case 0xc0006b:
        if (complete(r[0], r[1])) {
            panic("KERN-EXEC", 4); /* it has its answer already */
        }
        return 0;
    case 0x800040:
        return r[0] ? (u32)length_of((u32 *)r[0]) : (u32)E_BAD_DESCRIPTOR;
    case 0x800041:
        return r[0] ? ((u32 *)r[0])[1] : (u32)E_BAD_DESCRIPTOR;
    case 0x800042:
    case 0x800043:
    case 0x800044:
    case 0x800045:
        return (u32)copy_text(r, n >= 0x44, n & 1);
    case 0x8000ab: /* the language's order of letters: none, then euser takes its own */
        return 0;
    case 0x8000a8: /* that this chunk has a heap in it */
        return 0;
    case 0x8d:
        old = *(u32 *)r[0];
        *(u32 *)r[0] = old + 1;
        return old;
    case 0x8e:
        old = *(u32 *)r[0];
        *(u32 *)r[0] = old - 1;
        return old;
    case 0xbc:             /* is it in the ROM? */
        return ROM_HEADER; /* its size is at +0x90 */
    case 0xc00077:         /* the window server gets the keys, and is told when the screen goes on */
        open_keys();
        return 0;
    case 0xc00078:
    case 0xc00087:
    case 0xc000ad:
    case 0x86:
        return 0;
    case 0xc00079: /* its next key */
        raw.thread = current;
        raw.buffer = (u32 *)r[0];
        raw.status = (u32 *)r[1];
        *raw.status = PENDING;
        read_keys();
        give_raw_event();
        return 0;
    case 0xc0007b: /* UserSvr::AddEvent: the program is the keyboard */
        if (raw.last - raw.first == 32) {
            return (u32)E_OVERFLOW;
        }
        memcpy(&raw.event[raw.last++ % 32], (void *)r[0], sizeof raw.event[0]);
        give_raw_event();
        return 0;
    case 0xc0007a:
        if (raw.status) {
            u32 *status = raw.status;
            raw.status = 0;
            done(raw.thread, status, (u32)E_CANCEL);
        }
        return 0;
    case 0x800060:
    case 0x800061:
    case 0x800062:
    case 0x800063:
    case 0x800064:
    case 0x800065:
    case 0x800066:
    case 0x800067:
    case 0x800068:
    case 0x8000c5:
    case 0x8000c6:
    case 0x8000c7:
        return locale_call(swi, r);
    case 0xc000bf: /* a message to a server */
    case 0xc00031:
        o = object(r[0], SESSION);
        if (!o) {
            return (u32)E_BAD_HANDLE;
        }
        if (o->owner) {
            return (u32)send(o->owner, o, r[1], (u32 *)r[2], (u32 *)r[3]);
        }
        i = o->count == 0   ? file_server(o, r[1], (u32 *)r[2])
            : o->count == 1 ? window_server(o, r[1], (u32 *)r[2])
            : o->count == 2 ? loader(r[1], (u32 *)r[2])
                            : phone_server(r[1], (u32 *)r[2], (u32 *)r[3]);
        if (i == NOT_YET && o->count == 3) {
            return 0;
        }
        done(current, (u32 *)r[3], (u32)i);
        return 0;
    case 0xc0009f: /* RThread::SetExceptionHandler */
        o = object(r[2], THREAD);
        if (!o) {
            return (u32)E_BAD_HANDLE;
        }
        o->handler = r[0];
        o->handles = r[1];
        return 0;
    case 0xc000a1:
    case 0x8000a2: /* RThread::IsExceptionHandled */
        o = object(r[1], THREAD);
        if (!o) {
            return swi == 0xc000a1 ? (u32)E_BAD_HANDLE : 0;
        }
        return swi == 0xc000a1 ? raise_in(o, r[0]) : (u32)is_handled(o, r[0]);
    case 0x80009e: /* RThread::ExceptionHandler */
        o = object(r[0], THREAD);
        return o ? o->handler : 0;
    case 0xc000ff: /* not Symbian's: the handler of raise_in() has returned */
        current->run->context = current->run->before;
        current->whole = 1;
        o = current->run->waited;
        current->run->waited = 0;
        if (o && (o == current ? current->requests-- : o->count--) <= 0) {
            wait_for(o);
        } else if (o && o->type == MUTEX) {
            o->owner = current;
        }
        return 0;
    case 0xc000a0:
        o = object(r[2], THREAD);
        if (o) {
            o->handles = (o->handles & ~r[0]) | r[1];
        }
        return 0;
    case 0xc00097: /* RDebug: which of its functions, and a thread's number */
        switch (*(u32 *)r[0]) {
        case 8: /* read memory: address, to, length */
            set_length((u32 *)r[2], (int)r[3]);
            memcpy(text_of((u32 *)r[2]), (void *)r[1], r[3]);
            break;
        case 9: /* Write memory: address, from, length. Games write the parts of
                 * their code with it that they have decrypted. */
            memcpy((void *)r[1], text_of((u32 *)r[2]), r[3]);
            my_syscall3(__ARM_NR_cacheflush, r[1], r[1] + r[3], 0);
            break;
        case 14: /* print */
            text16(text_of((u32 *)r[1]), length_of((u32 *)r[1]));
        }
        return 0;
    case 0xc00076:
        old = r[2]; /* the thread may end, and its stack with it */
        request_status = (u32 *)old;
        asked.thread = current; /* it may be another one's turn afterwards */
        asked.number = r[0];
        i = asked.error = request(r[0], (u32 *)r[1]);
        done(current, (u32 *)old, (u32)i);
        return 0;
    }
    say("kernel call %06x is missing: %x %x %x %x\n", swi, r[0], r[1], r[2], r[3]);
    ended(-2);
    return 0;
}

/* --- Switching --- */

static int others; /* as of the last best(): do threads wait that may have a turn beside the one that runs */
static struct object *best(void)
{
    struct object *t = 0;
    int i, first_rank = -1, second = -1, below = 0;
    for (i = 0; i < OBJECTS / 4 && running[i].of; i++) { /* the threads, and some that were */
        struct object *q = running[i].of;
        int is;
        if (!q->ready || q->run != &running[i] || q->type != THREAD || q->suspended || q->exit != EXIT_PENDING) {
            continue;
        }
        is = rank(q);
        below += q->priority == NORMAL - 10;
        if (!t || is > first_rank || (is == first_rank && q->turn < t->turn)) {
            second = first_rank;
            first_rank = is;
            t = q;
        } else if (is > second) {
            second = is;
        }
    }
    others = t && (second == first_rank || (t->priority == NORMAL && below));
    return t;
}

/* Chooses the thread to run, and waits until there is one */
static void next(void)
{
    struct object *t;
    changed = 0;
    while ((t = best()) == 0) {
        u64 at = timers(), time, early;

        link_look();
        if (best()) {
            continue;
        }
        early = end_early();
        if (best()) {
            continue;
        }
        if (early && early < at) {
            at = early;
        }
        if (link_waits() && (!at || at > now() + LINK_TIME)) {
            at = now() + LINK_TIME;
        }
        if ((input.status || raw.status) && input.keys > 0 && (!at || (input.repeat && input.repeat < at))) {
            at = input.repeat ? input.repeat : now() + 1000000;
        }
        if (!at) {
            say("all threads wait for ever\n");
            ended(-1);
        }
        settle();
        time = now();
        if (at > time) {
            still_ready();
            switch_to(current);
            wait_for_keys(at - time > 1000000 ? 1000000 : (u32)(at - time));
            since = (u32)now(); /* nobody's time */
        }
    }
    if (t != current) {
        slice = SLICE;
        switch_to(t);
    }
}

static void hurry(void)
{
    int i;
    for (i = 0; i < used; i++) {
        struct object *t = &objects[i];
        if (t->type == THREAD && t->ready && !t->suspended && t->priority == NORMAL - 10 && current->priority == NORMAL) {
            t->late += 2; /* each for 10 ms */
        }
    }
}

static u64 look_at;          /* when it is looked at next; 0: nobody else wants to run */
static u32 look_rest = TICK; /* what was left of that when nobody did any more */

/* Another thread may have its turn */
static void take_turns(void)
{
    if (!look_at || look_at > now()) {
        return;
    }
    look_at = 0;
    look_rest = TICK;
    hurry();
    if (--slice <= 0) {
        slice = SLICE;
        current->turn = ++turns;
    }
    changed = 1;
}

/* A thread goes on: until then */
static void set_alarms(void)
{
    u64 at = timers_next;
    if (others && !look_at) {
        look_at = now() + look_rest;
    } else if (!others && look_at) {
        u64 time = now();
        look_rest = look_at > time ? (u32)(look_at - time) : 1;
        look_at = 0;
    }
    if (look_at && (!at || look_at < at) && (!alarm_at || alarm_at > look_at + 16000)) {
        at = look_at; /* a signal soon after serves as well */
    }
    set_alarm(at);
}

/* Goes on with a thread that was interrupted, unless it was in Thumb code: an
 * LDM does not go back there. Everything is on the thread's own stack first, as it
 * may be interrupted again on the way. It is not right below what the thread has
 * there: Symbian leaves that alone, and a routine of Worms World Party keeps seven
 * registers below its stack pointer. */
#define BELOW 64 /* words */
static void go_on_whole(void)
{
    const u32 *from = current->run->context.r;
    u32 *to = (u32 *)from[13] - BELOW - 16;
    if (current->run->context.cpsr & 0x20 || (from[13] & 3) || (u32)to < current->base + 0x1000 || from[13] > current->base + current->size) {
        return;
    }
    memcpy(to, from, 13 * 4);
    to[13] = from[13];
    to[14] = from[14];
    to[15] = from[15];
    __asm__ volatile("msr cpsr_f, %1\n"
                     "str %2, [%3]\n"
                     "mov sp, %0\n"
                     ".inst 0xe89dffff" /* ldm sp, {r0-r12, sp, lr, pc} */
                     : : "r"(to), "r"(current->run->context.cpsr), "r"(0), "r"(&in_kernel) : "memory");
    __builtin_unreachable();
}

/* From "entered": regs is the caller's "kept", with r0-r12, sp and lr. Returns the
 * same of the thread that goes on. */
u32 __attribute__((used)) kernel(u32 *regs, u32 swi)
{
    static u32 calls_made, plain_calls;
    static u64 link_looked;
    struct object *t = current;
    u32 r0;
    if (swi == 0x4d && t->requests > 0 && !alarm_late) { /* nothing to wait for: by far the most frequent call */
        t->requests--;
        return (u32)regs;
    }
    t->whole = 0;
    r0 = call(regs, swi);
    if (t->exit == EXIT_PENDING) {
        regs[0] = r0;
    }
    if ((input.status || raw.status) && (keys_there || (input.repeat && !(++calls_made & 15) && now() >= input.repeat))) {
        read_keys(); /* some games never wait */
    }
    if (link_waits() && now() - link_looked > LINK_TIME) {
        link_looked = now();
        link_look();
    }
    if (display.plain && !(++plain_calls & 63)) {
        still_ready();
    }
    if (display.hidden && display.at && now() - display.looked > 100000) {
        look_at_screen(); /* some draw without a word */
    }
    if (written && now() - written > 2000000) {
        settle();
    }
    do {
        if (alarm_late) {
            alarm_late = 0;
            timers();
        }
        take_turns();
        if (changed) {
            next();
        }
    } while (alarm_late);
    set_alarms(); /* only now: while all wait none is needed */
    kept_now = current->kept;
    if (current->whole) {
        static int own;
        go_on_whole();
        own = own ? own : getpid();
        my_syscall2(__NR_kill, own, SIGUSR1); /* does not come back */
    }
    return (u32)kept_now;
}
/* A program's registers go to its thread and not on its stack: Symbian's kernel has
 * a stack of its own, and what is below the program's stays as it was. Some games
 * use variables that they never set. Only the call's number is put there for a
 * moment, farther down, as there is no register for it. */
asm(".globl entered\nentered:\n"
    " str r12,[sp,#-128]\n ldr r12,=kept_now\n ldr r12,[r12]\n stmia r12,{r0-r14}\n"
    " mov r0,r12\n ldr r1,[sp,#-128]\n str r1,[r12,#48]\n"
    " ldr r2,=in_kernel\n mov r3,#1\n str r3,[r2]\n"
    " ldr sp,=kernel_stack+16384\n bl kernel\n"
    ".globl go_on\ngo_on:\n"
    " ldr sp,[r0,#52]\n ldr r2,=in_kernel\n mov r3,#0\n str r3,[r2]\n"
    " ldmia r0,{r0-r14}\n bx lr\n.ltorg\n");
extern void entered(void), go_on(void);

struct context_arm
{
    u32 flags, link, stack[3];
    struct sigcontext_arm c;
};

#define CRASHES 0x10 /* KExceptionFault */
static void on_signal(int n, void *info, struct context_arm *u)
{
    int i;
    (void)info;
    if (n == SIGCONT) {
        goes_on = forget_keys = keys_there = clock_set = 1; /* the other program's keys came here as well */
        return;
    }
    if (n == SIGSEGV && screen_touched(u->c.fault)) {
        return;
    }
    if (n == SIGALRM) {
        alarm_at = 0;
        alarm_late = in_kernel;
    }
    if (n == SIGIO) {
        keys_there = 1;
    }
    if (n == SIGALRM || n == SIGIO) {
        struct object *t;
        if (in_kernel) {
            return;
        }
        if (keys_there && (input.status || raw.status)) {
            read_keys();
        }
        timers();
        take_turns();
        t = best();
        set_alarms();
        if (t == current) {
            return;
        }
        current->run->context = u->c;
        current->whole = 1;
        switch_to(t);
        slice = SLICE;
    } else if (n != SIGUSR1) {
        say("signal %d at %x, address %x, r0 %x lr %x\n", n, u->c.r[15], u->c.fault, u->c.r[0], u->c.r[14]);
        for (i = 0; i < used; i++) {
            const struct object *c = &objects[i];
            if (c->type == CHUNK && u->c.fault - c->base < c->max) {
                say("that is at %x of a chunk with %x of %x bytes: ", u->c.fault - c->base, c->size, c->max);
                text16(c->name, c->length);
            }
        }
        if (n == 4) {
            u32 *at = (u32 *)(u->c.r[15] & ~3u);
            say("the instruction is %x, after %x %x\n", at[0], at[-2], at[-1]);
        }
        if (current->handler && (current->handles & CRASHES) && !in_kernel) {
            /* It gets what happened (TExcType). If it returns, the thread goes on
             * where it was, and ends if that crashes again. */
            u->c.r[0] = n == 4 ? 6 : 9;
            u->c.r[14] = u->c.r[15] | (u->c.cpsr >> 5 & 1);
            u->c.r[15] = current->handler & ~1u;
            u->c.cpsr = (u->c.cpsr & ~0x20u) | (current->handler & 1) << 5;
            current->handler = 0;
            return;
        }
        panic("KERN-EXEC", 3);
        in_kernel = 1;
        next();
    }
    kept_now = current->kept;
    if (current->whole) {
        u->c = current->run->context;
        in_kernel = 0;
    } else {
        u->c.r[0] = (u32)current->kept;
        u->c.r[13] = (u32)(kernel_stack + 4096);
        u->c.r[15] = (u32)go_on;
        u->c.cpsr = 0x10;
        in_kernel = 1; /* go_on sets it to 0 */
    }
}

/* Starts the program: its main thread, with these sizes. Does not return. */
static void run(const char *name, u32 entry, u32 stack, u32 heap_min, u32 heap_max)
{
    static u32 signal_stack[4096] __attribute__((aligned(8)));
    static const u32 blocked[2] = { 0, 1u << (40 - 33) };
    static const int signals[] = { SIGALRM, SIGIO, SIGCONT, SIGUSR1, SIGSEGV, SIGBUS, SIGILL, SIGFPE };
    struct
    {
        void *at;
        int flags;
        u32 size;
    } alternate = { signal_stack, 0, sizeof signal_stack };
    struct
    {
        void (*handler)(int, void *, struct context_arm *);
        u32 flags;
        void *restorer;
        u32 mask[2];
    } action = { on_signal, 0x08000000 | 0x40000000 | 0x10000000 | 4, 0, { ~0x4c8u, ~0u } }; /* SA_ONSTACK, SA_NODEFER, SA_RESTART, SA_SIGINFO; the mask is all but for this file's own faults */
    u32 i;

    process = new_object(PROCESS, 0);
    process->refs = 1;
    process->program = programs;
    for (i = 0; name[i] && i < NAME; i++) {
        process->name[i] = (u8)name[i];
    }
    process->length = (int)i;
    current = main_thread = new_object(THREAD, 0);
    current->process = process;
    process->owner = current;
    memcpy(current->name, main_name, sizeof main_name);
    current->length = 4;
    current->refs = 1;
    current->ready = 1;
    current->exit = EXIT_PENDING;
    current->priority = NORMAL;
    current->size = (stack + 0x1fff) & ~0xfffu;
    current->function = entry;
    current->heap_min = heap_min;
    /* AppRun.exe asks for 32 MB of addresses, more than the phone has memory. Tomb
     * Raider's variables come after them, and it finds them again only below 0x2000000:
     * it keeps 24 bits of an address and may add 16 MB. */
    current->heap_max = heap_max < HEAP_MOST ? heap_max : HEAP_MOST;
    place_stack(current, area_of(process));
    begin_at(current);
    slice = SLICE;
    my_syscall2(__NR_sigaltstack, &alternate, 0);
    for (i = 0; i < sizeof signals / sizeof signals[0]; i++) {
        my_syscall4(__NR_rt_sigaction, signals[i], &action, 0, 8);
    }
    /* This kernel, made for little memory, takes and frees a page for each signal,
     * unless one waits already. So one does: nobody ever lets it in. */
    my_syscall4(__NR_rt_sigprocmask, 0, blocked, 0, 8);
    my_syscall2(__NR_kill, getpid(), 40);
    my_syscall2(__NR_kill, getpid(), SIGUSR1);
}
