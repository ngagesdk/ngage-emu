/* The GDB server's protocol (src/frontend/gdbstub.c) against a small CPU. */
#include "gdbstub.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

typedef struct Out
{
    char buf[4096];
    size_t len;
} Out;

static TestRig rig;
static GdbStub stub;
static Out out;

static void capture(void *ctx, const u8 *data, size_t len)
{
    Out *o = (Out *)ctx;
    if (o->len + len < sizeof o->buf) {
        memcpy(o->buf + o->len, data, len);
        o->len += len;
    }
    o->buf[o->len] = 0;
}

static void put_word(u8 *p, u32 v)
{
    ng_wr32le(p, v);
}

static void setup(void)
{
    memset(&rig, 0, sizeof rig);
    ng_bus_init(&rig.bus);
    ng_bus_map(&rig.bus, "ram", 0, TEST_RAM_SIZE, rig.ram, 1, 1, 1);
    arm_init(&rig.cpu, &rig.bus);
    put_word(rig.ram + 0, 0xE3A00001u);  /* mov r0, #1 */
    put_word(rig.ram + 4, 0xE3A01002u);  /* mov r1, #2 */
    put_word(rig.ram + 8, 0xE3A02003u);  /* mov r2, #3 */
    put_word(rig.ram + 12, 0xEAFFFFFEu); /* b . */
    gdb_init(&stub, &rig.cpu, capture, &out);
    gdb_attach(&stub);
    out.len = 0;
    out.buf[0] = 0;
}

static void packet(const char *data)
{
    char frame[600];
    unsigned sum = 0;
    const char *p;
    for (p = data; *p; p++) {
        sum += (u8)*p;
    }
    snprintf(frame, sizeof frame, "$%s#%02x", data, sum & 0xFFu);
    out.len = 0;
    out.buf[0] = 0;
    gdb_input(&stub, (const u8 *)frame, strlen(frame));
}

static int has(const char *s)
{
    return strstr(out.buf, s) != NULL;
}

/* Runs the CPU the way the host's loop does until it stops. */
static ArmStop run_until_stop(void)
{
    int n;
    for (n = 0; n < 100; n++) {
        ArmStop s = arm_run(&rig.cpu, 100);
        if (s != ARM_STOP_BUDGET) {
            out.len = 0;
            out.buf[0] = 0;
            gdb_stopped(&stub, s);
            return s;
        }
    }
    return ARM_STOP_BUDGET;
}

/* The application's thread at 0x40 with its stack at 0x800, stopped, and
 * vectors for a kernel call and an interrupt. */
static ArmCpu *step_setup(int app)
{
    ArmCpu *c = &rig.cpu;
    setup();
    put_word(rig.ram + 0x08, 0xE1B0F00Eu); /* movs pc, lr */
    put_word(rig.ram + 0x18, 0xE3A08001u); /* mov r8, #1 */
    put_word(rig.ram + 0x1C, 0xE25EF004u); /* subs pc, lr, #4 */
    put_word(rig.ram + 0x40, 0xE3A00001u); /* mov r0, #1 */
    put_word(rig.ram + 0x44, 0xEF000000u); /* swi 0 */
    put_word(rig.ram + 0x48, 0xE3A02003u); /* mov r2, #3 */
    put_word(rig.ram + 0x4C, 0xEAFFFFFEu); /* b . */
    arm_set_cpsr(c, ARM_MODE_USR);
    c->r[13] = 0x800;
    c->next_pc = 0x40;
    c->dbg_app_context = app;
    c->dbg_app_ttb = c->cp15.ttb;
    c->dbg_app_pid = c->cp15.fcse_pid;
    return c;
}

/* The handler does not silence its device, so the test takes the line down
 * once the CPU is in it. */
static void interrupt_now(ArmCpu *c)
{
    arm_set_irq(c, 1);
    CHECK_EQ("gdb: step: the interrupt is taken", arm_run(c, 1), ARM_STOP_BUDGET);
    CHECK_EQ("gdb: step: in the handler", c->cpsr & 0x1Fu, ARM_MODE_IRQ);
    arm_set_irq(c, 0);
}

