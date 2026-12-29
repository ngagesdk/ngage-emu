// SPDX-License-Identifier: GPL-2.0
/*
 * The processor's clock, in /sys/module/speed/parameters/mhz: 104, as Nokia has
 * it, 130 or 156. SDRAM and flash follow it. The bus for timers and devices has
 * a divider, with which it stays at 26 MHz at these three, so nothing else has to
 * know (docs/PULSE.md: a phone kept them for 40 s each without an error).
 */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/moduleparam.h>

#define DPLL		0x0c149000
#define DPLL_LOCKED	0x0001
#define CLOCK		0x0c120014	/* 1s set bits, at +4 they clear them */
#define CLOCK_DIVIDER	0x000f8000	/* less one */

static const struct {
	unsigned int mhz;
	u16 dpll;
	u32 divider;
} speeds[] = {
	{ 104, 0x2210, 3 << 15 },
	{ 130, 0x2a70, 4 << 15 },
	{ 156, 0x2c70, 5 << 15 },
};

static void __iomem *dpll, *clock;
static unsigned int mhz = 104;

static int speed_set(const char *text, const struct kernel_param *kp)
{
	unsigned long flags, delay = loops_per_jiffy / mhz;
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
	local_irq_restore(flags);
	mhz = wanted;
	loops_per_jiffy = delay * mhz;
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
