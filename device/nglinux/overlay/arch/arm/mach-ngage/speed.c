// SPDX-License-Identifier: GPL-2.0
/*
 * The processor's clock, in /sys/module/speed/parameters/mhz: 104, as Nokia has
 * it, 123 (123.5), 130 or 147 (147.33) from the menu. The others are here for games
 * that set the clock themselves: these are the speeds of the driver that they use
 * on Symbian. SDRAM and flash follow the clock. The bus for timers and devices has
 * a divider that keeps it at 26 MHz or, by up to 13 %, below; timer.c makes up for
 * that. ENOS's own timer runs slower by as much. 156 was not stable in games on a
 * phone.
 *
 * The QD's bus runs at a third of 104 MHz, and here never faster than that. A QD
 * held 123, 130 and 147 in ngbench, 147 with the bus at a quarter for longer.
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

struct speed {
	unsigned int mhz, khz;
	u16 dpll;
	u32 divider;
	u32 bus; /* Hz */
};

static const struct speed nem4_speeds[] = {
	{ 104, 104000, 0x2210, 3 << 15, 26000000 },
	{ 117, 117000, 0x2970, 4 << 15, 23400000 },
	{ 121, 121333, 0x2750, 4 << 15, 24266667 },
	{ 123, 123500, 0x29f0, 4 << 15, 24700000 },
	{ 130, 130000, 0x2a70, 4 << 15, 26000000 },
	{ 136, 136500, 0x2af0, 5 << 15, 22750000 },
	{ 143, 143000, 0x2b70, 5 << 15, 23833333 },
	{ 147, 147333, 0x28d0, 5 << 15, 24555556 },
	{ 149, 149500, 0x2bf0, 5 << 15, 24916667 },
	{ 156, 156000, 0x2c70, 5 << 15, 26000000 },
};

static const struct speed qd_speeds[] = {
	{ 104, 104000, 0x2210, 2 << 15, 34666667 },
	{ 117, 117000, 0x2970, 3 << 15, 29250000 },
	{ 121, 121333, 0x2750, 3 << 15, 30333333 },
	{ 123, 123500, 0x29f0, 3 << 15, 30875000 },
	{ 130, 130000, 0x2a70, 4 << 15, 26000000 },
	{ 136, 136500, 0x2af0, 4 << 15, 27300000 },
	{ 143, 143000, 0x2b70, 4 << 15, 28600000 },
	{ 147, 147333, 0x28d0, 4 << 15, 29466667 },
	{ 149, 149500, 0x2bf0, 4 << 15, 29900000 },
	{ 156, 156000, 0x2c70, 4 << 15, 31200000 },
};
#define SPEEDS ARRAY_SIZE(nem4_speeds)
static_assert(ARRAY_SIZE(qd_speeds) == SPEEDS);

static const struct speed *speeds = nem4_speeds;
static void __iomem *dpll, *clock;
static unsigned int mhz = 104, khz = 104000;

static int speed_set(const char *text, const struct kernel_param *kp)
{
	unsigned long flags;
	unsigned int wanted;
	int i, tries, r = kstrtouint(text, 0, &wanted);

	if (r)
		return r;
	for (i = 0; i < SPEEDS && speeds[i].mhz != wanted; i++)
		;
	if (i == SPEEDS)
		return -EINVAL;
	if (wanted == mhz)
		return 0;
	if (!dpll)
		return -ENODEV;
	local_irq_save(flags);
	/* Until the clock has locked, the divider has the bits of both and so is not
	 * less than either: no faster bus on the way, up or down */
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
	if (ngage_qd())
		speeds = qd_speeds;
	clock = ioremap(CLOCK, 8);
	if (clock)
		dpll = ioremap(DPLL, 2);
	return 0;
}
device_initcall(speed_init);
