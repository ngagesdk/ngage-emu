/* ngage-emu: physical address bus (behind the ARM915T MMU).
 *
 * Every physical access goes through here. Regions are either backed by a
 * byte array (flash, SDRAM, internal SRAM) or by device callbacks (ASIC
 * peripherals). Each region has a kind that says how the CPU's memory
 * model (arm915t.c) times accesses to it; a region of kind NG_MEM_FIXED
 * carries its own access cost in CPU (FCLK) cycles for nonsequential and
 * sequential accesses.
 *
 * An access that hits no region is never silently satisfied: it is logged
 * with the PC and recorded as a bus fault so the machine can stop
 * ("strict" mode) or raise an external abort. That is how the real
 * N-Gage memory map is discovered from the ROM instead of guessed. */
#ifndef NG_BUS_H
#define NG_BUS_H

#include "ng_types.h"

#define NG_BUS_MAX_REGIONS 64

typedef u32 (*NgIoRead)(void *ctx, u32 offset, int size);
typedef void (*NgIoWrite)(void *ctx, u32 offset, u32 value, int size);
/* For an I/O region whose reads at `offset` currently have no side effects
 * and return plain little-endian memory: a pointer to that memory, with
 * *avail bytes readable from it. NULL when reads must go through io_read.
 * The answer may change only together with NgBus.gen, or with a call of
 * ng_bus_part_changed. */
typedef const u8 *(*NgIoDirect)(void *ctx, u32 offset, u32 *avail);
/* For a region of kind NG_MEM_TICKS: the 26 MHz ticks an access at
 * `offset` takes, for a block whose cost differs from the region's. */
typedef int (*NgIoTicks)(void *ctx, u32 offset, int write);

/* How accesses to a region are timed (arm915t.c, "memory timing"). */
enum
{
    NG_MEM_FIXED = 0, /* cost_n / cost_s CPU cycles (tests, unmeasured parts) */
    NG_MEM_SDRAM,     /* SDRAM: rows, line fills, write-buffer drain */
    NG_MEM_FLASH,     /* flash: line fills; cost_n / cost_s uncached */
    NG_MEM_TICKS      /* the peripheral bus: cost_n read and cost_s write
                         ticks of 26 MHz, or io_ticks */
};

/* Memory cells that always read the same (fault.h), by byte. What was written
 * to them is kept, so that they read right again once the fault is gone. */
#define NG_STUCK_MAX 16

typedef struct NgStuck
{
    struct
    {
        u32 off;
        u8 mask, value;
    } bit[NG_STUCK_MAX];
    int n;
} NgStuck;

void ng_stuck_add(NgStuck *s, u32 off, u32 bit, int value);
/* The value v of size bytes read at off, with its stuck bits. */
u32 ng_stuck_read(const NgStuck *s, u32 off, int size, u32 v);
/* 1 when nothing is stuck in off's 1 KB page; *avail then ends before the
 * next page with a stuck bit. */
int ng_stuck_clear_of(const NgStuck *s, u32 off, u32 *avail);

typedef struct NgRegion
{
    const char *name;
    u32 base;
    u32 size;     /* bytes, power of two not required */
    u8 *mem;      /* backing store, or NULL for an I/O region */
    int writable; /* for backed regions; writes to ROM are logged */
    int kind;     /* NG_MEM_* */
    int cost_n;   /* cycles for a nonsequential access (see kind) */
    int cost_s;   /* cycles for a sequential access (see kind) */
    int fill;     /* NG_MEM_FLASH: cycles a D-cache line fill takes */
    int ifill;    /* NG_MEM_FLASH: cycles an I-cache line fill takes */
    NgIoRead io_read;
    NgIoWrite io_write;
    NgIoDirect io_direct; /* optional */
    NgIoTicks io_ticks;   /* optional, NG_MEM_TICKS */
    void *io_ctx;
    NgStuck stuck;           /* backed regions: broken cells */
    u64 *uses;               /* flash: counts the CPU's line fills and uncached reads, if set */
    u64 io_reads, io_writes; /* I/O regions: accesses so far (--profile) */
} NgRegion;

