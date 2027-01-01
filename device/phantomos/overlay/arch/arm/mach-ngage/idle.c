// SPDX-License-Identifier: GPL-2.0
/*
 * What the processor does while nobody needs it, in
 * /sys/module/idle/parameters/depth: 0 waits for an interrupt, 1 stops the
 * processor's clock as well, 2 also leaves the SDRAM to its self-refresh, unless
 * a DMA channel or the DSP may want it. ENOS's light sleep is 2. 3 is its deep
 * sleep, without the 26 MHz clock, if ENOS and Linux's drivers can do without it
 * for a while, else 2; on the first N-Gage only, and off as calls have not been
 * tried with it on a phone.
 * See "Power" in docs/LINUX.md of ngage-emu.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/moduleparam.h>
#include <asm/proc-fns.h>
#include <asm/system_misc.h>
#include "enos.h"
#include "notes.h"

#define CLOCKS       0x0c120000
#define CLOCK        0x14 /* 1s set bits, at +4 they clear them */
#define CLOCK_STATE  0x20
#define DSP_RUNS     0x20000000
#define DMA_GO(n)    (0x308 + (n) * 0x40) /* 0 once it is done */
#define DMA_CHANNELS 7
#define MEMORY       0x08000000
#define DPLL         0x0c149000 /* the processor's; bit 0: it has locked */
#define IRQ_ENABLE   0x108      /* of the first bank, write ones */
#define IRQ_DISABLE  0x10c
#define TIMER_5      BIT(5)
#define STOP         0x22100000 /* what ENOS switches off in the clock register */
#define EVENTS       0x0c150000
#define EVENT_OFF    0x010  /* of interrupt group 2, write ones */
#define EVENT_ON     0x012
#define EVENT_CLEAR  0x100
#define EVENT_SLEEP  BIT(1) /* ENOS lets it through for its deep sleep; no more is known */
#define FBUS_STATUS  0x504
#define FBUS_FREE    BIT(8) /* it has sent all */

void ngage_light_sleep(void __iomem *clock, void __iomem *memory, bool refresh);
void ngage_deep_sleep(void __iomem *clocks, void __iomem *memory, void __iomem *dpll, u32 stop);

static void __iomem *clocks, *memory, *dpll, *events;
static unsigned int depth;
static unsigned int slept[4]; /* how often each */

static bool transfers(void)
{
	int n;

	if (ngage_sound_open() || ngage_adsp_on())
		return true;
	for (n = 0; n < DMA_CHANNELS; n++)
		if (readl(clocks + DMA_GO(n)))
			return true;
	return false;
}

static bool memory_wanted(void)
{
	return readl(clocks + CLOCK_STATE) & DSP_RUNS || transfers();
}

/* The DSP does not count here: ENOS says when it listens next. */
static bool deep_sleep(void)
{
	if (ngage_qd() || ngage_light_is_on() || transfers() || !(readw(events + FBUS_STATUS) & FBUS_FREE) ||
	    !enos_may_sleep() || !ngage_sleep_begin())
		return false;
	writew(EVENT_SLEEP, events + EVENT_ON);
	writel(TIMER_5, clocks + IRQ_ENABLE);
	ngage_deep_sleep(clocks, memory, dpll, readl(clocks + CLOCK) & STOP);
	writel(TIMER_5, clocks + IRQ_DISABLE);
	writew(EVENT_SLEEP, events + EVENT_OFF);
	writew(EVENT_SLEEP, events + EVENT_CLEAR);
	ngage_sleep_end();
	return true;
}

/* With interrupts off; one that comes ends the wait all the same. */
static void ngage_idle(void)
{
	unsigned int how = READ_ONCE(depth);

	if (how >= 3 && deep_sleep()) {
		slept[3]++;
		return;
	}
	if (how >= 2 && memory_wanted())
		how = 1;
	slept[min(how, 2u)]++;
	if (how)
		ngage_light_sleep(clocks + CLOCK, memory, how >= 2);
	else
		cpu_do_idle();
}

module_param(depth, uint, 0644);
module_param_array(slept, uint, NULL, 0444);

static int __init idle_init(void)
{
	clocks = ioremap(CLOCKS, 0x1000);
	memory = ioremap(MEMORY, 0x1000);
	dpll = ioremap(DPLL, 4);
	events = ioremap(EVENTS, 0x1000);
	if (clocks && memory && dpll && events)
		arm_pm_idle = ngage_idle;
	return 0;
}
device_initcall(idle_init);
