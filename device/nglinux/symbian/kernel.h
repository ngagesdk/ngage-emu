/* The part of the Symbian kernel that a program's threads need: threads,
 * semaphores, mutexes, chunks, timers and requests. For epoc.c.
 *
 * All threads of the program run in one Linux thread, and this file switches
 * between them as Symbian does: the ready thread with the highest priority
 * runs, those of the same priority in turn. A thread is switched when it calls
 * the kernel, or by a signal (SIGPROF, every 10 ms of CPU time). A real Linux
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
    CHANNEL
};
#define OBJECT_HANDLE 0x7e000000u /* and an object's place: a handle for any of them */

#define NAME      80
#define OBJECTS   256
#define HANDLES   512
#define TRAPS     64
#define TLS       16
#define NORMAL    700         /* a thread's priority, see absolute() */
#define SLICE     6           /* of 10 ms: a thread's turn beside others of its priority */
#define ON_THREAD 0x40000000u /* in a request's number: the thread owns the handle */

struct object;

static u16 program[256]; /* its file's name, as Symbian would write it */
static int program_length;

struct timer
{
    u32 worked; /* how long the thread did, before. Of those that wait for the same
                 * tick, the one with the least is first: Symbian also lets a thread
                 * that waits only run in nearly every tick (waits.cpp) */
    u64 at;     /* 0: not running */
    u32 *status;
    struct object *thread;
};

struct logon
{
    u32 *status;
    struct object *thread;
};

struct object
{
    int type, refs;
    u16 name[NAME];
    int length;
    struct object *owner; /* a mutex's holder */
    int count;            /* a semaphore's or mutex's; below 0: how many wait */
    struct timer timer;
    u32 base, size, max; /* a chunk; a thread's stack */

    /* A thread: */
    int ready, suspended, priority, exit, reason;
    struct object *waits; /* for this one, or for a request if it is itself */
    u32 ran;              /* on the processor since it began to wait last, in microseconds */
    int late;             /* for how many SIGPROF it could not run, see hurry() */
    u32 turn;             /* of those with the same priority, the lowest is next */
    int requests;
    u32 sp;    /* where its registers are, if it called the kernel */
    int whole; /* or it was interrupted, and this is all of them */
    struct sigcontext_arm
    {
        u32 trap_no, error_code, oldmask, r[16], cpsr, fault;
    } context;
    u16 category[16];
    int category_length;
    u32 function, parameter, heap, heap_min, heap_max;
    int is_card; /* a connection to the card's driver, not to the screen's */
    u32 trap[TRAPS], trap_handler, scheduler;
    int traps;
    struct
    {
        u32 library, value;
    } tls[TLS];
    struct logon logon[8];
};

static struct object objects[OBJECTS];
static struct
{
    struct object *object, *thread; /* the thread that owns it, or 0: the process */
    u32 number;
} handles[HANDLES];
static struct object *current, *process, *main_thread;
static u32 turns;
static int slice, used; /* objects up to here */
static int changed;     /* which thread is to run may have */
int in_kernel = 1;
u32 kernel_stack[4096] __attribute__((aligned(8)));

static int protect(void *at, u32 size, int how) { return my_syscall3(__NR_mprotect, at, size, how); }

static u64 now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u64)t.tv_sec * 1000000 + (u32)t.tv_nsec / 1000;
}