static void test_steps(void)
{
    ArmCpu *c = step_setup(1);

    /* an interrupt before the instruction */
    packet("s");
    interrupt_now(c);
    CHECK_EQ("gdb: step past an interrupt", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: step past an interrupt: handler ran", c->r[8], 1);
    CHECK_EQ("gdb: step past an interrupt: pc", c->next_pc, 0x44);
    CHECK_EQ("gdb: step past an interrupt: ran", c->r[0], 1);
    CHECK_EQ("gdb: step past an interrupt: mode", c->cpsr & 0x1Fu, ARM_MODE_USR);

    /* a kernel call */
    packet("s");
    CHECK_EQ("gdb: step over a kernel call", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: step over a kernel call: pc", c->next_pc, 0x48);
    CHECK_EQ("gdb: step over a kernel call: mode", c->cpsr & 0x1Fu, ARM_MODE_USR);
    CHECK_EQ("gdb: step over a kernel call: no further", c->r[2], 0);

    /* a kernel call that returns to the caller, as Symbian's do */
    c = step_setup(1);
    put_word(rig.ram + 0x08, 0xE1A00000u); /* mov r0, r0 */
    put_word(rig.ram + 0x0C, 0xE3A0E04Cu); /* mov lr, #0x4C */
    put_word(rig.ram + 0x10, 0xE1B0F00Eu); /* movs pc, lr */
    c->next_pc = 0x44;
    c->r[14] = 0x4C;
    packet("s");
    CHECK_EQ("gdb: step over a call to the caller", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: step over a call to the caller: pc", c->next_pc, 0x4C);
    CHECK_EQ("gdb: step over a call to the caller: mode", c->cpsr & 0x1Fu, ARM_MODE_USR);

    /* another thread at the same address does not end the step ... */
    c = step_setup(1);
    packet("s");
    interrupt_now(c);
    arm_set_cpsr(c, ARM_MODE_USR);
    c->r[13] = 0x900;
    c->next_pc = 0x40;
    put_word(rig.ram + 0x44, 0xEAFFFFFEu); /* b . */
    CHECK_EQ("gdb: step: another thread runs", arm_run(c, 100), ARM_STOP_BUDGET);
    /* ... but a breakpoint stops it */
    arm_bp_add(c, 0x44);
    CHECK_EQ("gdb: step: another thread's breakpoint", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: step: another thread's breakpoint: pc", c->next_pc, 0x44);
    CHECK_EQ("gdb: step: another thread's stack", c->r[13], 0x900);

    /* without an application the whole phone is stepped, handlers included */
    c = step_setup(0);
    arm_set_irq(c, 1);
    packet("s");
    CHECK_EQ("gdb: whole phone: step", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: whole phone: in the handler", c->next_pc, 0x1C);
}

void test_gdb(void)
{
    ArmCpu *c;
    setup();
    c = &rig.cpu;

    packet("?");
    CHECK_EQ("gdb: ack and stop reply", has("+$T05thread:1;#"), 1);
    packet("qOffsets");
    CHECK_EQ("gdb: default offsets", has("$Text=0;Data=0;Bss=0#"), 1);
    stub.text_offset = 0xFFA00000u;
    stub.data_offset = 0xFFFFFF00u;
    packet("qOffsets");
    CHECK_EQ("gdb: application offsets", has("$Text=ffa00000;Data=ffffff00;Bss=ffffff00#"), 1);
    packet("g");
    CHECK_EQ("gdb: g length (ack, $, 136 digits, #xx)", out.len, 1u + 1u + 136u + 3u);
    packet("m0,4");
    CHECK_EQ("gdb: memory read", has("$0100a0e3#"), 1);
    packet("M20,4:deadbeef");
    CHECK_EQ("gdb: memory write", has("$OK#"), 1);
    CHECK_EQ("gdb: memory write landed", rig_word(&rig, 0x20), 0xEFBEADDEu);
    packet("m20,4");
    CHECK_EQ("gdb: memory read back", has("$deadbeef#"), 1);
    packet("m1000000,4");
    CHECK_EQ("gdb: unmapped read is an error", has("$E14#"), 1);
    packet("P1=78563412");
    CHECK_EQ("gdb: register write", c->r[1], 0x12345678u);
    packet("M20,80000000:00");
    CHECK_EQ("gdb: more announced than sent", has("$E01#"), 1);
    packet("Z0");
    CHECK_EQ("gdb: breakpoint without an address", c->nbp, 0);
    packet("p1");
    CHECK_EQ("gdb: register read", has("$78563412#"), 1);

    /* a bad checksum is refused */
    out.len = 0;
    out.buf[0] = 0;
    gdb_input(&stub, (const u8 *)"$g#00", 5);
    CHECK_EQ("gdb: bad checksum", has("-"), 1);

    /* breakpoint, continue, stop */
    packet("Z0,8,4");
    CHECK_EQ("gdb: breakpoint set", has("$OK#"), 1);
    CHECK_EQ("gdb: breakpoint in the CPU", c->nbp, 1);
    packet("c");
    CHECK_EQ("gdb: continue runs the target", gdb_runnable(&stub), 1);
    CHECK_EQ("gdb: stopped at the breakpoint", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: stop reply", has("$T05thread:1;#"), 1);
    CHECK_EQ("gdb: stopped target", gdb_runnable(&stub), 0);
    CHECK_EQ("gdb: pc at the breakpoint", c->next_pc, 8);
    CHECK_EQ("gdb: before the instruction there", c->r[0], 1);
    CHECK_EQ("gdb: not yet run", c->r[2], 0);

    /* step off the breakpoint */
    packet("s");
    CHECK_EQ("gdb: step stops again", run_until_stop(), ARM_STOP_BREAK);
    CHECK_EQ("gdb: step ran one instruction", c->r[2], 3);
    CHECK_EQ("gdb: step pc", c->next_pc, 12);

    /* remove it: the target runs on and Ctrl-C stops it */
    packet("z0,8,4");
    CHECK_EQ("gdb: breakpoint removed", c->nbp, 0);
    packet("c");
    out.len = 0;
    out.buf[0] = 0;
    gdb_input(&stub, (const u8 *)"\x03", 1);
    CHECK_EQ("gdb: Ctrl-C reply", has("$T02thread:1;#"), 1);
    CHECK_EQ("gdb: Ctrl-C stops", gdb_runnable(&stub), 0);

    /* leaving takes the breakpoints along and lets the target run */
    packet("Z0,c,4");
    packet("D");
    CHECK_EQ("gdb: detach clears breakpoints", c->nbp, 0);
    CHECK_EQ("gdb: detach lets it run", gdb_runnable(&stub), 1);

    setup();
    c = &rig.cpu;
    put_word(rig.ram + 0, 0xE1A08008u);
    put_word(rig.ram + 4, 0xE1A09009u);
    put_word(rig.ram + 8, 0xE1A0A00Au);
    put_word(rig.ram + 12, 0xE1A0B00Bu);
    put_word(rig.ram + 16, 0xE12FFF1Eu);
    put_word(rig.ram + 0x80, 0x4E474442u);
    put_word(rig.ram + 0x84, 0xFFE00000u);
    put_word(rig.ram + 0x88, 0x00400000u);
    put_word(rig.ram + 0x8c, 0x00400000u);
    put_word(rig.ram + 0x90, 0x00402000u);
    arm_set_cpsr(c, ARM_MODE_USR);
    c->r[0] = 0x80;
    c->dbg_app_wait = 1;
    CHECK_EQ("gdb: application startup stops", arm_run(c, 100), ARM_STOP_BREAK);
    CHECK_EQ("gdb: application startup pc", c->next_pc, 0);
    CHECK_EQ("gdb: application startup ready", c->dbg_app_ready, 1);
    CHECK_EQ("gdb: application text offset", c->dbg_app_text, 0xFFA00000u);
    CHECK_EQ("gdb: application data offset", c->dbg_app_data, 0xFFFFE000u);
    put_word(rig.ram + 0x20, 0xEAFFFFFEu);
    arm_bp_add(c, 0x20);
    c->next_pc = 0x20;
    c->cp15.fcse_pid = 0x02000000u;
    CHECK_EQ("gdb: other process ignores breakpoint", arm_run(c, 100), ARM_STOP_BUDGET);
    c->cp15.fcse_pid = c->dbg_app_pid;
    CHECK_EQ("gdb: target process hits breakpoint", arm_run(c, 100), ARM_STOP_BREAK);
    packet("c");
    put_word(rig.ram + 0x24, 0xEAFFFFFEu);
    c->next_pc = 0x24;
    CHECK_EQ("gdb: unrelated instructions run", arm_run(c, 100), ARM_STOP_BUDGET);
    CHECK_EQ("gdb: breakpoint skip remains pending", c->dbg_skip, 1);
    c->next_pc = 0x20;
    CHECK_EQ("gdb: continued loop hits breakpoint again", arm_run(c, 100), ARM_STOP_BREAK);

    test_steps();

    setup();
    c = &rig.cpu;
    put_word(rig.ram + 0, 0xE1A08008u);
    put_word(rig.ram + 4, 0xE1A09009u);
    put_word(rig.ram + 8, 0xE1A0A00Au);
    put_word(rig.ram + 12, 0xE1A0B00Bu);
    put_word(rig.ram + 16, 0xE12FFF1Eu);
    put_word(rig.ram + 0x80, 0);
    arm_set_cpsr(c, ARM_MODE_USR);
    c->r[0] = 0x80;
    c->r[14] = 0x20;
    put_word(rig.ram + 0x20, 0xEAFFFFFEu);
    c->dbg_app_wait = 1;
    CHECK_EQ("gdb: invalid marker continues", arm_run(c, 100), ARM_STOP_BUDGET);
    CHECK_EQ("gdb: invalid marker still waits", c->dbg_app_wait, 1);
}
