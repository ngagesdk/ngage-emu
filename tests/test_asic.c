/* Tests for the ASIC's pins and the audio DSP stand-in (asic.c). */
#include <string.h>

#include "arm915t.h"
#include "asic.h"
#include "bus.h"
#include "keys.h"
#include "test.h"

static NgBus a_bus;
static ArmCpu a_cpu;
static NgAsic a_asic;

#define SBUS      0x0C150420u
#define GPIO_IN   0x0C120C04u
#define GPIO_DIR  0x0C120C14u
#define PIN_USB   0x00000200u /* pin 9 */
#define UEM_ADSP  0x30u       /* UEM register 0x10 on the SBUS */
#define ADSP_RUNS 0x0020u
#define TIMER0    0x0C120A00u
#define DPLL_CPU  0x0C149000u

/* adspctrl.ldd takes GPIO pin 9 high for a USB cable: adspserver.exe then
 * tells the system one is attached, which shows the USB icon and keeps the
 * memory card unmounted. With no cable it stays low, also while the audio
 * DSP runs and after it has said it started. */
/* Lets the DPLL lock, which takes under 25 us (650 cycles at 26 MHz). */
static void dpll_wait(void)
{
    a_cpu.cycles += 650u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
}

/* Timer 2 counting down: its ticks over n CPU cycles. */
static u32 timer_ticks(u32 n)
{
    const u32 t2 = TIMER0 + 2 * 0x20;
    u32 was = ng_bus_read(&a_bus, t2 + 0x10, 4, NULL);
    a_cpu.cycles += n;
    return was - ng_bus_read(&a_bus, t2 + 0x10, 4, NULL);
}

/* [DEV] clock.txt: timers 0-4 count at the CPU's clock over bits 15-19 of
 * the clock register + 1, whatever the clock. */
static void test_bus_divider(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    dpll_wait();
    ng_bus_write(&a_bus, TIMER0 + 2 * 0x20 + 0x10, 0x7FFFFFFFu, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 2 * 0x20 + 0x04, 1, 4, NULL);
    CHECK_EQ("bus: stock, 104 / 4", timer_ticks(60000), 15000u);
    ng_bus_write(&a_bus, 0x0C120018u, 0x000F8000u, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120014u, 0x00028000u, 4, NULL);
    CHECK_EQ("bus: 104 / 6", timer_ticks(60000), 10000u);
    CHECK_EQ("bus: the CPU core's tick", a_cpu.mem.tick_fp, 6u * 256u);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2C70u, 2, NULL);
    dpll_wait();
    CHECK_EQ("bus: 156 MHz", a_asic.cpu_hz, 156000000u);
    CHECK_EQ("bus: 156 / 6", timer_ticks(60000), 10000u);
}

/* The ticks a register takes back to back: its access's, one of rest after a
 * read and two after a write (arm915t.c, io_access). */
static u32 reg_ticks(u32 pa, int write)
{
    const NgRegion *r = ng_bus_region(&a_bus, pa);
    return (u32)r->io_ticks(r->io_ctx, pa - r->base, write) + (write ? 2u : 1u);
}

/* [DEV] bus.txt, cpu3.txt and periph.txt at Pulse's clocks. */
static void test_slow_registers(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    dpll_wait();
    CHECK_EQ("bus: timer 0, 104 / 4", reg_ticks(TIMER0, 0), 8);
    CHECK_EQ("bus: DPLL, 104 / 4", reg_ticks(DPLL_CPU, 0), 13);
    CHECK_EQ("bus: chip revision, 104 / 4", reg_ticks(0x0C14B000u, 0), 11);
    CHECK_EQ("bus: MDI, 104 / 4", reg_ticks(0x0C115000u, 0), 13);
    CHECK_EQ("bus: a store above 0x0C130000, 104 / 4", reg_ticks(0x0C150030u, 1), 12);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2BF0u, 2, NULL);
    dpll_wait();
    CHECK_EQ("bus: DPLL, 149.5 / 4", reg_ticks(DPLL_CPU, 0), 12);
    CHECK_EQ("bus: MDI, 149.5 / 4", reg_ticks(0x0C115000u, 0), 13);
    CHECK_EQ("bus: a store, 149.5 / 4", reg_ticks(0x0C150030u, 1), 11);
    ng_bus_write(&a_bus, 0x0C120018u, 0x000F8000u, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120014u, 0x00028000u, 4, NULL);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2C70u, 2, NULL);
    dpll_wait();
    CHECK_EQ("bus: timer 0, 156 / 6", reg_ticks(TIMER0, 0), 8);
    CHECK_EQ("bus: DPLL, 156 / 6", reg_ticks(DPLL_CPU, 0), 11);
    CHECK_EQ("bus: chip revision, 156 / 6", reg_ticks(0x0C14B000u, 0), 10);
    CHECK_EQ("bus: MDI, 156 / 6", reg_ticks(0x0C115000u, 0), 11);
    CHECK_EQ("bus: a store, 156 / 6", reg_ticks(0x0C150030u, 1), 10);
}

/* ng_asic_set_cpu_clock: what the firmware's own writes give then. */
static void test_cpu_clock(void)
{
    u32 hz = 0;
    int i;
    CHECK_EQ("cpu clock: 130, Pulse's value", ng_cpu_dpll(130, &hz), 0x2A70u);
    CHECK_EQ("cpu clock: 130 MHz", hz, 130000000u);
    CHECK_EQ("cpu clock: 136.5", ng_cpu_dpll(136.5, &hz), 0x2AF0u);
    CHECK_EQ("cpu clock: 143", ng_cpu_dpll(143, &hz), 0x2B70u);
    CHECK_EQ("cpu clock: 147.33", ng_cpu_dpll(147.33, &hz), 0x28D0u);
    CHECK_EQ("cpu clock: 149.5", ng_cpu_dpll(149.5, &hz), 0x2BF0u);
    CHECK_EQ("cpu clock: 156", ng_cpu_dpll(156, &hz), 0x2C70u);
    CHECK_EQ("cpu clock: 104, the firmware's", ng_cpu_dpll(104, &hz), 0x2210u);
    CHECK_EQ("cpu clock: too slow", ng_cpu_dpll(51, &hz), 0);
    CHECK_EQ("cpu clock: too fast", ng_cpu_dpll(313, &hz), 0);
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_set_cpu_clock(&a_asic, 0x2C70u);
    ng_asic_reset(&a_asic); /* it stays */
    /* the bootstrap's writes, in either order */
    for (i = 0; i < 2; i++) {
        if (i) {
            ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
        }
        ng_bus_write(&a_bus, 0x0C120018u, 0x180F8000u, 4, NULL);
        ng_bus_write(&a_bus, 0x0C120014u, 0x08018000u, 4, NULL);
        if (!i) {
            ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
        }
        dpll_wait();
        CHECK_EQ("cpu clock: 156 MHz", a_asic.cpu_hz, 156000000u);
        CHECK_EQ("cpu clock: bus at 26", a_cpu.mem.tick_fp, 6u * 256u);
        CHECK_EQ("cpu clock: DPLL reads", ng_bus_read(&a_bus, DPLL_CPU, 2, NULL), 0x2C73u);
    }
    ng_bus_write(&a_bus, TIMER0 + 0x18, 406250u, 4, NULL);
    CHECK_EQ("cpu clock: the tick as it is", a_asic.timer[0].reload, 406250u);
    /* a program that sets its own */
    ng_bus_write(&a_bus, DPLL_CPU, 0x2AF0u, 2, NULL);
    ng_bus_write(&a_bus, 0x0C120018u, 0x180F8000u, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120014u, 0x08018000u, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x18, 531155u, 4, NULL);
    dpll_wait();
    CHECK_EQ("cpu clock: Pulse's", a_asic.cpu_hz, 136500000u);
    CHECK_EQ("cpu clock: Pulse's divider", a_cpu.mem.tick_fp, 4u * 256u);
    CHECK_EQ("cpu clock: Pulse's tick", a_asic.timer[0].reload, 531155u);
    /* 136.5 MHz / 6 = 22.75 MHz: the tick takes 12.5 % fewer counts */
    ng_asic_set_cpu_clock(&a_asic, 0x2AF0u);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    dpll_wait();
    ng_bus_write(&a_bus, TIMER0 + 0x18, 406250u, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x20 + 0x18, 406250u, 4, NULL);
    CHECK_EQ("cpu clock: bus at 22.75", a_cpu.mem.tick_fp, 6u * 256u);
    CHECK_EQ("cpu clock: the tick scaled", a_asic.timer[0].reload, 355469u);
    CHECK_EQ("cpu clock: timer 1 as written", a_asic.timer[1].reload, 406250u);
    ng_asic_set_cpu_clock(&a_asic, 0x2210u);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    dpll_wait();
    CHECK_EQ("cpu clock: 104 MHz", a_asic.cpu_hz, 104000000u);
}