/* 64 of them a second */
static u32 ticks(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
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

static struct object *new_object(int type, u32 *name)
{
    int i;
    for (i = 0; i < OBJECTS; i++) {
        struct object *o = &objects[i];
        if (o->type == FREE) {
            memset(o, 0, sizeof *o);
            if (i >= used) {
                used = i + 1;
            }
            o->type = type;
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
    if (full && o != process && (o->type == THREAD || !o->length)) {
        memcpy(to, process->name, (u32)process->length * 2);
        n = process->length;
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
        o = process;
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
static void switch_to(struct object *t)
{
    u32 time = (u32)now();
    current->ran += time - since;
    since = time;
    current = t;
}

/* SIGPROF comes every 10 ms at best, too late for games that mix their sound
 * between short waits. So the next timer that is due has a signal, too. */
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
    set_alarm(at);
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
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u64)t.tv_sec * 1000000 + (u64)((u32)t.tv_nsec / 15625000 + time / 15625 + 1) * 15625;
}

static void stop_timer(struct timer *t, int result)
{
    if (t->at) {
        t->at = 0;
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
        for (i = 0; i < used; i++) { /* also a thread has one, for User::After */
            struct object *o = &objects[i];
            if (o->type != FREE && o->timer.at && (!first_one || o->timer.at < first_one->timer.at || (o->timer.at == first_one->timer.at && o->timer.worked < first_one->timer.worked))) {
                first_one = o;
            }
        }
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
static void play(struct stream *s, u32 *data);
static u64 utc(void);
static void wait_for_keys(u32 time);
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
    o->type = FREE;
}

static int close_handle(u32 handle)
{
    struct object *o = object(handle, 0);
    if (!o || o == process || handle >> 16 == 0xffff) {
        return 0;
    }
    handles[(handle & 0x7fff) - 1].object = 0;
    let_go(o);
    return 0;
}

static void ended(int why)
{
    int i, n = 0;
    for (i = 0; i < 0x100; i++) {
        n += calls[i] != 0;
    }
    say("the program ended with %d; it used %d different kernel calls:", why, n);
    for (i = 0; i < 0x100; i++) {
        if (calls[i]) {
            say(" %x(%u)", i, calls[i]);
        }
    }
    say("\n");
    for (i = 0; i < used; i++) {
        if (objects[i].type == SESSION) {
            end_session(&objects[i]);
        }
    }
    settle();
    exit(0);
}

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
    }
    if (t == main_thread) {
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
    memcpy(t->category, category, (u32)t->category_length * 2);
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
            if (o->type == THREAD && o->logon[k].thread == t) {
                o->logon[k].status = 0;
            }
        }
    }
    t->exit = type;
    changed = 1;
    for (i = 0; i < 8; i++) {
        if (t->logon[i].status) {
            done(t->logon[i].thread, t->logon[i].status, (u32)reason);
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
    munmap((void *)t->base, t->size);
    let_go(t);
}

static void kill_thread(struct object *t, int type, int reason)
{
    static const u16 names[2][9] = { { 'K', 'i', 'l', 'l' }, { 'T', 'e', 'r', 'm', 'i', 'n', 'a', 't', 'e' } };
    end_thread(t, type, reason, names[type], type == EXIT_KILL ? 4 : 9);
}

/* A new thread begins here, on its own stack */
static u32 export(u32 header, u32 ordinal);
static void __attribute__((used)) begin(struct object *t)
{
    int r = E_NO_MEMORY;
    if (!t->heap) {
        t->heap = ((u32 (*)(u32, u32, u32, u32)) export(EUSER, 166))(0, t->heap_min, t->heap_max, 0x400);
    }
    if (t->heap) {
        r = ((int (*)(u32))t->function)(t->parameter);
    }
    ((void (*)(int)) export(EUSER, 397))(r); /* User::Exit */
}

static void begin_at(struct object *t)
{
    t->whole = 1;
    t->context.r[0] = (u32)t;
    t->context.r[13] = t->base + t->size;
    t->context.r[15] = (u32)begin & ~1u;
    t->context.cpsr = (u32)begin & 1 ? 0x30 : 0x10;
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
    t->base = (u32)mmap(0, t->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (t->base == (u32)MAP_FAILED) {
        t->type = FREE;
        return E_NO_MEMORY;
    }
    protect((void *)t->base, 0x1000, PROT_NONE);
    t->exit = EXIT_PENDING;
    t->priority = NORMAL;
    t->suspended = 1;
    t->ready = 1;
    t->function = d[0];
    t->heap = d[2];
    t->heap_min = d[3];
    t->heap_max = d[4];
    t->parameter = d[5];
    if (t->heap) {
        ((u32 *)t->heap)[4]++;
    }
    begin_at(t);
    r = give(t, (u32 *)a[0], request);
    if (r) {
        munmap((void *)t->base, t->size);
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

static int adjust(struct object *c, u32 size)
{
    size = (size + 0xfff) & ~0xfffu;
    if (size > c->max) {
        return E_ARGUMENT;
    }
    if (size > c->size) {
        void *p = (void *)(c->base + c->size);
        if (protect(p, size - c->size, PROT_READ | PROT_WRITE | PROT_EXEC)) {
            return E_NO_MEMORY;
        }
        memset(p, 0x29, size - c->size); /* like most free memory on Symbian */
    } else if (size < c->size) {
        mmap((void *)(c->base + size), c->size - size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    }
    c->size = size;
    return 0;
}

static int new_chunk(u32 *a, u32 *name, u32 request)
{
    u32 *d = text_of((u32 *)a[2]); /* size, maximum */
    struct object *c;
    int r;

    if (name && named(CHUNK, name)) {
        return E_ALREADY_EXISTS;
    }
    c = new_object(CHUNK, name);
    if (!c) {
        return E_NO_MEMORY;
    }
    c->max = (d[1] + 0xfffff) & ~0xfffffu;
    c->base = (u32)mmap(0, c->max, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (c->base == (u32)MAP_FAILED) {
        c->type = FREE;
        return E_NO_MEMORY;
    }
    r = adjust(c, d[0]);
    if (!r) {
        r = give(c, (u32 *)a[0], request);
    }
    if (r) {
        munmap((void *)c->base, c->max);
        c->type = FREE;
    }
    return r;
}

/* --- The calls --- */

static u32 upper(u32 c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

/* TChar::TCategory, for ASCII only */
static u32 category(u32 c)
{
    if (c >= 'A' && c <= 'Z') {
        return 0x00;
    }
    if (c >= 'a' && c <= 'z') {
        return 0x01;
    }
    if (c >= '0' && c <= '9') {
        return 0x40;
    }
    return c == ' ' ? 0x70 : c < ' ' ? 0x80
                                     : 0x56;
}

/* Microseconds since the year 0, as Symbian counts them */
#define YEAR_1970 0x00dcddb30f2f8000ull
static u64 utc(void)
{
    struct timeval t;
    gettimeofday(&t, 0);
    /* It goes on with each tick only. */
    return YEAR_1970 + (u64)t.tv_sec * 1000000 + (u32)t.tv_usec / 15625 * 15625;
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
#include "servers.h"

#include "card.h"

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
    case 0x29: /* a thread, by its full name */
        for (o = objects; o < objects + used; o++) {
            if (o->type == THREAD) {
                u16 full[2 * NAME];
                int n = name_of(o, 1, full);
                if (n == length_of((u32 *)a[1]) && !memcmp(full, text_of((u32 *)a[1]), (u32)n * 2)) {
                    return give(o, (u32 *)a[0], number);
                }
            }
        }
        return E_NOT_FOUND;
    case 0x03:
        o = object(a[0], CHUNK);
        return o ? adjust(o, a[1]) : E_BAD_HANDLE;
    case 0x0f: /* duplicate; another process's thread is not there */
        o = object(a[2], 0);
        return o ? give(o, (u32 *)a[0], number) : E_BAD_HANDLE;
    case 0x10:
        return close_handle(a[0]);
    case 0x05: /* load a driver: what it does is in here */
        return 0;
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
    case 0x21: /* the end of another process: there is none */
        return 0;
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
        return object(a[1], THREAD) ? give(process, (u32 *)a[0], number) : E_BAD_HANDLE;
    case 0x34:
    case 0x35:
        for (i = 0; i < TLS && current->tls[i].library != a[0]; i++) {
        }
        for (; i == TLS && number == 0x34;) {
            for (i = 0; i < TLS && current->tls[i].library; i++) {
            }
            break;
        }
        if (i < TLS) {
            current->tls[i].library = number == 0x34 ? a[0] : 0;
            current->tls[i].value = a[1];
        }
        return i < TLS || number == 0x35 ? 0 : E_NO_MEMORY;
    }
    if (number < 0x28 || number > 0x31) {
        say("request %x is missing: %x %x %x %x\n", number, a[0], a[1], a[2], a[3]);
        return E_NOT_SUPPORTED;
    }

    /* The rest is for a thread */
    t = object(a[0], THREAD);
    if (!t) {
        return E_BAD_HANDLE;
    }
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
        end_thread(t, EXIT_PANIC, (int)a[1], text_of((u32 *)a[2]), length_of((u32 *)a[2]));
        return 0;
    case 0x30:
        if (t->exit != EXIT_PENDING) { /* on Symbian this one never comes */
            done(current, (u32 *)a[1], (u32)t->reason);
            return 0;
        }
        for (i = 0; i < 8; i++) {
            if (!t->logon[i].status) {
                t->logon[i].status = (u32 *)a[1];
                t->logon[i].thread = current;
                return 0;
            }
        }
        return E_NO_MEMORY;
    case 0x31:
        for (i = 0; i < 8; i++) {
            if (t->logon[i].status == (u32 *)a[1] && t->logon[i].thread == current) {
                t->logon[i].status = 0;
                done(current, (u32 *)a[1], 0);
                return 0;
            }
        }
        return E_NOT_FOUND;
    }
    return E_NOT_SUPPORTED;
}

/* What the kernel does for a call. Returns the new r0. */
static u32 call(u32 *r, u32 swi)
{
    static const u8 types[0x100] = {
        [0x01] = CHUNK, [0x02] = CHUNK, [0x03] = CHUNK, [0xb0] = CHUNK, [0xb1] = CHUNK, [0x18] = MUTEX, [0x19] = MUTEX, [0x1a] = MUTEX, [0x29] = SEMAPHORE, [0x2a] = SEMAPHORE, [0x2b] = SEMAPHORE, [0x32] = THREAD, [0x34] = THREAD, [0x35] = THREAD, [0x36] = THREAD, [0x3c] = THREAD, [0x3d] = THREAD, [0x3e] = THREAD, [0x47] = TIMER
    };
    u32 old, n = swi & 0xff;
    struct object *o = 0;
    int i;

    calls[n]++;
    if (types[n]) {
        o = object(r[0], types[n]);
        if (!o) {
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
        return 1;
    case 0x32:
        return (u32)(o - objects) + 1;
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
            write16((u32 *)r[0], o->category, o->category_length);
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
    case 0xc00048:
    case 0xc00049:
        o = object(r[2], TIMER);
        if (!o) {
            panic("KERN-EXEC", 0);
            return 0;
        }
        if (swi == 0xc00048) {
            start_timer(&o->timer, after(r[1]), (u32 *)r[0]);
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
    case 0x800055:
    { /* does the text match, with * and ?; from where */
        const u16 *w = text_of((u32 *)r[1]), *s = text_of((u32 *)r[0]);
        int k = length_of((u32 *)r[1]), length = length_of((u32 *)r[0]);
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
        return 0;
    case 0x6c:
        return current->heap;
    case 0xc0006d:
        old = current->heap;
        current->heap = r[0];
        return old;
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
        if (current->traps == TRAPS) {
            panic("KERN-EXEC", 3);
            return 0;
        }
        current->trap[current->traps++] = r[0];
        ((u32 *)r[0])[0x48 / 4] = current->trap_handler;
        return 0;
    case 0x73:
        return current->traps ? current->trap[--current->traps] : 0;
    case 0x74:
        return current->scheduler;
    case 0x75:
        current->scheduler = r[0];
        return 0;
    case 0x80:
        for (i = 0; i < TLS; i++) {
            if (current->tls[i].library == r[0]) {
                return current->tls[i].value;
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
            static const u32 memory[] = { 0x1000000, 0x11c0000, 0x400000, 0x400000, 0, 1 };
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
        return o && i > 0 && i <= (int)((u32 *)o->base)[15] ? ((u32 *)((u32 *)o->base)[16])[i - 1] : 0;
    case 0x8000a9: /* its UIDs */
        o = object(r[1], LIBRARY);
        if (o) {
            memcpy((void *)r[0], (void *)o->base, 12);
        }
        return 0;
    case 0x8000c0: /* the command line: empty */
        return 0;
    case 0x80001f:
        set_length((u32 *)r[0], 0);
        return 0;
    case 0xc000fe:                                        /* not Symbian's: for sound.h */
        o = r[0] ? &objects[r[1]] : new_object(TIMER, 0); /* r[1] is 0 if it is not used */
        switch (r[0]) {
        case 0:
            o->refs = 1;
            return (u32)(o - objects);
        case 1:
            start_timer(&o->timer, now() + r[2], (u32 *)r[3]);
            return 0;
        case 2:
            stop_timer(&o->timer, E_CANCEL);
            return 0;
        case 3:
            let_go(o);
            return 0;
        case 5:
            play((struct stream *)r[2], (u32 *)r[3]);
            return 0;
        }
        return (u32)now();
    case 0x80005c: /* how often a handle is open; more than once: a library is there already */
        ((u32 *)r[0])[0] = ((u32 *)r[0])[1] = 2;
        ((u32 *)r[0])[2] = ((u32 *)r[0])[3] = 1;
        return 0;
    case 0x80001e: /* the program's file */
        write16((u32 *)r[0], program, program_length);
        return 0;
    case 0x80002d:
    { /* TFindServer: the next one whose name matches */
        u32 *place = (u32 *)r[1], *wild = (u32 *)r[2];
        for (i = (int)*place & 0xffff; i < used; i++) {
            o = &objects[i];
            if (o->type == SERVER && match(text_of(wild), length_of(wild), o->name, o->length, 1)) {
                *place = (u32)i + 1;
                write16((u32 *)r[0], o->name, o->length);
                return 0;
            }
        }
        /* The server for serial ports is not there, but a program that does not
         * find it starts it, and the C library ends if that fails */
        static const u16 ports[] = { 'C', 'o', 'm', 'm', 'S', 'e', 'r', 'v', 'e', 'r' };
        if (*place <= (u32)used && match(text_of(wild), length_of(wild), ports, 10, 1)) {
            *place = (u32)used + 1;
            write16((u32 *)r[0], ports, 10);
            return 0;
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
        return (u32)complete(r[0], r[1]);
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
    case 0xc000bf:         /* a message to a server */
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
                            : loader(r[1], (u32 *)r[2]);
        if (i == (int)PENDING) {
            struct session *s = session_of(o);
            s->status = (u32 *)r[3];
            s->thread = current;
        } else {
            done(current, (u32 *)r[3], (u32)i);
        }
        return 0;
    case 0xc00097:
        if (*(u32 *)r[0] == 14) {
            text16(text_of((u32 *)r[1]), length_of((u32 *)r[1]));
        }
        return 0; /* RDebug::Print */
    case 0xc00076:
        old = r[2]; /* the thread may end, and its stack with it */
        i = request(r[0], (u32 *)r[1]);
        done(current, (u32 *)old, (u32)i);
        return 0;
    }
    say("kernel call %06x is missing: %x %x %x %x\n", swi, r[0], r[1], r[2], r[3]);
    ended(-2);
    return 0;
}

/* --- Switching --- */

static struct object *best(void)
{
    struct object *t = 0;
    int i;
    for (i = 0; i < used; i++) {
        struct object *q = &objects[i];
        if (q->type == THREAD && q->ready && !q->suspended && q->exit == EXIT_PENDING &&
            (!t || rank(q) > rank(t) || (rank(q) == rank(t) && q->turn < t->turn))) {
            t = q;
        }
    }
    return t;
}

/* Chooses the thread to run, and waits until there is one */
static void next(void)
{
    struct object *t;
    changed = 0;
    while ((t = best()) == 0) {
        u64 at = timers(), time;

        if (best()) {
            continue;
        }
        if (input.status && input.keys > 0 && (!at || (input.repeat && input.repeat < at))) {
            at = input.repeat ? input.repeat : now() + 1000000;
        }
        if (!at) {
            say("all threads wait for ever\n");
            ended(-1);
        }
        settle();
        time = now();
        if (at > time) {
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

/* From "entered": regs is the caller's stack, with r0-r12 and lr. Returns the
 * same of the thread that goes on. */
u32 __attribute__((used)) kernel(u32 *regs, u32 swi)
{
    static u32 calls_made;
    struct object *t = current;
    u32 r0;
    if (swi == 0x4d && t->requests > 0 && !alarm_late) { /* nothing to wait for: by far the most frequent call */
        t->requests--;
        return (u32)regs;
    }
    t->sp = (u32)regs;
    t->whole = 0;
    r0 = call(regs, swi);
    if (t->exit == EXIT_PENDING) {
        regs[0] = r0;
    }
    if (input.status && !(++calls_made & 15)) {
        read_keys(); /* some games never wait */
    }
    if (written && now() - written > 2000000) {
        settle();
    }
    do {
        if (alarm_late) {
            alarm_late = 0;
            set_alarm(timers());
        }
        if (changed) {
            next();
        }
    } while (alarm_late);
    if (current->whole) {
        my_syscall2(__NR_kill, getpid(), SIGUSR1); /* does not come back */
    }
    return current->sp;
}
asm(".globl entered\nentered:\n"
    " push {r0-r12,lr}\n mov r0,sp\n mov r1,r12\n"
    " ldr r2,=in_kernel\n mov r3,#1\n str r3,[r2]\n"
    " ldr sp,=kernel_stack+16384\n bl kernel\n"
    ".globl go_on\ngo_on:\n"
    " mov sp,r0\n ldr r2,=in_kernel\n mov r3,#0\n str r3,[r2]\n"
    " pop {r0-r12,lr}\n bx lr\n.ltorg\n");
extern void entered(void), go_on(void);

struct context_arm
{
    u32 flags, link, stack[3];
    struct sigcontext_arm c;
};

static void hurry(void)
{
    int i;
    for (i = 0; i < used; i++) {
        struct object *t = &objects[i];
        if (t->type == THREAD && t->ready && !t->suspended && t->priority == NORMAL - 10 && current->priority == NORMAL) {
            t->late++;
        }
    }
}

static void on_signal(int n, void *info, struct context_arm *u)
{
    (void)info;
    if (n == SIGALRM) {
        alarm_at = 0;
        alarm_late = in_kernel;
    }
    if (n == SIGPROF || n == SIGALRM) {
        struct object *t;
        if (in_kernel) {
            return;
        }
        set_alarm(timers());
        if (n == SIGPROF) {
            hurry();
        }
        if (n == SIGPROF && --slice <= 0) {
            slice = SLICE;
            current->turn = ++turns;
        }
        t = best();
        if (t == current) {
            return;
        }
        current->context = u->c;
        current->whole = 1;
        switch_to(t);
        slice = SLICE;
    } else if (n != SIGUSR1) {
        say("signal %d at %x, address %x, r0 %x lr %x\n", n, u->c.r[15], u->c.fault, u->c.r[0], u->c.r[14]);
        panic("KERN-EXEC", 3);
        in_kernel = 1;
        next();
    }
    if (current->whole) {
        u->c = current->context;
        in_kernel = 0;
    } else {
        u->c.r[0] = current->sp;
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
    static const u16 main_name[] = { 'M', 'a', 'i', 'n' };
    static const int signals[] = { SIGPROF, SIGALRM, SIGUSR1, SIGSEGV, SIGBUS, SIGILL, SIGFPE };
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
    } action = { on_signal, 0x08000000 | 0x10000000 | 4, 0, { ~0u, ~0u } }; /* SA_ONSTACK, SA_RESTART, SA_SIGINFO */
    struct
    {
        long every[2], first[2];
    } tick = { { 0, 10000 }, { 0, 10000 } };
    u32 i;

    process = new_object(PROCESS, 0);
    process->refs = 1;
    for (i = 0; name[i] && i < NAME; i++) {
        process->name[i] = (u8)name[i];
    }
    process->length = (int)i;
    current = main_thread = new_object(THREAD, 0);
    memcpy(current->name, main_name, sizeof main_name);
    current->length = 4;
    current->refs = 1;
    current->ready = 1;
    current->exit = EXIT_PENDING;
    current->priority = NORMAL;
    current->size = (stack + 0x1fff) & ~0xfffu;
    current->base = (u32)map(0, current->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    protect((void *)current->base, 0x1000, PROT_NONE);
    current->function = entry;
    current->heap_min = heap_min;
    current->heap_max = heap_max;
    begin_at(current);
    slice = SLICE;
    my_syscall2(__NR_sigaltstack, &alternate, 0);
    for (i = 0; i < sizeof signals / sizeof signals[0]; i++) {
        my_syscall4(__NR_rt_sigaction, signals[i], &action, 0, 8);
    }
    my_syscall3(__NR_setitimer, 2, &tick, 0); /* ITIMER_PROF */
    my_syscall2(__NR_kill, getpid(), SIGUSR1);
}
