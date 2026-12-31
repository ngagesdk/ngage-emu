#include "bus.h"
#include "log.h"

#include <string.h>

void ng_bus_init(NgBus *bus)
{
    memset(bus, 0, sizeof *bus);
    bus->last_addr = 0xFFFFFFFFu;
    bus->gen = 1;
}

void ng_stuck_add(NgStuck *s, u32 off, u32 bit, int value)
{
    if (s->n < NG_STUCK_MAX) {
        s->bit[s->n].off = off;
        s->bit[s->n].mask = (u8)(1u << bit);
        s->bit[s->n].value = (u8)(value ? 1u << bit : 0u);
        s->n++;
    }
}

u32 ng_stuck_read(const NgStuck *s, u32 off, int size, u32 v)
{
    int i;
    for (i = 0; i < s->n; i++) {
        u32 at = s->bit[i].off - off;
        if (at < (u32)size) {
            v = (v & ~((u32)s->bit[i].mask << (8u * at))) | (u32)s->bit[i].value << (8u * at);
        }
    }
    return v;
}

int ng_stuck_clear_of(const NgStuck *s, u32 off, u32 *avail)
{
    int i;
    for (i = 0; i < s->n; i++) {
        u32 page = s->bit[i].off & ~0x3FFu;
        if (page == (off & ~0x3FFu)) {
            return 0;
        }
        if (page > off && page - off < *avail) {
            *avail = page - off;
        }
    }
    return 1;
}

static NgRegion *add_region(NgBus *bus, const char *name, u32 base, u32 size)
{
    NgRegion *r;
    int i;
    if (bus->count >= NG_BUS_MAX_REGIONS || size == 0) {
        return NULL;
    }
    for (i = 0; i < bus->count; i++) {
        NgRegion *o = &bus->region[i];
        if (base <= o->base + (o->size - 1u) && o->base <= base + (size - 1u)) {
            ng_log(NG_LOG_ERROR, "bus: region %s overlaps %s", name, o->name);
            return NULL;
        }
    }
    r = &bus->region[bus->count++];
    memset(r, 0, sizeof *r);
    r->name = name;
    r->base = base;
    r->size = size;
    ng_bus_changed(bus);
    return r;
}

NgRegion *ng_bus_map(NgBus *bus, const char *name, u32 base, u32 size,
                     u8 *mem, int writable, int cost_n, int cost_s)
{
    NgRegion *r = add_region(bus, name, base, size);
    if (!r) {
        return NULL;
    }
    r->mem = mem;
    r->writable = writable;
    r->cost_n = cost_n;
    r->cost_s = cost_s;
    return r;
}

NgRegion *ng_bus_map_io(NgBus *bus, const char *name, u32 base, u32 size,
                        NgIoRead rd, NgIoWrite wr, void *ctx,
                        int cost_n, int cost_s)
{
    NgRegion *r = add_region(bus, name, base, size);
    if (!r) {
        return NULL;
    }
    r->io_read = rd;
    r->io_write = wr;
    r->io_ctx = ctx;
    r->cost_n = cost_n;
    r->cost_s = cost_s;
    return r;
}

/* Regions never overlap, so the first match is the only one. */
static NgRegion *find(NgBus *bus, u32 addr)
{
    int i;
    NgRegion *r = &bus->region[bus->last_region];
    if (bus->last_region < bus->count && addr - r->base < r->size) {
        return r;
    }
    for (i = 0; i < bus->count; i++) {
        r = &bus->region[i];
        if (addr - r->base < r->size) {
            bus->last_region = i;
            return r;
        }
    }
    return NULL;
}

static void charge(NgBus *bus, NgRegion *r, u32 addr, int *cycles)
{
    ng_bus_charge(bus, addr, r->cost_n, r->cost_s, cycles);
}

const NgRegion *ng_bus_region(NgBus *bus, u32 addr) { return find(bus, addr); }

const u8 *ng_bus_direct_read(NgBus *bus, u32 addr, u32 *avail, const NgRegion **region)
{
    const NgRegion *r = find(bus, addr);
    u32 off;
    *region = r;
    if (!r) {
        return NULL;
    }
    off = addr - r->base;
    if (r->mem) {
        *avail = r->size - off;
        return ng_stuck_clear_of(&r->stuck, off, avail) ? r->mem + off : NULL;
    }
    return r->io_direct ? r->io_direct(r->io_ctx, off, avail) : NULL;
}

u8 *ng_bus_direct_write(NgBus *bus, u32 addr, u32 *avail, const NgRegion **region)
{
    const NgRegion *r = find(bus, addr);
    u32 off;
    *region = r;
    if (!r || !r->mem || !r->writable) {
        return NULL;
    }
    off = addr - r->base;
    *avail = r->size - off;
    return ng_stuck_clear_of(&r->stuck, off, avail) ? r->mem + off : NULL;
}