/* [DEV] a read of timer 5 takes 5 of its ticks and ends on one. */
static void test_slow_timer_read(void)
{
    int cyc;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    a_cpu.cycles = 1000; /* 1.26 ticks at 26 MHz */
    a_cpu.insn_cycles = 0;
    (void)ng_bus_read(&a_bus, TIMER0 + 5 * 0x20 + 0x10, 4, NULL);
    cyc = a_cpu.insn_cycles;
    a_cpu.insn_cycles = 0;
    CHECK_EQ("timer 5: a read ends on the 6th tick", (u32)cyc, 6u * 26000000u / 32768u - 1000u);
    (void)ng_bus_read(&a_bus, TIMER0 + 0x10, 4, NULL);
    CHECK_EQ("timer 0: a read does not wait", (u32)a_cpu.insn_cycles, 0u);
}

static void test_dpll_clock_transition(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    CHECK_EQ("dpll reset clock", a_asic.cpu_hz, 26000000u);

    ng_bus_write(&a_bus, DPLL_CPU, 0x2210u, 2, NULL);
    CHECK_EQ("dpll bypassed until it locks", a_asic.cpu_hz, 26000000u);
    CHECK_EQ("dpll reports no lock yet", ng_bus_read(&a_bus, DPLL_CPU, 2, NULL), 0x2212u);
    dpll_wait();
    CHECK_EQ("dpll stock clock", a_asic.cpu_hz, 104000000u);
    CHECK_EQ("dpll reports locked", ng_bus_read(&a_bus, DPLL_CPU, 2, NULL) & 1u, 1u);
    /* as read on a phone: 0x2210 written, 0x2213 read */
    CHECK_EQ("dpll readback as on a phone", ng_bus_read(&a_bus, DPLL_CPU, 2, NULL), 0x2213u);
    CHECK_EQ("clock pair at reset", ng_bus_read(&a_bus, 0x0C120014u, 4, NULL), 0x2A118480u);
    /* the bootstrap's writes, then epbus.dll's for the card's slow and fast
     * clock: +18 clears bits, +14 sets them, both read the register */
    ng_bus_write(&a_bus, 0x0C120018u, 0x180F8000u, 4, NULL);
    CHECK_EQ("clock pair clears", ng_bus_read(&a_bus, 0x0C120014u, 4, NULL), 0x22100480u);
    ng_bus_write(&a_bus, 0x0C120014u, 0x08018000u, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120014u, 0x580u, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120018u, 0x200u, 4, NULL);
    CHECK_EQ("clock pair, card identification", ng_bus_read(&a_bus, 0x0C120018u, 4, NULL), 0x2A118580u);
    ng_bus_write(&a_bus, 0x0C120014u, 0, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120018u, 0x100u, 4, NULL);
    CHECK_EQ("clock pair as on a phone", ng_bus_read(&a_bus, 0x0C120018u, 4, NULL), 0x2A118480u);
    /* ENOS's light sleep: the SDRAM into self-refresh, the processor's clock off */
    CHECK_EQ("sdram awake", (u32)a_bus.sdram_asleep, 0u);
    ng_bus_write(&a_bus, 0x08000004u, 0xBAAA0489u, 4, NULL);
    ng_bus_write(&a_bus, 0x08000004u, 0xBAAA0289u, 4, NULL);
    CHECK_EQ("sdram still awake", (u32)a_bus.sdram_asleep, 0u);
    ng_bus_write(&a_bus, 0x08000004u, 0xBAAA02C9u, 4, NULL);
    CHECK_EQ("sdram asleep", (u32)a_bus.sdram_asleep, 1u);
    CHECK_EQ("sdram says so", ng_bus_read(&a_bus, 0x08000000u, 4, NULL) & 0x800u, 0x800u);
    ng_bus_write(&a_bus, 0x0C120018u, 0x02000000u, 4, NULL);
    CHECK_EQ("the processor waits", (u32)a_asic.cpu->wfi, 1u);
    ng_bus_write(&a_bus, 0x0C120014u, 0x02000000u, 4, NULL);
    a_asic.cpu->wfi = 0;
    ng_bus_write(&a_bus, 0x08000004u, 0xBAAA0289u, 4, NULL);
    ng_bus_write(&a_bus, 0x08000004u, 0xBAAA0589u, 4, NULL);
    CHECK_EQ("sdram awake again", (u32)a_bus.sdram_asleep, 0u);
    ng_bus_write(&a_bus, GPIO_DIR, 0x00800B01u, 4, NULL); /* the phone's directions */
    CHECK_EQ("gpio pin 23 reads high", ng_bus_read(&a_bus, GPIO_IN, 4, NULL) & 0x00800000u, 0x00800000u);
    ng_bus_write(&a_bus, DPLL_CPU, 0x2970u, 2, NULL);
    dpll_wait();
    CHECK_EQ("dpll Pulse 117 MHz", a_asic.cpu_hz, 117000000u);

    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, TIMER0 + 0x04, 2, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x18, 26000, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x10, 26000, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 5 * 0x20 + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 5 * 0x20 + 0x10, 100000, 4, NULL);
    a_cpu.cycles = 13000;
    ng_bus_write(&a_bus, DPLL_CPU, 0x2A70u, 2, NULL);

    CHECK_EQ("dpll transition accounted", a_asic.timer[0].counter, 26000u - 13000u / 4u);
    CHECK_EQ("dpll: its lock comes next", ng_asic_next_event(&a_asic), 13000u + 24u * 26u);
    a_cpu.cycles = 13624;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("dpll Pulse 130 MHz", a_asic.cpu_hz, 130000000u);
    /* 13624 cycles are 17.17 ticks of 32768 Hz: the rest at the new rate */
    CHECK_EQ("frame phase rebased", (u32)a_asic.frame_frac, (13624u * 32768u - 17u * 26000000u) * 5u);
    CHECK_EQ("slow timer counted on", a_asic.timer[5].counter, 100000u - 17u);
    /* 22594 ticks to 0 and one more to the underflow, at 4 cycles a tick */
    a_asic.timer[5].mode = 0;
    CHECK_EQ("timer event at the new rate", ng_asic_next_event(&a_asic) <= 13624u + 22595u * 4u, 1);
}

