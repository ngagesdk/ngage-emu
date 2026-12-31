// SPDX-License-Identifier: GPL-2.0
/*
 * What the processor does while nobody needs it, in
 * /sys/module/idle/parameters/depth: 0 waits for an interrupt, 1 stops the
 * processor's clock as well, 2 also leaves the SDRAM to its self-refresh, unless
 * a DMA channel or the DSP may want it. ENOS's light sleep is 2.
 * See "Power" in docs/LINUX.md of ngage-emu.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/moduleparam.h>
#include <asm/proc-fns.h>
#include <asm/system_misc.h>
#include "notes.h"

#define CLOCKS       0x0c120000
#define CLOCK        0x14 /* 1s set bits, at +4 they clear them */
#define CLOCK_STATE  0x20
#define DSP_RUNS     0x20000000
#define DMA_GO(n)    (0x308 + (n) * 0x40) /* 0 once it is done */
#define DMA_CHANNELS 7
#define MEMORY       0x08000000

void ngage_light_sleep(void __iomem *clock, void __iomem *memory, bool refresh);

static void __iomem *clocks, *memory;
static unsigned int depth;
static unsigned int slept[3]; /* how often each */

static bool memory_wanted(void)
{
	int n;

	if (readl(clocks + CLOCK_STATE) & DSP_RUNS || ngage_sound_open())
		return true;
	for (n = 0; n < DMA_CHANNELS; n++)
		if (readl(clocks + DMA_GO(n)))
			return true;
	return false;
}

/* With interrupts off; one that comes ends the wait all the same. */
static void ngage_idle(void)
{
	unsigned int how = READ_ONCE(depth);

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
	if (clocks && memory)
		arm_pm_idle = ngage_idle;
	return 0;
}
device_initcall(idle_init);
