/* Injected faults (src/core/fault.c) in the parts they change. */
#include "machine.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define RAM_PA 0x0A000000u
#define RAM_N  0x10000u
#define CHIP   0x00800000u

static u8 ram[RAM_N];

static int add(NgMachine *m, const char *spec)
{
    char err[128];
    return ng_fault_add(m, spec, err, (int)sizeof err);
}

static void cmd(NgBus *bus, u32 word, u16 v) { ng_bus_write(bus, word * 2u, v, 2, NULL); }

static void program(NgBus *bus, u32 addr, u16 v)
{
    cmd(bus, 0x555, 0xAA);
    cmd(bus, 0x2AA, 0x55);
    cmd(bus, 0x555, 0xA0);
    ng_bus_write(bus, addr, v, 2, NULL);
}

static void erase(NgBus *bus, u32 addr)
{
    cmd(bus, 0x555, 0xAA);
    cmd(bus, 0x2AA, 0x55);
    cmd(bus, 0x555, 0x80);
    cmd(bus, 0x555, 0xAA);
    cmd(bus, 0x2AA, 0x55);
    ng_bus_write(bus, addr, 0x30, 2, NULL);
}

static u32 rd(NgMachine *m, u32 addr, int size) { return ng_bus_read(&m->bus, addr, size, NULL); }

static void specs(NgMachine *m)
{
    static const char *const bad[] = {
        "", "at", "at 5", "at x card open", "nonsense", "cbus uem", "cbus uem 0", "cbus foo low", "flash 3 lock 0",
        "flash 0 lock 800000", "flash 0 stuck 0 16 1", "flash 0 stuck 0 1 2", "flash 0 burn 0", "ram stuck 9FFFFFF 0 1",
        "ram stuck B000000 0 1", "ram stuck A000000 8 1", "ram flip A000000", "load 32 5", "load 1 1000001", "load 1",
        "glitch 50000001 1 skip", "glitch 50000000 0 skip", "glitch 50000000 1 load", "glitch 50000000 1 skip 4",
        "glitch 50000000 1 code 32", "sim closed", "key 5", "key x stuck", "key 5 open", "power off",
        "a b c d e f g h i", "card open and much more than fits into the text of one single fault here"
    };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_EQ(bad[i], add(m, bad[i]), 0);
    }
    CHECK_EQ("fault: nothing taken", m->faults.n, 0);
    CHECK_EQ("fault: nothing used", m->faults.used, 0);
    CHECK_EQ("fault: spaces", add(m, "  at 900   key  5 stuck "), 1);
    CHECK_EQ("fault: text", strcmp(m->faults.f[0].text, "key 5 stuck"), 0);
    CHECK_EQ("fault: waits", m->faults.f[0].waiting, 1);
    CHECK_EQ("fault: next", (u32)ng_fault_next(m), 900);
    CHECK_EQ("fault: a waiting one is not used", m->faults.used, 0);
    CHECK_EQ("fault: no such one", ng_fault_remove(m, 1), 0);
    ng_fault_clear(m);
    CHECK_EQ("fault: cleared", m->faults.n, 0);
}

static void memory(NgMachine *m)
{
    u32 v = 0;
    memset(ram, 0, sizeof ram);
    CHECK_EQ("ram: stuck", add(m, "ram stuck A000401 3 1") && add(m, "ram stuck A000402 0 0"), 1);
    CHECK_EQ("ram: word", rd(m, RAM_PA + 0x400, 4), 0x00000800);
    CHECK_EQ("ram: halfword", rd(m, RAM_PA + 0x400, 2), 0x0800);
    CHECK_EQ("ram: byte", rd(m, RAM_PA + 0x401, 1), 0x08);
    CHECK_EQ("ram: the next word", rd(m, RAM_PA + 0x404, 4), 0);
    ng_bus_write(&m->bus, RAM_PA + 0x400, 0xFFFFFFFFu, 4, NULL);
    CHECK_EQ("ram: written", rd(m, RAM_PA + 0x400, 4), 0xFFFEFFFFu);
    CHECK_EQ("ram: peek", ng_bus_peek(&m->bus, RAM_PA + 0x400, 4, &v) && v == 0xFFFEFFFFu, 1);
    /* through the CPU, whose fast paths must not go round it */
    CHECK_EQ("ram: load", arm_read(&m->cpu, RAM_PA + 0x400, 4, 0), 0xFFFEFFFFu);
    CHECK_EQ("ram: load again", arm_read(&m->cpu, RAM_PA + 0x400, 4, 0), 0xFFFEFFFFu);
    ng_fault_clear(m);
    CHECK_EQ("ram: mended", arm_read(&m->cpu, RAM_PA + 0x400, 4, 0), 0xFFFFFFFFu);
}