static u32 clocks_read(u32 off) { return ng_bus_read(&a_bus, 0x0C120000u + off, 4, NULL); }
static void clocks_write(u32 off, u32 v) { ng_bus_write(&a_bus, 0x0C120000u + off, v, 4, NULL); }

/* ENOS's deep sleep: the clocks given up one after the other, and the slow
 * timer's interrupt after 100 ticks. */
static void test_deep_sleep(void)
{
    const u32 slow = TIMER0 + 5 * 0x20;
    u64 before;
    u32 fast;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    a_cpu.wfi = 0;
    ng_asic_reset(&a_asic);
    ng_asic_boot_state(&a_asic);
    dpll_wait();
    CHECK_EQ("deep sleep: all clocks run", clocks_read(0x20) & 0x1C000000u, 0x1C000000u);
    ng_bus_write(&a_bus, TIMER0 + 0x10, 0x7FFFFFFFu, 4, NULL);
    ng_bus_write(&a_bus, TIMER0 + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, slow + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, slow + 0x10, 100, 4, NULL);
    clocks_write(0x108, 0x20);
    clocks_write(0x08, 1);
    clocks_write(0x08, 2);
    clocks_write(0x04, 0x80);
    CHECK_EQ("deep sleep: the DPLL's clock is given up", clocks_read(0x20) & 0x1C000000u, 0x14000000u);
    clocks_write(0x08, 4);
    clocks_write(0x08, 0x408);
    CHECK_EQ("deep sleep: and the one before it", clocks_read(0x20) & 0x1C000000u, 0x10000000u);
    fast = ng_bus_read(&a_bus, TIMER0 + 0x10, 4, NULL);
    before = a_asic.clock32k;
    clocks_write(0x18, 0x22100000u);
    CHECK_EQ("deep sleep: the processor waits", (u32)a_cpu.wfi, 1u);
    CHECK_EQ("deep sleep: without the oscillator", clocks_read(0x20) & 0x1C000000u, 0u);
    a_cpu.cycles += a_asic.cpu_hz / 32768u * 50u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("deep sleep: it goes on", (u32)a_asic.osc_off, 1u);
    CHECK_EQ("deep sleep: the fast timer stands still", a_asic.timer[0].counter, fast);
    a_cpu.cycles = ng_asic_next_event(&a_asic);
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("deep sleep: the slow one ends it", (u32)a_asic.osc_off, 0u);
    CHECK_EQ("deep sleep: after its ticks", (u32)(a_asic.clock32k - before) - 100u <= 1u, 1);
    CHECK_EQ("deep sleep: counted", (u32)(a_asic.osc_ticks - (a_asic.clock32k - before)) + 1u <= 1u, 1);
    clocks_write(0x04, 0x408);
    clocks_write(0x04, 4);
    clocks_write(0x14, 0x22100000u);
    CHECK_EQ("deep sleep: the clock is back", clocks_read(0x20) & 0x1C000000u, 0x14000000u);
    CHECK_EQ("deep sleep: the DPLL is held", (u32)(a_asic.dpll_lock_at != 0), 0u);
    clocks_write(0x08, 0x80);
    CHECK_EQ("deep sleep: at the oscillator's rate", a_asic.cpu_hz, 26000000u);
    dpll_wait();
    CHECK_EQ("deep sleep: and at the DPLL's", a_asic.cpu_hz, 104000000u);
    clocks_write(0x04, 3);
    CHECK_EQ("deep sleep: all clocks are back", clocks_read(0x20) & 0x1C000000u, 0x1C000000u);
    CHECK_EQ("deep sleep: nothing was in the way", a_asic.osc_misuses, 0u);
    a_cpu.wfi = 0;

    /* The frame counter's compare value and the radio's time */
    ng_bus_write(&a_bus, 0x0C150100u, 0x180u, 2, NULL);
    ng_bus_write(&a_bus, 0x0C150118u, ng_bus_read(&a_bus, 0x0C150116u, 2, NULL) + 3u, 2, NULL);
    a_cpu.cycles += a_asic.cpu_hz / 205u * 2u;
    CHECK_EQ("frames: not yet", ng_bus_read(&a_bus, 0x0C150100u, 2, NULL) & 0x180u, 0u);
    a_cpu.cycles += a_asic.cpu_hz / 205u * 2u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("frames: the compare value", ng_bus_read(&a_bus, 0x0C150100u, 2, NULL) & 0x180u, 0x80u);
    CHECK_EQ("radio: its round", ng_bus_read(&a_bus, 0x0C150040u, 2, NULL), 512u * 8u);
    a_cpu.cycles = (u64)a_asic.cpu_hz * 235u / 100u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("radio: near its end", ng_bus_read(&a_bus, 0x0C150038u, 2, NULL) > 500u * 8u, 1);
    CHECK_EQ("radio: not over", ng_bus_read(&a_bus, 0x0C150100u, 2, NULL) & 0x100u, 0u);
    a_cpu.cycles += a_asic.cpu_hz / 50u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("radio: the next one", ng_bus_read(&a_bus, 0x0C150100u, 2, NULL) & 0x100u, 0x100u);
}

/* As ngbench measured timers 2 and 3 on a phone, with one tick a cycle. */
static void test_timer_modes(void)
{
    const u32 t2 = TIMER0 + 2 * 0x20;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, 0x0C120018u, 0x000F8000u, 4, NULL); /* the bus at the CPU's clock */
    CHECK_EQ("timer: +00", ng_bus_read(&a_bus, t2, 4, NULL), 0x64u);
    ng_bus_write(&a_bus, t2 + 0x04, 0xFF, 4, NULL);
    CHECK_EQ("timer: mode is 2 bits", ng_bus_read(&a_bus, t2 + 0x04, 4, NULL), 3u);
    ng_bus_write(&a_bus, t2 + 0x0C, 0xFFFFFFFFu, 4, NULL);
    CHECK_EQ("timer: prescaler is 12 bits", ng_bus_read(&a_bus, t2 + 0x0C, 4, NULL), 0xFFFu);
    ng_bus_write(&a_bus, t2 + 0x08, 0xFFFFFFFFu, 4, NULL);
    CHECK_EQ("timer: writing 1 serves it", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    CHECK_EQ("timer: and raises its source", a_asic.source[0] & 4u, 4u);
    ng_bus_write(&a_bus, t2 + 0x04, 0, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x08, 0, 4, NULL);
    CHECK_EQ("timer: 0 does nothing while it is stopped", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    ng_bus_write(&a_bus, t2 + 0x10, 1000, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x04, 1, 4, NULL);
    CHECK_EQ("timer: started in mode 1 it is not served", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 0u);
    ng_bus_write(&a_bus, t2 + 0x08, 1, 4, NULL);
    CHECK_EQ("timer: nor by a 1 written then", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 0u);
    ng_bus_write(&a_bus, t2 + 0x04, 2, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x08, 1, 4, NULL);
    CHECK_EQ("timer: 1 serves it in mode 2", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    ng_bus_write(&a_bus, t2 + 0x08, 0, 4, NULL);
    CHECK_EQ("timer: 0 takes both away", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL) | (a_asic.source[0] & 4u), 0u);

    /* mode 2: 1000 ticks to 0, then periods of reload + 1 */
    ng_bus_write(&a_bus, t2 + 0x0C, 0, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x18, 500, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x10, 1000, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x04, 2, 4, NULL);
    a_cpu.cycles += 1000;
    CHECK_EQ("timer: mode 2 shows 0", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), 0u);
    CHECK_EQ("timer: not served yet", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 0u);
    a_cpu.cycles += 1;
    CHECK_EQ("timer: then the reload", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), 500u);
    CHECK_EQ("timer: served by the timer at the underflow", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    a_cpu.cycles += 2054;
    CHECK_EQ("timer: periods of 501", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), 450u);

    ng_bus_write(&a_bus, t2 + 0x08, 0, 4, NULL);
    CHECK_EQ("timer: writing 0 in mode 2", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 0u);

    /* mode 1 counts through 0; writing the counter clears served */
    ng_bus_write(&a_bus, t2 + 0x10, 1000, 4, NULL);
    CHECK_EQ("timer: a counter write clears served", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 0u);
    ng_bus_write(&a_bus, t2 + 0x04, 1, 4, NULL);
    a_cpu.cycles += 2055;
    CHECK_EQ("timer: mode 1 goes below 0", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), (u32)-1055);
    CHECK_EQ("timer: mode 1 served", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    ng_bus_write(&a_bus, t2 + 0x08, 0, 4, NULL);
    CHECK_EQ("timer: 0 does nothing below 0 in mode 1", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);

    /* mode 0 holds, and a counter write then leaves served; the prescaler
     * divides by its value + 1 */
    ng_bus_write(&a_bus, t2 + 0x04, 0, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x10, 100000, 4, NULL);
    CHECK_EQ("timer: stopped, the counter write leaves served", ng_bus_read(&a_bus, t2 + 0x08, 4, NULL), 1u);
    a_cpu.cycles += 5000;
    CHECK_EQ("timer: mode 0 holds", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), 100000u);
    ng_bus_write(&a_bus, t2 + 0x0C, 3, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x04, 1, 4, NULL);
    a_cpu.cycles += 4002;
    CHECK_EQ("timer: prescaler 3", ng_bus_read(&a_bus, t2 + 0x10, 4, NULL), 99000u);
}

