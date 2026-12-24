#include "test.h"
#include "test_programs.h"

#include <string.h>

static TestRig rig;

static void put_word(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static int dtlb_holds(const ArmCpu *c, u32 mva)
{
    int i;
    for (i = 0; i < ARM_TLB_ENTRIES; i++) {
        const ArmTlbEntry *e = &c->cp15.dtlb.e[i];
        if (e->valid && (mva & e->mask) == e->mva) {
            return 1;
        }
    }
    return 0;
}

/* A page whose TLB entry another refill pushed out must take the full
 * path again (walk, refill, its cycles), not the fast path's memory of
 * it. 70 small pages at 0x100000 through one coarse table, all on the
 * same physical page; 64 others push the first one's entry out. */
static void fast_after_eviction(void)
{
    ArmCpu *c = &rig.cpu;
    u32 n;
    int first, again;
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 1, 1);
    arm_init(c, &rig.bus);
    put_word(rig.ram + 0x4000 + 4, 0x00008011u); /* 1 MB at 0x100000: coarse table at 0x8000 */
    for (n = 0; n < 70; n++) {
        put_word(rig.ram + 0x8000 + 4 * n, 0x0000CFF2u); /* small page, all access */
    }
    c->cp15.ttb = 0x4000;
    c->cp15.dacr = 3;
    c->cp15.control |= 1u; /* MMU on */
    ng_bus_changed(&rig.bus);
    c->insn_cycles = 0;
    (void)arm_read(c, 0x100400, 4, 0); /* not the fast slot of any page below */
    first = c->insn_cycles;
    CHECK_EQ("fast page: first read walks", dtlb_holds(c, 0x100000), 1);
    for (n = 1; n <= 64; n++) {
        (void)arm_read(c, 0x100000 + n * 0x1000, 4, 0);
    }
    CHECK_EQ("fast page: entry pushed out", dtlb_holds(c, 0x100000), 0);
    c->insn_cycles = 0;
    (void)arm_read(c, 0x100400, 4, 0);
    again = c->insn_cycles;
    CHECK_EQ("fast page: read again walks", dtlb_holds(c, 0x100000), 1);
    CHECK_EQ("fast page: walk cycles again", again, first);
}

/* Domain changes and the fast paths: a page read through domain 1 stays
 * remembered while only other domains change (no new walk), and the
 * moment domain 1 loses access the next read faults, as without the fast
 * paths. MCR p15, 0, r0, c3, c0 through the CPU, as the kernel does it. */
static void fast_after_domain_change(void)
{
    ArmCpu *c = &rig.cpu;
    u64 misses;
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 1, 1);
    arm_init(c, &rig.bus);
    put_word(rig.ram + 0x4000, 0x00000C02u | (2u << 5));     /* 1 MB at 0, domain 2: the code */
    put_word(rig.ram + 0x4000 + 4, 0x00000C02u | (1u << 5)); /* 1 MB at 0x100000 onto 0, domain 1 */
    c->cp15.ttb = 0x4000;
    c->cp15.dacr = (1u << 2) | (1u << 4); /* domains 1 and 2: client */
    c->cp15.control |= 1u;                /* MMU on */
    ng_bus_changed(&rig.bus);
    (void)arm_read(c, 0x100400, 4, 0);
    misses = c->miss_read;
    c->r[0] = c->cp15.dacr | (3u << 6); /* domain 3 (unused): manager */
    arm_exec_arm(c, 0xEE030F10u);
    c->abort = 0;
    (void)arm_read(c, 0x100400, 4, 0);
    CHECK_EQ("fast page: other domain changes, page kept", c->miss_read == misses, 1);
    CHECK_EQ("fast page: read still allowed", c->abort, 0);
    c->r[0] = c->cp15.dacr & ~(3u << 2); /* domain 1: no access */
    arm_exec_arm(c, 0xEE030F10u);
    (void)arm_read(c, 0x100400, 4, 0);
    CHECK_EQ("fast page: its domain changes, page forgotten", c->miss_read != misses, 1);
    CHECK_EQ("fast page: read now faults", c->abort, 1);
    CHECK_EQ("fast page: domain fault in FSR", c->cp15.dfsr, 0x19u);
}

/* A debugger's read: through sections and small pages as the CPU reads,
 * but no TLB entry, no cycles, no fault for an unmapped address. */
static void peek(void)
{
    ArmCpu *c = &rig.cpu;
    u32 v = 0;
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 1, 1);
    arm_init(c, &rig.bus);
    put_word(rig.ram + 0x1234, 0x11223344u);
    CHECK_EQ("peek: MMU off", arm_peek(c, 0x1234, 4, &v) && v == 0x11223344u, 1);
    put_word(rig.ram + 0x4000 + 4 * 0x200, 0x00000C02u); /* 1 MB at 0x20000000 onto 0 */
    put_word(rig.ram + 0x4000 + 4 * 0x201, 0x00008011u); /* 0x20100000: coarse table at 0x8000 */
    put_word(rig.ram + 0x8000 + 4 * 3, 0x00001FF2u);     /* its page 3 onto 0x1000 */
    c->cp15.ttb = 0x4000;
    c->cp15.dacr = 3;
    c->cp15.control |= 1u;
    ng_bus_changed(&rig.bus);
    c->insn_cycles = 0;
    CHECK_EQ("peek: section", arm_peek(c, 0x20001234, 4, &v) && v == 0x11223344u, 1);
    CHECK_EQ("peek: small page", arm_peek(c, 0x20103234, 1, &v) && v == 0x44u, 1);
    CHECK_EQ("peek: unmapped", arm_peek(c, 0x30000000, 4, &v), 0);
    CHECK_EQ("peek: no TLB entry", dtlb_holds(c, 0x20000000) || dtlb_holds(c, 0x20103000), 0);
    CHECK_EQ("peek: no cost", c->insn_cycles, 0);
    CHECK_EQ("peek: no abort", c->abort, 0);
}

void test_mmu(void)
{
    rig_run(&rig, prog_mmu, sizeof prog_mmu);
    CHECK_EQ("section mapping write+read", rig.cpu.r[4], 0x5A5A5A5Au);
    CHECK_EQ("one data abort", rig.cpu.r[9], 1);
    CHECK_EQ("domain fault FSR", rig.cpu.r[10], 0x29);
    CHECK_EQ("FAR", rig.cpu.r[12], 0x20000000u);
    CHECK_EQ("stale TLB entry still used", rig.cpu.r[13], 0x5A5A5A5Au);
    fast_after_eviction();
    fast_after_domain_change();
    peek();
}