static void flash(NgMachine *m)
{
    NgFlash *f = &m->flash[0];
    u32 s1, s2;
    /* 1 MHz: a cycle is a microsecond */
    CHECK_EQ("flash: stuck", add(m, "flash 0 stuck 1000 9 0"), 1);
    CHECK_EQ("flash: stuck word", rd(m, 0x1000, 2), 0xFDFFu);
    CHECK_EQ("flash: stuck, 32 bits", rd(m, 0x0FFE, 4), 0xFDFFFFFFu);
    CHECK_EQ("flash: load", arm_read(&m->cpu, 0x1000, 4, 0), 0xFFFFFDFFu);
    ng_fault_clear(m);
    CHECK_EQ("flash: mended", arm_read(&m->cpu, 0x1000, 4, 0), 0xFFFFFFFFu);

    /* a protected sector [DS]: status for 1 us and 100 us, nothing changes */
    CHECK_EQ("flash: lock", add(m, "flash 0 lock 12345"), 1);
    program(&m->bus, 0x10000, 0x1234);
    s1 = rd(m, 0x10000, 2);
    s2 = rd(m, 0x10000, 2);
    CHECK_EQ("lock: DQ6 toggles", (s1 ^ s2) & 0x40u, 0x40u);
    m->cpu.cycles += 2;
    CHECK_EQ("lock: not programmed", rd(m, 0x10000, 2), 0xFFFFu);
    program(&m->bus, 0x20000, 0x1234);
    m->cpu.cycles += 20;
    CHECK_EQ("lock: the next sector is", rd(m, 0x20000, 2), 0x1234);
    f->ram[0x10000] = 0x77;
    erase(&m->bus, 0x10000);
    m->cpu.cycles += 90;
    CHECK_EQ("lock: erase status at 90 us", rd(m, 0x10000, 2) & 0x80u, 0);
    m->cpu.cycles += 20;
    CHECK_EQ("lock: not erased", rd(m, 0x10000, 2), 0xFF77u);
    cmd(&m->bus, 0x555, 0xAA);
    cmd(&m->bus, 0x2AA, 0x55);
    cmd(&m->bus, 0x555, 0x90);
    CHECK_EQ("lock: verify", rd(m, 0x10004, 2), 1);
    CHECK_EQ("lock: verify, another sector", rd(m, 0x20004, 2), 0);
    cmd(&m->bus, 0, 0xF0);
    ng_fault_clear(m);

    /* a sector that fails [DS]: DQ5 after the longest time, until F0 */
    CHECK_EQ("flash: fail", add(m, "flash 0 fail 20000"), 1);
    program(&m->bus, 0x20002, 0x5A5A);
    m->cpu.cycles += 200;
    CHECK_EQ("fail: no DQ5 at 200 us", rd(m, 0x20002, 2) & 0x20u, 0);
    cmd(&m->bus, 0, 0xF0);
    m->cpu.cycles += 20;
    CHECK_EQ("fail: a reset before that is ignored; DQ5", rd(m, 0x20002, 2) & 0x20u, 0x20u);
    CHECK_EQ("fail: DQ7 the complement", rd(m, 0x20002, 2) & 0x80u, 0x80u);
    m->cpu.cycles += 1000000;
    CHECK_EQ("fail: for good", rd(m, 0x20002, 2) & 0x20u, 0x20u);
    CHECK_EQ("fail: not read directly", arm_read(&m->cpu, 0x20002, 2, 0) & 0x20u, 0x20u);
    cmd(&m->bus, 0, 0xF0);
    CHECK_EQ("fail: reset", rd(m, 0x20002, 2), 0xFFFFu);
    erase(&m->bus, 0x20000);
    m->cpu.cycles += 4000000;
    CHECK_EQ("fail: erasing at 4 s", rd(m, 0x20000, 2) & 0xA8u, 0x08u);
    m->cpu.cycles += 1100000;
    CHECK_EQ("fail: DQ5 at 5 s", rd(m, 0x20000, 2) & 0xA8u, 0x28u);
    cmd(&m->bus, 0, 0xF0);
    CHECK_EQ("fail: only programmed to 0", rd(m, 0x20000, 2), 0);
    ng_fault_clear(m);

    /* the power goes in the middle of a program and of an erase */
    program(&m->bus, 0x30000, 0x00F0);
    ng_flash_power_loss(f);
    s1 = rd(m, 0x30000, 2);
    CHECK_EQ("power: bits not programmed stay", s1 & 0x00F0u, 0x00F0u);
    erase(&m->bus, 0x30000);
    m->cpu.cycles += 1000;
    ng_flash_power_loss(f);
    CHECK_EQ("power: half erased", rd(m, 0x30000, 4) != 0xFFFFFFFFu || rd(m, 0x30004, 4) != 0xFFFFFFFFu, 1);
    CHECK_EQ("power: the next sector is whole", rd(m, 0x40000, 4), 0xFFFFFFFFu);
    program(&m->bus, 0x40000, 0x1234);
    m->cpu.cycles += 20;
    ng_flash_power_loss(f);
    CHECK_EQ("power: a finished program stays", rd(m, 0x40000, 2), 0x1234);
}