static void test_usb_pin(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    ng_bus_write(&a_bus, GPIO_DIR, PIN_USB, 4, NULL);
    CHECK_EQ("usb: no cable", ng_bus_read(&a_bus, GPIO_IN, 4, NULL) & PIN_USB, 0);

    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL); /* 16 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, UEM_ADSP, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, ADSP_RUNS, 2, NULL);
    CHECK_EQ("usb: audio DSP runs", a_asic.adsp_on, 1);
    a_cpu.cycles += 2000000000u;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("usb: the stand-in has started", a_asic.adsp_boot_at == 0 && a_asic.adsp_out_len > 0, 1);
    CHECK_EQ("usb: still no cable", ng_bus_read(&a_bus, GPIO_IN, 4, NULL) & PIN_USB, 0);
}

static u32 sbus_read16(u32 reg)
{
    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL); /* 16 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, 0x100u | reg, 2, NULL);
    return ng_bus_read(&a_bus, SBUS + 0x06, 2, NULL);
}

/* ENOS reads the IMEI from UEM registers 0x1B-0x1E, high byte first; what
 * it writes to 0x1B (the EAR_DATA loop-back) does not change that. */
static void test_uem_imei(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_asic.imei = "490154203237518";
    ng_asic_reset(&a_asic);
    CHECK_EQ("imei: kept through reset", a_asic.imei != NULL, 1);
    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x02, 0x3Bu, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, 0x0468u, 2, NULL);
    CHECK_EQ("imei: UEM 0x1B", sbus_read16(0x3Bu), 0x4A09u);
    CHECK_EQ("imei: UEM 0x1C", sbus_read16(0x3Cu), 0x5124u);
    CHECK_EQ("imei: UEM 0x1D", sbus_read16(0x3Du), 0x3032u);
    CHECK_EQ("imei: UEM 0x1E", sbus_read16(0x3Eu), 0x57F1u);
    CHECK_EQ("imei: the loop-back write is kept", a_asic.sbus_regs[0x3B], 0x0468u);
    a_asic.imei = NULL;
}

/* The UEM's watchdog: 32 units of 1.13 s from reset (36.2 s), then the
 * units last written to UEM register 0x12 in an 8-bit frame (ENOS writes
 * 0x20 every 2.9 s), which can only shorten the time until the sequence on
 * UEM register 0x16; when it runs out the UEM switches the phone off, a
 * write of 0 does so at once, and so does any 16-bit frame. */