typedef struct NgBus
{
    NgRegion region[NG_BUS_MAX_REGIONS];
    int count;
    /* Last fault, cleared by the reader. */
    int fault;
    u32 fault_addr;
    int fault_write;
    u32 last_addr;   /* for sequential-access detection */
    u32 *pc_for_log; /* points at the CPU's current-instruction PC */
    int last_region; /* index of the region found last */
    /* Moves on whenever something that the CPU's fast paths remember may
     * have changed: a mapping, a device's read mode, a TLB, CP15. */
    u64 gen;
    /* What a CPU with fast paths sets, to hear of smaller changes
     * (ng_bus_part_changed) without forgetting everything. */
    void (*part_changed)(void *ctx, const void *device, u32 off, u32 size);
    void *part_ctx;
    /* Moves on with everything that may change the machine as the CPU
     * runs: every device register access (a device takes back a read
     * that changes nothing with ng_bus_no_effect), every write, every
     * fault, and the CPU's stores, cache line fills, exceptions,
     * coprocessor writes and hooks (arm915t.c). The CPU's idle skip
     * compares it. */
    u64 effects;
    /* The SDRAM refreshes itself and hears nothing (asic.c, memctl_write).
     * Whoever reaches for it then has a mistake that a phone would not
     * forgive; here it is counted and logged, and works. */
    int sdram_asleep;
    u32 asleep_uses;
} NgBus;

void ng_bus_asleep_use(NgBus *bus, const char *who, u32 addr);

void ng_bus_init(NgBus *bus);
NgRegion *ng_bus_map(NgBus *bus, const char *name, u32 base, u32 size,
                     u8 *mem, int writable, int cost_n, int cost_s);
NgRegion *ng_bus_map_io(NgBus *bus, const char *name, u32 base, u32 size,
                        NgIoRead rd, NgIoWrite wr, void *ctx,
                        int cost_n, int cost_s);

/* size is 1, 2 or 4; addr is aligned by the caller as the CPU requires.
 * *cycles is increased by the access cost. Returns 0 and sets bus->fault
 * on an unmapped access. */
u32 ng_bus_read(NgBus *bus, u32 addr, int size, int *cycles);
void ng_bus_write(NgBus *bus, u32 addr, u32 value, int size, int *cycles);

/* For device handlers: the guest touched a register inside a mapped device
 * whose behaviour is not modelled (yet). Logged with the PC and treated
 * like an unmapped access, so strict mode stops right there. */
void ng_bus_unhandled(NgBus *bus, const char *dev, u32 addr, int write, int size, u32 value);

/* Fast paths. Host memory that reads at physical `addr` return, with
 * *avail bytes from there, or NULL when reads there must go through
 * ng_bus_read. *region receives the region at addr (NULL if none). Valid
 * until NgBus.gen moves. */
const u8 *ng_bus_direct_read(NgBus *bus, u32 addr, u32 *avail, const NgRegion **region);
/* The same for writes, for which only writable RAM qualifies. */
u8 *ng_bus_direct_write(NgBus *bus, u32 addr, u32 *avail, const NgRegion **region);

/* The region at physical addr, or NULL. */
const NgRegion *ng_bus_region(NgBus *bus, u32 addr);

static inline void ng_bus_changed(NgBus *bus) { bus->gen++; }

/* The device (its io_ctx) reads another way now from off on, for size
 * bytes. */
static inline void ng_bus_part_changed(NgBus *bus, const void *device, u32 off, u32 size)
{
    if (bus->part_changed) {
        bus->part_changed(bus->part_ctx, device, off, size);
    } else {
        bus->gen++;
    }
}

/* For a device's register read, from its read function: the read changes
 * nothing (no state, no interrupt line) and its value does not depend on
 * the time, so the same read again gives the same value. */
static inline void ng_bus_no_effect(NgBus *bus) { bus->effects--; }

/* Charges an access the way ng_bus_read and ng_bus_write do. Without cycles
 * nothing happens: the CPU charges its accesses by itself, and only those
 * that reach the bus, so what follows what does not depend on whether the
 * access went through ng_bus_read or the fast paths. */
static inline void ng_bus_charge(NgBus *bus, u32 addr, int cost_n, int cost_s, int *cycles)
{
    if (cycles) {
        int seq = (addr == bus->last_addr + 4u) || (addr == bus->last_addr + 2u);
        *cycles += seq ? cost_s : cost_n;
        bus->last_addr = addr;
    }
}

/* Debugger access: no side effects, no cost, no fault logging. Reads RAM,
 * and flash while it reads as memory; not device registers. */
int ng_bus_peek(NgBus *bus, u32 addr, int size, u32 *out);

#endif