/* A register of the serial bus read and written as the drivers do: length,
 * command, data. */
#define SBUS 0x0C150420u

static u32 sbus_read(NgBus *bus, u32 reg)
{
    ng_bus_write(bus, SBUS + 0x00, 7, 2, NULL); /* 8 bits */
    ng_bus_write(bus, SBUS + 0x02, 0x100u | reg, 2, NULL);
    return ng_bus_read(bus, SBUS + 0x06, 2, NULL);
}

static void sbus_write(NgBus *bus, u32 reg, u32 v)
{
    ng_bus_write(bus, SBUS + 0x00, 7, 2, NULL);
    ng_bus_write(bus, SBUS + 0x02, reg, 2, NULL);
    ng_bus_write(bus, SBUS + 0x06, v, 2, NULL);
}

static void core(NgMachine *m)
{
    /* mov r0,#0; add r0,r0,#1; add r0,r0,#2; ldr r1,[pc,#4]; b .; nop; .word */
    static const u32 code[] = { 0xE3A00000u, 0xE2800001u, 0xE2800002u, 0xE59F1004u, 0xEAFFFFFEu, 0xE1A00000u, 0xFFFFFFFFu };
    static const struct
    {
        const char *spec;
        u32 r0, r1;
    } run[] = {
        { NULL, 3, 0xFFFFFFFFu },
        { "glitch A000004 1 skip", 2, 0xFFFFFFFFu },
        { "glitch A000008 1 code 1", 1, 0xFFFFFFFFu }, /* #2 becomes #0 */
        { "glitch A00000C 1 load 31", 3, 0x7FFFFFFFu },
        { "glitch A000004 2 skip", 3, 0xFFFFFFFFu }, /* it runs only once */
        { "load 0 1000000", 0, 0xFFFFFFFEu },        /* r0: the code loses bit 0 too */
    };
    size_t i, k;
    for (i = 0; i < sizeof run / sizeof run[0]; i++) {
        for (k = 0; k < sizeof code / sizeof code[0]; k++) {
            ng_wr32le(ram + 4 * k, code[k]);
        }
        arm_reset(&m->cpu);
        m->cpu.next_pc = RAM_PA;
        if (run[i].spec) {
            CHECK_EQ(run[i].spec, add(m, run[i].spec), 1);
        }
        arm_run(&m->cpu, 400);
        CHECK_EQ(run[i].spec ? run[i].spec : "no glitch", m->cpu.r[1], run[i].r1);
        if (i < 5) {
            CHECK_EQ(run[i].spec ? run[i].spec : "no glitch", m->cpu.r[0], run[i].r0);
        }
        ng_fault_advance(m);
        CHECK_EQ("glitch: gone once it has happened", m->faults.n, i >= 4);
        ng_fault_clear(m);
    }
    /* about as often as asked for */
    {
        u32 lost = 0;
        ng_wr32le(ram + 0x100, 0xFFFFFFFFu);
        CHECK_EQ("load: rate", add(m, "load 7 10000"), 1);
        for (k = 0; k < 100000; k++) {
            lost += arm_read(&m->cpu, RAM_PA + 0x100, 4, 0) == 0xFFFFFF7Fu;
        }
        CHECK_EQ("load: about 1000 of 100000", lost > 800 && lost < 1200, 1);
        ng_wr32le(ram + 0x100, 0x55u);
        for (k = 0; k < 1000 && arm_read(&m->cpu, RAM_PA + 0x100, 4, 0) == 0x55u; k++) {
        }
        CHECK_EQ("load: a 0 never turns into a 1", k, 1000);
        ng_fault_clear(m);
    }
}