static void uem_write8(u32 reg, u32 v)
{
    ng_bus_write(&a_bus, SBUS + 0x00, 7, 2, NULL); /* 8 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, reg, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, v, 2, NULL);
}

static void uem_write16(u32 reg, u32 v)
{
    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL); /* 16 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, reg, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, v, 2, NULL);
}

static void advance_s(u32 s)
{
    a_cpu.cycles += (u64)a_asic.cpu_hz * s;
    ng_asic_advance(&a_asic, a_cpu.cycles);
}

static void test_uem_watchdog(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    advance_s(36);
    CHECK_EQ("watchdog: on at 36 s", a_asic.power_off, 0);
    advance_s(1);
    CHECK_EQ("watchdog: off at 37 s without a write", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    advance_s(31);
    uem_write8(0x32u, 0x20u);
    advance_s(6);
    CHECK_EQ("watchdog: a write alone does not start it again", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    uem_write8(0x32u, 2u);
    advance_s(2);
    uem_write8(0x32u, 2u);
    advance_s(1);
    CHECK_EQ("watchdog: 2 units run from the first write", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    uem_write16(0x36u, 0xAAAAu);
    uem_write16(0x36u, 0x0000u);
    uem_write16(0x36u, 0xFFFFu);
    advance_s(31);
    uem_write8(0x32u, 0x20u);
    advance_s(36);
    CHECK_EQ("watchdog: a write starts it again", a_asic.power_off, 0);
    advance_s(1);
    CHECK_EQ("watchdog: off 36.2 s after the last write", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    uem_write8(0x32u, 10u);
    advance_s(11);
    CHECK_EQ("watchdog: 10 units are 11.3 s", a_asic.power_off, 0);
    advance_s(1);
    CHECK_EQ("watchdog: off after 10 units", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    uem_write16(0x32u, 0x20u);
    CHECK_EQ("watchdog: a 16-bit frame switches off at once", a_asic.power_off, 1);

    ng_asic_reset(&a_asic);
    CHECK_EQ("watchdog: on again after reset", a_asic.power_off, 0);
    uem_write8(0x32u, 0);
    advance_s(1);
    CHECK_EQ("watchdog: 0 switches off at once", a_asic.power_off, 1);
}

/* The ASIC's own watchdog restarts the phone, once the software uses it. */
static void test_asic_watchdog(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    advance_s(20);
    CHECK_EQ("ASIC watchdog: off until the first write", a_asic.restart, 0);
    ng_bus_write(&a_bus, 0x0C150006u, 0x28u, 2, NULL);
    advance_s(6);
    CHECK_EQ("ASIC watchdog: 0x28 lasts 6 s", a_asic.restart, 0);
    ng_bus_write(&a_bus, 0x0C150006u, 0x28u, 2, NULL);
    advance_s(6);
    CHECK_EQ("ASIC watchdog: a write starts it again", a_asic.restart, 0);
    advance_s(4);
    CHECK_EQ("ASIC watchdog: the phone restarts", a_asic.restart, 1);
    CHECK_EQ("ASIC watchdog: with a cause of its own", a_asic.reset_cause, 2);
    ng_asic_reset(&a_asic);
    CHECK_EQ("ASIC watchdog: the restart is over", a_asic.restart, 0);
    advance_s(20);
    CHECK_EQ("ASIC watchdog: off again after it", a_asic.restart, 0);
}

static void lcd_word(u32 config, u32 v)
{
    ng_bus_write(&a_bus, 0x0C121200u, config, 4, NULL);
    ng_bus_write(&a_bus, 0x0C121208u, v, 4, NULL);
}

/* One red word in row 5; words: how many of the row's two parameter words. */
static void lcd_row(int words)
{
    lcd_word(0x09200000u, 0x15);
    lcd_word(0x09240003u, 0x0B100002u);
    lcd_word(0x09240003u, 0);
    lcd_word(0x09200000u, 0x75);
    lcd_word(0x09240003u, 0x00600005u);
    if (words == 2) {
        lcd_word(0x09240003u, 0);
    }
    lcd_word(0x09200000u, 0x5C);
    lcd_word(0x89240107u, 0x0F000F00u);
}

/* The NEM-4's panel takes a picture only over connected lines and after a
 * whole window, as a phone's does. */
static void test_lcd_needs(void)
{
    static u16 screen[176 * 208];
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_asic.lcd_fb = screen;
    a_asic.lcd_pixels = sizeof screen / sizeof screen[0];
    ng_asic_reset(&a_asic);
    memset(screen, 0, sizeof screen);
    ng_bus_write(&a_bus, 0x0C14F008u, 0x0212u, 2, NULL);
    ng_bus_write(&a_bus, 0x0C14F010u, 0, 2, NULL);
    ng_bus_write(&a_bus, 0x0C14F018u, 0x1DEDu, 2, NULL);
    lcd_row(2);
    CHECK_EQ("LCD: nothing arrives without its lines", screen[5 * 176], 0);
    ng_bus_write(&a_bus, 0x0C14F010u, 0x0050u, 2, NULL);
    ng_bus_write(&a_bus, 0x0C14F018u, 0x3DEDu, 2, NULL);
    lcd_row(1);
    CHECK_EQ("LCD: no picture after half a window", screen[5 * 176], 0);
    lcd_row(2);
    CHECK_EQ("LCD: a picture after a whole one", screen[5 * 176], 0x0F00);
    a_asic.lcd_fb = NULL;
    a_asic.lcd_pixels = 0;
}

/* The UEM ADC: the channel field (bits 11-15 of 0x39) is UEM channel x 2
 * + 1; channel 6 is the BSI, which --bsi sets (5-49: a service jig). */
static u32 adc_start(u32 field)
{
    ng_bus_write(&a_bus, SBUS + 0x00, 15, 2, NULL); /* 16 bits */
    ng_bus_write(&a_bus, SBUS + 0x02, 0x39u, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, field << 11, 2, NULL);
    return sbus_read16(0x3Au);
}

static u32 adc_read(u32 field)
{
    u32 v;
    (void)adc_start(field);
    a_cpu.cycles += (u64)a_asic.cpu_hz / 1000000u * 36u; /* when ENOS reads it, once */
    v = sbus_read16(0x3Au);
    CHECK_EQ("adc: result ready", v >> 13, 1u);
    return v & 0x1FFFu;
}

static void test_uem_adc(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    CHECK_EQ("adc: nothing right after the start", adc_start(13u), 0u);
    a_cpu.cycles += (u64)a_asic.cpu_hz / 1000000u * 27u;
    CHECK_EQ("adc: nor 27 us later", sbus_read16(0x3Au), 0u);
    CHECK_EQ("adc: BSI of a Nokia battery", adc_read(13u), 461u);
    CHECK_EQ("adc: VBAT 3.9 V", adc_read(25u), 0x28Au);
    ng_bus_write(&a_bus, SBUS + 0x02, 0x29u, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, 8, 2, NULL);
    (void)adc_read(24u);
    CHECK_EQ("adc: no VBAT with 8 in register 9", adc_read(25u), 13u);
    ng_bus_write(&a_bus, SBUS + 0x02, 0x29u, 2, NULL);
    ng_bus_write(&a_bus, SBUS + 0x06, 0, 2, NULL);
    CHECK_EQ("adc: nor in the first conversion after 0", adc_read(25u), 13u);
    CHECK_EQ("adc: VBAT from the second on", adc_read(25u), 0x28Au);
    CHECK_EQ("adc: UEM 1 as a phone read it", adc_read(3u), 288u);
    CHECK_EQ("adc: an even field reads 0", adc_read(20u), 0u);
    a_asic.sense.adc[NG_ADC_BSI] = 14u;
    CHECK_EQ("adc: BSI of a service jig", adc_read(13u), 14u);
}

/* The UEM's charge control: 0x0D bit 3 runs it, bit 1 opens the switch, bit 0
 * makes the pulses one a second, each with an interrupt (0x15 bit 5); 0x0E is
 * their length, and at 32 a second the time the switch is open. */
#define GROUP2 0x0C150100u

static void advance_ms(u32 ms)
{
    a_cpu.cycles += (u64)(a_asic.cpu_hz / 1000u) * ms;
    ng_asic_advance(&a_asic, a_cpu.cycles);
}

static void test_charging(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    advance_ms(10);
    CHECK_EQ("charger: none", sbus_read16(0x3Fu) & 8u, 0);
    a_asic.sense.charger = 1;
    advance_ms(1);
    CHECK_EQ("charger: seen", sbus_read16(0x3Fu) & 8u, 8u);
    CHECK_EQ("charger: told", sbus_read16(0x35u), 0x10u);
    CHECK_EQ("charger: interrupt", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0x8000u);
    uem_write16(0x35u, 0x10u);
    CHECK_EQ("charger: acknowledged", sbus_read16(0x35u), 0);
    CHECK_EQ("charger: no interrupt", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0);
    CHECK_EQ("charge switch: open", a_asic.sense.charge_switch, 0);

    uem_write16(0x2Eu, 1u);
    uem_write16(0x2Du, 8u);
    advance_ms(1);
    CHECK_EQ("charge switch: closed but for 1 of 256", a_asic.sense.charge_switch, NG_CHARGE_ON - 1);
    uem_write16(0x2Du, 0x0Au);
    advance_ms(1);
    CHECK_EQ("charge switch: switched off", a_asic.sense.charge_switch, 0);

    uem_write16(0x2Eu, 64u); /* a quarter of a second */
    uem_write16(0x2Du, 9u);
    advance_ms(200);
    CHECK_EQ("slow pulse: closed", a_asic.sense.charge_switch, NG_CHARGE_ON);
    CHECK_EQ("slow pulse: the first says nothing", sbus_read16(0x35u), 0);
    advance_ms(100);
    CHECK_EQ("slow pulse: open", a_asic.sense.charge_switch, 0);
    uem_write16(0x36u, 0x20u);
    advance_ms(800);
    CHECK_EQ("slow pulse: closed again", a_asic.sense.charge_switch, NG_CHARGE_ON);
    CHECK_EQ("slow pulse: told", sbus_read16(0x35u), 0x20u);
    CHECK_EQ("slow pulse: masked", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0);
    uem_write16(0x36u, 0);
    CHECK_EQ("slow pulse: let through", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0x8000u);
}

/* The power key: 0x1F bit 1 while it is held, and an interrupt (0x15 bit 9)
 * when it goes down, not when it comes up. */
static void test_power_key(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    advance_ms(2000); /* past the press that switched the phone on */
    CHECK_EQ("power key: up", sbus_read16(0x3Fu) & 2u, 0);
    CHECK_EQ("power key: nothing told", sbus_read16(0x35u), 0);
    ng_asic_set_keys(&a_asic, NG_KEY_BIT(NG_KEY_POWER));
    CHECK_EQ("power key: down", sbus_read16(0x3Fu) & 2u, 2u);
    CHECK_EQ("power key: told", sbus_read16(0x35u), 0x200u);
    CHECK_EQ("power key: interrupt", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0x8000u);
    uem_write16(0x36u, 0x200u);
    CHECK_EQ("power key: masked", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0);
    uem_write16(0x35u, 0x200u);
    ng_asic_set_keys(&a_asic, NG_KEY_BIT(NG_KEY_POWER) | NG_KEY_BIT(NG_KEY_1));
    CHECK_EQ("power key: another key says nothing", sbus_read16(0x35u), 0);
    ng_asic_set_keys(&a_asic, 0);
    uem_write16(0x36u, 0);
    CHECK_EQ("power key: up again", sbus_read16(0x3Fu) & 2u, 0);
    CHECK_EQ("power key: letting go says nothing", sbus_read16(0x35u), 0);
    CHECK_EQ("power key: no interrupt", ng_bus_read(&a_bus, GROUP2, 2, NULL) & 0x8000u, 0);
}

/* The current sensor: 50 ms a step, and an interrupt with each result. */
#define INTC_ENABLE1  0x0C120148u
#define INTC_PENDING1 0x0C120150u

static void test_zocus(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    CHECK_EQ("zocus: length as on a phone", sbus_read16(0x8Du), 0x1300u);
    CHECK_EQ("zocus: result as on a phone", sbus_read16(0x8Eu), 0x8B64u);
    ng_bus_write(&a_bus, INTC_ENABLE1, 0x4000u, 4, NULL);
    uem_write16(0x8Du, 19u);
    uem_write16(0x85u, 0);
    uem_write16(0x81u, 0xFFFFu);
    advance_ms(2000);
    CHECK_EQ("zocus: stopped", sbus_read16(0x81u), 0);
    uem_write16(0x85u, 4u);
    advance_ms(990);
    CHECK_EQ("zocus: under way", sbus_read16(0x81u), 0);
    advance_ms(20);
    CHECK_EQ("zocus: done", sbus_read16(0x81u), 0x40u);
    CHECK_EQ("zocus: 20 steps of 2 x 795 - 1437", sbus_read16(0x8Eu), 0x7FFFu + 20u * 153u);
    CHECK_EQ("zocus: of this length", sbus_read16(0x8Du), 0x1313u);
    CHECK_EQ("zocus: interrupt", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0x4000u);
    uem_write16(0x82u, 0xFFFFu);
    CHECK_EQ("zocus: masked", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0);
    uem_write16(0x82u, 0);
    CHECK_EQ("zocus: let through", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0x4000u);
    uem_write16(0x81u, 0x40u);
    ng_bus_write(&a_bus, INTC_PENDING1, 0x4000u, 4, NULL);
    CHECK_EQ("zocus: acknowledged", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0);
    advance_ms(1000);
    CHECK_EQ("zocus: goes on", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0x4000u);
    a_asic.sbus_fault[4] = 1;
    advance_ms(100);
    CHECK_EQ("zocus: a dead one is silent", ng_bus_read(&a_bus, INTC_PENDING1, 4, NULL), 0);
}

/* The FBUS service port: a half word goes out high byte first and its end
 * raises bit 1 of group 1; a byte from outside raises bit 0. */
#define FBUS_PORT 0x0C150500u
#define GROUP1    0x0C1500BAu
static u8 fbus_got[8];
static unsigned fbus_got_n;

static void fbus_sink(void *ctx, u8 c)
{
    (void)ctx;
    if (fbus_got_n < sizeof fbus_got) {
        fbus_got[fbus_got_n++] = c;
    }
}

static void advance_us(u32 us)
{
    a_cpu.cycles += (u64)a_asic.cpu_hz / 1000000u * us;
    ng_asic_advance(&a_asic, a_cpu.cycles);
}

static void test_fbus(void)
{
    static const u8 in[2] = { 0x1Eu, 0xA5u };
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    a_asic.fbus_out = fbus_sink;
    fbus_got_n = 0;
    a_asic.clkmode = 0x20u;                              /* the 2.43 MHz table */
    ng_bus_write(&a_bus, FBUS_PORT + 0x08, 21, 2, NULL); /* 115.7 kbaud: 86.4 us a byte */
    ng_bus_write(&a_bus, FBUS_PORT + 0x00, 0x551Eu, 2, NULL);
    CHECK_EQ("fbus: two bytes sent", fbus_got_n, 2);
    CHECK_EQ("fbus: the high byte first", fbus_got[0], 0x55);
    CHECK_EQ("fbus: then the low byte", fbus_got[1], 0x1E);
    CHECK_EQ("fbus: busy while sending", ng_bus_read(&a_bus, FBUS_PORT + 0x04, 2, NULL) & 0x100u, 0);
    advance_us(165);
    CHECK_EQ("fbus: still sending", ng_bus_read(&a_bus, GROUP1, 2, NULL) & 7u, 0);
    advance_us(15);
    CHECK_EQ("fbus: half word sent", ng_bus_read(&a_bus, GROUP1, 2, NULL) & 7u, 2);
    CHECK_EQ("fbus: free again", ng_bus_read(&a_bus, FBUS_PORT + 0x04, 2, NULL) & 0x100u, 0x100u);
    ng_bus_write(&a_bus, GROUP1, 2, 2, NULL);

    CHECK_EQ("fbus: bytes taken", ng_asic_fbus_put(&a_asic, in, 2), 2);
    advance_us(90);
    CHECK_EQ("fbus: byte received", ng_bus_read(&a_bus, GROUP1, 2, NULL) & 7u, 1);
    CHECK_EQ("fbus: the byte", ng_bus_read(&a_bus, FBUS_PORT + 0x02, 2, NULL) >> 8, 0x1E);
    ng_bus_write(&a_bus, GROUP1, 1, 2, NULL);
    advance_us(90);
    CHECK_EQ("fbus: the next byte", ng_bus_read(&a_bus, FBUS_PORT + 0x02, 2, NULL) >> 8, 0xA5);
    ng_bus_write(&a_bus, GROUP1, 1, 2, NULL);

    ng_bus_write(&a_bus, 0x0C15004Cu, 0x10, 2, NULL);
    ng_asic_fbus_put(&a_asic, in, 1);
    CHECK_EQ("fbus: the line wakes a sleeping port", ng_bus_read(&a_bus, GROUP1, 2, NULL) & 7u, 4);
    a_asic.fbus_out = NULL;
}

/* The reset register says after a reset what caused it, 0 after power-on. */
static void test_reset_cause(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    CHECK_EQ("reset cause: power-on", ng_bus_read(&a_bus, 0x0C150000u, 2, NULL), 0);
    ng_bus_write(&a_bus, 0x0C150000u, 8, 2, NULL);
    CHECK_EQ("reset cause: the write resets the phone", a_cpu.stop, ARM_STOP_RESET);
    ng_asic_reset(&a_asic);
    CHECK_EQ("reset cause: kept", ng_bus_read(&a_bus, 0x0C150000u, 2, NULL), 8);
    a_cpu.stop = ARM_STOP_NONE;
}

/* Reading +14 of the interrupt controller only looks: ENOS's idle loop does
 * so with interrupts masked. A timer's next deadline and the start of a DMA
 * channel take the source away. */
static void test_intc_ack(void)
{
    const u32 intc = 0x0C120100u, t1 = TIMER0 + 0x20, dma0 = 0x0C120300u;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    a_cpu.cycles = 0;
    ng_bus_write(&a_bus, intc + 0x08, 2, 4, NULL);
    ng_bus_write(&a_bus, t1 + 0x10, 10, 4, NULL);
    ng_bus_write(&a_bus, t1 + 0x04, 1, 4, NULL);
    a_cpu.cycles = 1000;
    ng_asic_advance(&a_asic, a_cpu.cycles);
    CHECK_EQ("intc: the timer's number", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 2);
    CHECK_EQ("intc: reading it leaves it", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 2);
    ng_bus_write(&a_bus, t1 + 0x08, 0, 4, NULL);
    CHECK_EQ("intc: 0 to +08 does not take it in mode 1", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 2);
    ng_bus_write(&a_bus, t1 + 0x10, 100000, 4, NULL);
    CHECK_EQ("intc: a new count does", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 0);
    ng_bus_write(&a_bus, intc + 0x08, 0x40, 4, NULL);
    CHECK_EQ("intc: DMA channel 0's number, idle", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 7);
    CHECK_EQ("intc: reading it leaves it too", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 7);
    ng_bus_write(&a_bus, dma0 + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, dma0 + 0x08, 0, 4, NULL);
    CHECK_EQ("intc: 0 to the channel's +08 leaves it", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 7);
    ng_bus_write(&a_bus, dma0 + 0x08, 2, 4, NULL);
    CHECK_EQ("intc: a start takes it", ng_bus_read(&a_bus, intc + 0x14, 4, NULL), 0);
}

/* A write that starts something ending before the CPU's run does ends the
 * run, so that the end and its interrupt come on time. */
static void test_run_cut(void)
{
    const u32 t2 = TIMER0 + 2 * 0x20, dma5 = 0x0C120300u + 5 * 0x40;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    a_cpu.cycles = 0;
    a_cpu.stop = ARM_STOP_NONE;
    a_asic.run_end = 700; /* before the frame counter's next tick */
    ng_bus_write(&a_bus, t2 + 0x10, 1000, 4, NULL);
    ng_bus_write(&a_bus, t2 + 0x04, 1, 4, NULL);
    CHECK_EQ("run: a timer ending later leaves it", a_cpu.stop, ARM_STOP_NONE);
    ng_bus_write(&a_bus, t2 + 0x10, 100, 4, NULL);
    CHECK_EQ("run: a timer ending sooner cuts it", a_cpu.stop, ARM_STOP_BUDGET);
    ng_bus_write(&a_bus, t2 + 0x04, 0, 4, NULL);
    a_cpu.stop = ARM_STOP_NONE;
    ng_bus_write(&a_bus, dma5 + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, dma5 + 0x2C, 3, 4, NULL);
    CHECK_EQ("run: a DMA count leaves it", a_cpu.stop, ARM_STOP_NONE);
    ng_bus_write(&a_bus, dma5 + 0x08, 1, 4, NULL);
    CHECK_EQ("run: a DMA start cuts it", a_cpu.stop, ARM_STOP_BUDGET);
    a_cpu.stop = ARM_STOP_NONE;
}

#define DMA_TEST_SRC 0x0A000000u
#define DMA_TEST_DST 0x0A000400u
static u8 dma_ram[0x1000];

/* A DMA channel does what ngbench's dma3.txt saw one do on a phone. */
static void dma_start(u32 ch, u32 src_step, u32 dst_step, u32 src_bits, u32 dst_bits, u32 count, u32 start)
{
    u32 i;
    for (i = 0; i < 0x100; i += 4) {
        ng_bus_write(&a_bus, DMA_TEST_SRC + i, 0x03020100u + i * 0x01010101u, 4, NULL);
        ng_bus_write(&a_bus, DMA_TEST_DST + i, 0xEEEEEEEEu, 4, NULL);
    }
    ng_bus_write(&a_bus, ch + 0x04, 1, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x08, 0, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x14, DMA_TEST_SRC, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x18, src_step, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x1C, src_bits, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x20, DMA_TEST_DST, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x24, dst_step, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x28, dst_bits, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x2C, count, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x08, start, 4, NULL);
}

static void dma_wait_cycles(u32 n)
{
    a_cpu.cycles += n;
    ng_asic_advance(&a_asic, a_cpu.cycles);
}

static u32 dma_dst(u32 i) { return ng_bus_read(&a_bus, DMA_TEST_DST + i, 4, NULL); }

static void test_dma(void)
{
    const u32 ch = 0x0C120300u + 5 * 0x40, intc = 0x0C120100u;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_bus_map(&a_bus, "ram", DMA_TEST_SRC, sizeof dma_ram, dma_ram, 1, 1, 1);
    ng_asic_reset(&a_asic);
    a_cpu.cycles = 0;
    ng_bus_write(&a_bus, ch + 0x14, 0x0A001000u, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x08, 1, 4, NULL);
    CHECK_EQ("dma: a channel that is off takes no address", ng_bus_read(&a_bus, ch + 0x14, 4, NULL), 0);
    CHECK_EQ("dma: nor a start", ng_bus_read(&a_bus, ch + 0x08, 4, NULL), 0);
    ng_bus_write(&a_bus, ch + 0x04, 3, 4, NULL);
    CHECK_EQ("dma: +04 keeps bit 0", ng_bus_read(&a_bus, ch + 0x04, 4, NULL), 1);
    ng_bus_write(&a_bus, intc + 0x08, 0x800, 4, NULL);
    CHECK_EQ("dma: idle, its interrupt is up", ng_bus_read(&a_bus, intc + 0x10, 4, NULL), 0x800);

    dma_start(ch, 4, 4, 0x20, 0x20, 0x1F, 2);
    dma_wait_cycles(100000);
    CHECK_EQ("dma: 2 waits for a request", ng_bus_read(&a_bus, ch + 0x2C, 4, NULL), 0x1F);
    CHECK_EQ("dma: its interrupt is down", ng_bus_read(&a_bus, intc + 0x10, 4, NULL), 0);
    ng_bus_write(&a_bus, ch + 0x08, 0, 4, NULL);
    CHECK_EQ("dma: and up when stopped", ng_bus_read(&a_bus, intc + 0x10, 4, NULL), 0x800);

    dma_start(ch, 4, 4, 0x20, 0x20, 0x1F, 1);
    dma_wait_cycles(5 * 140);
    CHECK_EQ("dma: part of it has moved", ng_bus_read(&a_bus, ch + 0x14, 4, NULL) > DMA_TEST_SRC, 1);
    CHECK_EQ("dma: and part not", ng_bus_read(&a_bus, ch + 0x08, 4, NULL), 1);
    dma_wait_cycles(32 * 140);
    CHECK_EQ("dma: 1 copies", dma_dst(0x7C), 0x7F7E7D7Cu);
    CHECK_EQ("dma: only that much", dma_dst(0x80), 0xEEEEEEEEu);
    CHECK_EQ("dma: it has ended", ng_bus_read(&a_bus, ch + 0x08, 4, NULL), 0);
    CHECK_EQ("dma: the source's end", ng_bus_read(&a_bus, ch + 0x14, 4, NULL), DMA_TEST_SRC + 0x80);
    CHECK_EQ("dma: the count", ng_bus_read(&a_bus, ch + 0x2C, 4, NULL), 0xFFFFF);

    dma_start(ch, 4, 4, 0x20, 0x10, 0x1F, 1);
    dma_wait_cycles(10000);
    CHECK_EQ("dma: words to halfwords", dma_dst(4), 0x0302);
    CHECK_EQ("dma: words read", ng_bus_read(&a_bus, ch + 0x14, 4, NULL), DMA_TEST_SRC + 0x40);
    CHECK_EQ("dma: halfwords written", ng_bus_read(&a_bus, ch + 0x20, 4, NULL), DMA_TEST_DST + 0x80);
    dma_start(ch, 4, 4, 0x10, 0x20, 0x1F, 1);
    dma_wait_cycles(10000);
    CHECK_EQ("dma: halfwords to words", dma_dst(4), 0x0D0C0908u);
    dma_start(ch, 4, 4, 8, 0x20, 0x1F, 1);
    dma_wait_cycles(10000);
    CHECK_EQ("dma: bytes to words", dma_dst(0), 0x0C080400u);
    CHECK_EQ("dma: eight of them", dma_dst(0x20), 0xEEEEEEEEu);
    dma_start(ch, 2, 6, 0x20, 0x20, 1, 5);
    dma_wait_cycles(10000);
    CHECK_EQ("dma: a step's low bits are ignored", dma_dst(4), 0x03020100u);
    /* The display's port as the CPU has it: stuck, and so is every channel until a reset. */
    ng_bus_write(&a_bus, 0x0C120068u, 15u << 20, 4, NULL);
    ng_bus_write(&a_bus, 0x0C120064u, 7u << 20, 4, NULL);
    dma_start(ch, 4, 0, 0x20, 0x20, 0x1F, 0);
    ng_bus_write(&a_bus, ch + 0x20, 0x0C121208u, 4, NULL);
    ng_bus_write(&a_bus, ch + 0x08, 2, 4, NULL);
    dma_wait_cycles(1000000);
    CHECK_EQ("dma: a wrong peripheral address never ends", ng_bus_read(&a_bus, ch + 0x08, 4, NULL), 2);
    ng_bus_write(&a_bus, ch + 0x08, 0, 4, NULL);
    dma_start(ch + 0x40, 4, 4, 0x20, 0x20, 0x1F, 1);
    dma_wait_cycles(1000000);
    CHECK_EQ("dma: nor does any other channel after it", ng_bus_read(&a_bus, ch + 0x48, 4, NULL), 1);
    ng_asic_reset(&a_asic);
    dma_start(ch + 0x40, 4, 4, 0x20, 0x20, 0x1F, 1);
    dma_wait_cycles(1000000);
    CHECK_EQ("dma: a reset helps", ng_bus_read(&a_bus, ch + 0x48, 4, NULL), 0);
}

/* The SIM card's switch in the UEM, as a phone answers. */
static void test_sim_switch(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    uem_write16(0x3Bu, 0x40u); /* without bits 3 and 5 it has no supply */
    uem_write8(0x28u, 0x43u);
    CHECK_EQ("sim switch: 2 without its supply", sbus_read16(0x28u), 2u);
    CHECK_EQ("sim switch: no answer to reset", a_asic.sim_out_n, 0);
    uem_write8(0x28u, 0x40u);
    uem_write16(0x3Bu, 0x68u);
    uem_write8(0x28u, 0x43u);
    CHECK_EQ("sim switch: bit 0 reads 0", sbus_read16(0x28u), 0x42u);
    CHECK_EQ("sim switch: the card answers", a_asic.sim_out_n > 0, 1);
    uem_write8(0x28u, 0x4Au);
    CHECK_EQ("sim switch: stays on without bit 0", a_asic.sim_on, 1);
    CHECK_EQ("sim switch: goes on answering", a_asic.sim_out_n > 0, 1);
    uem_write8(0x28u, 0x40u);
    CHECK_EQ("sim switch: off without its clock", a_asic.sim_on, 0);
}

/* Commands sent to the SIM without reading its answers. */
static void test_sim_unread(void)
{
    static const u8 select[5] = { 0xA0, 0xA4, 0x00, 0x00, 0x00 };
    u32 i, most = 0;
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    a_asic.sim_on = 1;
    a_asic.sim_out_n = a_asic.sim_out_pos = 0;
    for (i = 0; i < 20000; i++) {
        while (a_asic.sim_tx_n < 4) {
            ng_bus_write(&a_bus, 0x0C15080Cu, select[i % 5], 2, NULL);
            i++;
        }
        a_cpu.cycles = a_asic.sim_next_at;
        ng_asic_advance(&a_asic, a_cpu.cycles);
        most = (u32)a_asic.sim_out_n > most ? (u32)a_asic.sim_out_n : most;
    }
    CHECK_EQ("sim: answers pile up", most > NG_SIM_MAX_OUT / 2u, 1);
    CHECK_EQ("sim: within their buffer", most <= sizeof a_asic.sim_out, 1);
}

/* Counters at their ends still have their next event ahead. */
static void test_timer_far(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    a_cpu.cycles = 0;
    ng_asic_reset(&a_asic);
    a_asic.timer[2].mode = 2;
    a_asic.timer[2].counter = 0xFFFFFFFFu;
    a_asic.timer[2].reload = 1;
    a_asic.timer[5].mode = 2;
    a_asic.timer[5].counter = 0xFFFFFFFFu;
    a_asic.timer[5].prescaler = 0xFFFu;
    a_asic.timer[5].reload = 1;
    CHECK_EQ("timer: the longest count is not due", ng_asic_next_event(&a_asic) > a_asic.now + 100u, 1);
}

/* GENIO 12 as an output is the memory card's supply */
static void test_card_supply(void)
{
    ng_bus_init(&a_bus);
    ng_asic_init(&a_asic, &a_bus, &a_cpu);
    ng_asic_reset(&a_asic);
    ng_asic_card_supply(&a_asic);
    CHECK_EQ("card supply: off after a reset", a_asic.mmc.off, 1);
    ng_bus_write(&a_bus, 0x0C150202u, 0x1000u, 2, NULL);
    CHECK_EQ("card supply: not from an input", a_asic.mmc.off, 1);
    ng_bus_write(&a_bus, 0x0C15020Eu, 0x1000u, 2, NULL);
    CHECK_EQ("card supply: on", a_asic.mmc.off, 0);
    ng_bus_write(&a_bus, 0x0C150204u, 0x0800u, 2, NULL);
    CHECK_EQ("card supply: other pins do not matter", a_asic.mmc.off, 0);
    ng_bus_write(&a_bus, 0x0C150204u, 0x1000u, 2, NULL);
    CHECK_EQ("card supply: off", a_asic.mmc.off, 1);
}

void test_asic(void)
{
    test_card_supply();
    test_run_cut();
    test_dma();
    test_uem_adc();
    test_dpll_clock_transition();
    test_bus_divider();
    test_slow_registers();
    test_cpu_clock();
    test_slow_timer_read();
    test_timer_modes();
    test_deep_sleep();
    test_usb_pin();
    test_uem_imei();
    test_charging();
    test_power_key();
    test_zocus();
    test_uem_watchdog();
    test_asic_watchdog();
    test_lcd_needs();
    test_fbus();
    test_reset_cause();
    test_intc_ack();
    test_sim_switch();
    test_sim_unread();
    test_timer_far();
}
