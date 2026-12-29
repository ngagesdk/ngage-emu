// SPDX-License-Identifier: GPL-2.0
/*
 * The processor's clock, in /sys/module/speed/parameters/mhz: 104, as Nokia has
 * it, 123 (123.5), 130 or 147 (147.33). SDRAM and flash follow it. The bus for
 * timers and devices has a divider, with which it stays at 26 MHz at 104 and 130.
 * At the others it is about 5 % slower, for which timer.c makes up. ENOS's own
 * timer runs slower by as much. 156 was not stable in games on a phone.
 */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/moduleparam.h>
#include "notes.h"

#define DPLL          0x0c149000
#define DPLL_LOCKED   0x0001
#define CLOCK         0x0c120014 /* 1s set bits, at +4 they clear them */
#define CLOCK_DIVIDER 0x000f8000 /* less one */

static const struct {
	unsigned int mhz, khz;
	u16 dpll;
	u32 divider;
	u32 bus;  /* Hz */
} speeds[] = {
	{ 104, 104000, 0x2210, 3 << 15, 26000000 },
	{ 123, 123500, 0x29f0, 4 << 15, 24700000 },
	{ 130, 130000, 0x2a70, 4 << 15, 26000000 },
	{ 147, 147333, 0x28d0, 5 << 15, 24555556 },
};

static void __iomem *dpll, *clock;
static unsigned int mhz = 104, khz = 104000;

static int speed_set(const char *text, const struct kernel_param *kp)
{
	unsigned long flags;
	unsigned int wanted;
	int i, tries, r = kstrtouint(text, 0, &wanted);

	if (r)
		return r;
	for (i = 0; i < ARRAY_SIZE(speeds) && speeds[i].mhz != wanted; i++)
		;
	if (i == ARRAY_SIZE(speeds))
		return -EINVAL;
	if (wanted == mhz)
		return 0;
	if (!dpll)
		return -ENODEV;
	local_irq_save(flags);
	/* Until the clock has locked, the divider has the bits of both and so is not
	 * less than either: no bus above 26 MHz on the way, up or down */
	writel(speeds[i].divider, clock);
	writew(speeds[i].dpll, dpll);
	for (tries = 0; tries < 10000 && !(readw(dpll) & DPLL_LOCKED); tries++)
		;
	writel(CLOCK_DIVIDER & ~speeds[i].divider & readl(clock), clock + 4);
	ngage_bus_clock(speeds[i].bus);
	local_irq_restore(flags);
	mhz = wanted;
	loops_per_jiffy = div_u64((u64)loops_per_jiffy * speeds[i].khz, khz);
	khz = speeds[i].khz;
	if (tries == 10000)
		pr_warn("speed: the clock has not locked, %04x\n", readw(dpll));
	return 0;
}

static const struct kernel_param_ops speed_ops = {
	.set = speed_set,
	.get = param_get_uint,
};
module_param_cb(mhz, &speed_ops, &mhz, 0644);

static int __init speed_init(void)
{
	clock = ioremap(CLOCK, 8);
	if (clock)
		dpll = ioremap(DPLL, 2);
	return 0;
}
device_initcall(speed_init);