void test_fault(void)
{
    NgMachine *m = (NgMachine *)calloc(1, sizeof *m);
    static const u32 hz = 1000000u;
    u8 *array = (u8 *)malloc(CHIP);
    if (!m || !array) {
        CHECK_EQ("fault: memory", 0, 1);
        free(m);
        free(array);
        return;
    }
    memset(array, 0xFF, CHIP);
    ng_bus_init(&m->bus);
    ng_flash_map(&m->flash[0], &m->bus, "flash0", 0, array, CHIP, 1, 1);
    ng_bus_map(&m->bus, "sdram", RAM_PA, RAM_N, ram, 1, 1, 1);
    m->sdram = ram;
    arm_init(&m->cpu, &m->bus);
    m->model = ng_model(NG_MODEL_NEM4);
    ng_asic_init(&m->asic, &m->bus, &m->cpu);
    ng_flash_set_clock(&m->flash[0], &m->cpu.cycles, &hz);
    specs(m);
    memory(m);
    flash(m);
    core(m);

    /* one-shot, keys and contacts */
    ram[0x20] = 0x10;
    CHECK_EQ("ram: flip", add(m, "ram flip A000020 0") && add(m, "ram flip A000020 4"), 1);
    CHECK_EQ("ram: flipped", ram[0x20], 0x01);
    CHECK_EQ("ram: over at once", m->faults.n, 0);
    CHECK_EQ("fault: used", m->faults.used, 1);
    CHECK_EQ("key: stuck and dead", add(m, "key 5 stuck") && add(m, "key menu dead"), 1);
    ng_machine_set_keys(m, NG_KEY_BIT(NG_KEY_MENU) | NG_KEY_BIT(NG_KEY_1));
    CHECK_EQ("key: what the phone sees", m->asic.keys, NG_KEY_BIT(NG_KEY_5) | NG_KEY_BIT(NG_KEY_1));
    ng_fault_clear(m);
    CHECK_EQ("key: mended", m->asic.keys, NG_KEY_BIT(NG_KEY_MENU) | NG_KEY_BIT(NG_KEY_1));
    CHECK_EQ("card: open", add(m, "card open") && m->asic.mmc.open && add(m, "sim open") && m->asic.sim_open, 1);
    ng_asic_reset(&m->asic);
    ng_fault_apply(m);
    CHECK_EQ("card: still open after a reset", m->asic.mmc.open && m->asic.sim_open, 1);
    ng_fault_clear(m);
    CHECK_EQ("card: closed", !m->asic.mmc.open && !m->asic.sim_open, 1);

    /* the serial bus: UEM register 0x24 (0xC0 at power-on), read and written */
    {
        static const struct
        {
            const char *spec;
            u32 read, written;
        } bus[] = { { "cbus uem low", 0x00, 0xC0 }, { "cbus all high", 0xFF, 0xC0 }, { "cbus zocus low", 0xC0, 0x55 } };
        size_t i;
        for (i = 0; i < sizeof bus / sizeof bus[0]; i++) {
            m->asic.sbus_regs[0x24] = 0xC0;
            CHECK_EQ(bus[i].spec, add(m, bus[i].spec), 1);
            CHECK_EQ(bus[i].spec, sbus_read(&m->bus, 0x24), bus[i].read);
            sbus_write(&m->bus, 0x24, 0x55);
            CHECK_EQ(bus[i].spec, m->asic.sbus_regs[0x24], bus[i].written);
            ng_fault_clear(m);
        }
    }
    m->sdram = NULL;
    ng_flash_free(&m->flash[0]);
    free(array);
    free(m);
}