static void fault(NgBus *bus, u32 addr, int write, int size, u32 value)
{
    u32 pc = bus->pc_for_log ? *bus->pc_for_log : 0;
    bus->fault = 1;
    bus->fault_addr = addr;
    bus->fault_write = write;
    if (write) {
        ng_log(NG_LOG_WARN, "bus: unmapped write%d [%08X] = %08X  (pc %08X)",
               size * 8, addr, value, pc);
    } else {
        ng_log(NG_LOG_WARN, "bus: unmapped read%d [%08X]  (pc %08X)",
               size * 8, addr, pc);
    }
}

void ng_bus_unhandled(NgBus *bus, const char *dev, u32 addr, int write, int size, u32 value)
{
    u32 pc = bus->pc_for_log ? *bus->pc_for_log : 0;
    bus->fault = 1;
    bus->fault_addr = addr;
    bus->fault_write = write;
    if (write) {
        ng_log(NG_LOG_WARN, "%s: unmodelled write%d [%08X] = %08X  (pc %08X)",
               dev, size * 8, addr, value, pc);
    } else {
        ng_log(NG_LOG_WARN, "%s: unmodelled read%d [%08X]  (pc %08X)", dev, size * 8, addr, pc);
    }
}

void ng_bus_asleep_use(NgBus *bus, const char *who, u32 addr)
{
    if (bus->asleep_uses++ < 10u) {
        ng_log(NG_LOG_WARN, "%s: SDRAM used in self-refresh [%08X]  (pc %08X)", who, addr,
               bus->pc_for_log ? *bus->pc_for_log : 0);
    }
}

u32 ng_bus_read(NgBus *bus, u32 addr, int size, int *cycles)
{
    NgRegion *r = find(bus, addr);
    u32 off, v;
    if (!r || addr - r->base + (u32)size > r->size) {
        fault(bus, addr, 0, size, 0);
        bus->last_addr = 0xFFFFFFFFu;
        bus->effects++;
        return 0;
    }
    charge(bus, r, addr, cycles);
    off = addr - r->base;
    if (!r->mem) {
        bus->effects++;
        r->io_reads++;
        return r->io_read ? r->io_read(r->io_ctx, off, size) : 0;
    }
    switch (size) {
    case 1:
        v = r->mem[off];
        break;
    case 2:
        v = (u32)r->mem[off] | ((u32)r->mem[off + 1] << 8);
        break;
    default:
        v = ng_rd32le(r->mem + off);
        break;
    }
    return r->stuck.n ? ng_stuck_read(&r->stuck, off, size, v) : v;
}

void ng_bus_write(NgBus *bus, u32 addr, u32 value, int size, int *cycles)
{
    NgRegion *r = find(bus, addr);
    u32 off;
    bus->effects++;
    if (!r || addr - r->base + (u32)size > r->size) {
        fault(bus, addr, 1, size, value);
        bus->last_addr = 0xFFFFFFFFu;
        return;
    }
    charge(bus, r, addr, cycles);
    off = addr - r->base;
    if (!r->mem) {
        r->io_writes++;
        if (r->io_write) {
            r->io_write(r->io_ctx, off, value, size);
        }
        return;
    }
    if (!r->writable) {
        u32 pc = bus->pc_for_log ? *bus->pc_for_log : 0;
        ng_log(NG_LOG_WARN, "bus: write%d to read-only %s [%08X] = %08X (pc %08X)",
               size * 8, r->name, addr, value, pc);
        return;
    }
    switch (size) {
    case 1:
        r->mem[off] = (u8)value;
        break;
    case 2:
        r->mem[off] = (u8)value;
        r->mem[off + 1] = (u8)(value >> 8);
        break;
    default:
        ng_wr32le(r->mem + off, value);
        break;
    }
}

int ng_bus_peek(NgBus *bus, u32 addr, int size, u32 *out)
{
    const NgRegion *r;
    u32 avail = 0;
    const u8 *p = ng_bus_direct_read(bus, addr, &avail, &r);
    if (r && r->mem && r->stuck.n && addr - r->base + (u32)size <= r->size) {
        u32 off = addr - r->base, v = 0;
        int i;
        for (i = 0; i < size; i++) {
            v |= (u32)r->mem[off + (u32)i] << (8 * i);
        }
        *out = ng_stuck_read(&r->stuck, off, size, v);
        return 1;
    }
    if (!p || avail < (u32)size) {
        return 0;
    }
    switch (size) {
    case 1:
        *out = p[0];
        break;
    case 2:
        *out = (u32)p[0] | ((u32)p[1] << 8);
        break;
    default:
        *out = ng_rd32le(p);
        break;
    }
    return 1;
}
