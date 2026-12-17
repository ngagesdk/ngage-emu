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

void test_mmu(void)
{
    rig_run(&rig, prog_mmu, sizeof prog_mmu);
    CHECK_EQ("section mapping write+read", rig.cpu.r[4], 0x5A5A5A5Au);
    CHECK_EQ("one data abort", rig.cpu.r[9], 1);
    CHECK_EQ("domain fault FSR", rig.cpu.r[10], 0x29);
    CHECK_EQ("FAR", rig.cpu.r[12], 0x20000000u);
    CHECK_EQ("stale TLB entry still used", rig.cpu.r[13], 0x5A5A5A5Au);
    fast_after_eviction();
}
