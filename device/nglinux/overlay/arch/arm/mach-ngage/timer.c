// SPDX-License-Identifier: GPL-2.0
/*
 * UPP_WD2 timers: timer 1 gives the clock events, timer 2 runs free as the
 * clock source. Both count down at the peripheral bus' clock.
 */
#include <linux/clk.h>
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/sched_clock.h>

#define TIMERS		6
#define TIMER(n)	((n) * 0x20)
#define MODE		0x04	/* 0 stopped, 1 down through 0 and on, 2 with reload */
#define PRESCALER	0x0c
#define COUNTER		0x10	/* a write while it runs also ends the interrupt */

#define EVENT		TIMER(1)
#define SOURCE		TIMER(2)
#define FAR_AWAY	0x7fffffff

static void __iomem *timers;

static u64 notrace sched_read(void)
{
	return ~readl_relaxed(timers + SOURCE + COUNTER);
}

static int event_next(unsigned long delta, struct clock_event_device *evt)
{
	writel(delta, timers + EVENT + COUNTER);
	return 0;
}

static int event_oneshot(struct clock_event_device *evt)
{
	writel(FAR_AWAY, timers + EVENT + COUNTER);
	writel(1, timers + EVENT + MODE);
	return 0;
}

static int event_shutdown(struct clock_event_device *evt)
{
	writel(FAR_AWAY, timers + EVENT + COUNTER);
	writel(0, timers + EVENT + MODE);
	return 0;
}

static irqreturn_t event_irq(int irq, void *data)
{
	struct clock_event_device *evt = data;

	writel(FAR_AWAY, timers + EVENT + COUNTER);
	evt->event_handler(evt);
	return IRQ_HANDLED;
}

static struct clock_event_device event = {
	.name			= "upp-wd2-event",
	.features		= CLOCK_EVT_FEAT_ONESHOT,
	.rating			= 200,
	.set_next_event		= event_next,
	.set_state_oneshot	= event_oneshot,
	.set_state_shutdown	= event_shutdown,
	.cpumask		= cpu_possible_mask,
};

static int __init upp_timers_init(struct device_node *node)
{
	u32 hz;
	int irq, n;

	timers = of_iomap(node, 0);
	irq = irq_of_parse_and_map(node, 0);
	if (!timers || !irq || of_property_read_u32(node, "clock-frequency", &hz))
		return -EINVAL;

	/* Timer 5 belongs to the 32 kHz clock and is slow to reach. */
	for (n = 0; n < TIMERS - 1; n++) {
		writel(0, timers + TIMER(n) + MODE);
		writel(0, timers + TIMER(n) + PRESCALER);
	}
	writel(~0, timers + SOURCE + COUNTER);
	writel(1, timers + SOURCE + MODE);
	sched_clock_register(sched_read, 32, hz);
	clocksource_mmio_init(timers + SOURCE + COUNTER, "upp-wd2", hz, 200, 32,
			      clocksource_mmio_readl_down);

	if (request_irq(irq, event_irq, IRQF_TIMER | IRQF_IRQPOLL, "timer", &event))
		return -EINVAL;
	event.irq = irq;
	clockevents_config_and_register(&event, hz, 100, FAR_AWAY);
	return 0;
}
TIMER_OF_DECLARE(upp_wd2, "nokia,upp-wd2-timer", upp_timers_init);
