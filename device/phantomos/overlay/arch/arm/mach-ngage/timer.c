// SPDX-License-Identifier: GPL-2.0
/*
 * UPP_WD2 timers: timer 1 gives the clock events, timer 2 runs free as the
 * clock source. Both count down at the peripheral bus' clock. That is 26 MHz, on
 * the QD 34.67, or less at some clocks of the processor (speed.c). Linux always
 * gets the full clock: the difference is worked out here.
 */
#include <linux/clk.h>
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/math64.h>
#include <linux/sched_clock.h>
#include "notes.h"

#define TIMERS    6
#define TIMER(n)  ((n) * 0x20)
#define MODE      0x04 /* 0 stopped, 1 down through 0 and on, 2 with reload */
#define SERVED    0x08 /* it has expired; the interrupt follows it */
#define PRESCALER 0x0c
#define COUNTER   0x10 /* a write while it runs also ends the interrupt */

#define EVENT    TIMER(1)
#define SLOW     TIMER(5) /* at 32768 Hz, and slow to reach */
#define SOURCE   TIMER(2)
#define FAR_AWAY 0x7fffffff

#define SHIFT 24

static void __iomem *timers;
static u32 full_hz;
static u32 to_full;  /* full_hz / the bus' << SHIFT; 0: they are the same */
static u32 count_raw, count_full, count_rest;
static u32 count_wrong; /* reads that cannot have been right */
static u32 event_delta; /* what the event timer got last */

static u32 to_bus(u32 full)
{
	return to_full ? div_u64((u64)full << SHIFT, to_full) : full;
}

/*
 * The time in ticks of full_hz: counts on from the last call, which is less than
 * half of the counter's range ago (max_idle_ns). One wrong value would be enough to
 * throw the time ahead; it would stand still from the next one on, and an event
 * that is due and does not come nearer would be asked for without an end.
 */
#define LONG_AGO 0x100000 /* 40 ms: seldom, so that a second look costs nothing */
static u32 notrace count_on(void)
{
	unsigned long flags;
	u32 raw, now;
	u64 more;

	raw_local_irq_save(flags);
	raw = ~readl_relaxed(timers + SOURCE + COUNTER);
	if (unlikely(raw - count_raw > LONG_AGO)) {
		now = ~readl_relaxed(timers + SOURCE + COUNTER);
		if (now - raw > LONG_AGO)
			count_wrong++;
		raw = now;
		if ((s32)(raw - count_raw) < 0) {
			count_wrong++;
			raw = count_raw;
		}
	}
	if (to_full) {
		more = (u64)(raw - count_raw) * to_full + count_rest;
		count_rest = more & ((1 << SHIFT) - 1);
		count_full += more >> SHIFT;
	} else {
		count_full += raw - count_raw;
	}
	count_raw = raw;
	now = count_full;
	raw_local_irq_restore(flags);
	return now;
}

static u64 notrace sched_read(void)
{
	return count_on();
}

static u64 notrace source_read(struct clocksource *c)
{
	return count_on();
}

static struct clocksource source = {
	.name = "upp-wd2",
	.rating = 200,
	.read = source_read,
	.mask = CLOCKSOURCE_MASK(32),
	.flags = CLOCK_SOURCE_IS_CONTINUOUS,
};

/* The bus runs at hz from now on. Interrupts are off. */
void ngage_bus_clock(u32 hz)
{
	count_on();
	to_full = hz == full_hz ? 0 : div_u64((u64)full_hz << SHIFT, hz);
}

static int event_next(unsigned long delta, struct clock_event_device *evt)
{
	delta = to_bus(delta);
	event_delta = delta;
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

/*
 * From irq.c, when the interrupt comes over and over: says how the timer is, and
 * starts it anew with the next event in a millisecond. For a phone; the emulator
 * has not shown it.
 */
int ngage_timer_state(char *text, int size)
{
	return scnprintf(text, size, " %x %x %x %x %u", readl(timers + EVENT + MODE),
	                 readl(timers + EVENT + SERVED), readl(timers + EVENT + COUNTER),
	                 event_delta, count_wrong);
}

void ngage_timer_again(void)
{
	writel(0, timers + EVENT + MODE);
	writel(0, timers + EVENT + PRESCALER);
	writel(full_hz / 1000, timers + EVENT + COUNTER);
	writel(1, timers + EVENT + MODE);
	writel(full_hz / 1000, timers + EVENT + COUNTER); /* ends the interrupt */
}

/*
 * Deep sleep: only timer 5 goes on. It wakes the processor for Linux's next event,
 * and tells afterwards how long it was. The other timers still ran for a bit
 * between the two looks at it, which has been counted already.
 */
#define SLOW_SHIFT 15   /* of its 32768 Hz */
#define SHORTEST   1024 /* 31 ms: keys are looked at every 20 */
static u32 slow_start, full_start;

/* With interrupts off. False if an event is too near. */
bool ngage_sleep_begin(void)
{
	u32 left = FAR_AWAY;

	if (readl(timers + EVENT + MODE) == 1) {
		left = readl(timers + EVENT + COUNTER);
		if (left > FAR_AWAY || readl(timers + EVENT + SERVED))
			return false;
		if (to_full)
			left = min_t(u64, ((u64)left * to_full) >> SHIFT, FAR_AWAY);
	}
	left = div_u64((u64)left << SLOW_SHIFT, full_hz);
	if (left < SHORTEST)
		return false;
	writel(0, timers + SLOW + MODE);
	writel(0, timers + SLOW + PRESCALER);
	writel(left, timers + SLOW + COUNTER);
	writel(0, timers + SLOW + SERVED);
	writel(1, timers + SLOW + MODE);
	slow_start = readl(timers + SLOW + COUNTER);
	full_start = count_on();
	return true;
}

void ngage_sleep_end(void)
{
	u32 slow = slow_start - readl(timers + SLOW + COUNTER);
	u32 more = (u32)(((u64)slow * full_hz) >> SLOW_SHIFT) - (count_on() - full_start);
	u32 left;

	writel(0, timers + SLOW + MODE);
	writel(0, timers + SLOW + SERVED);
	if ((s32)more <= 0)
		return; /* it did not sleep */
	count_full += more;
	if (readl(timers + EVENT + MODE) != 1)
		return;
	left = readl(timers + EVENT + COUNTER);
	if (left > FAR_AWAY)
		return; /* it has come */
	more = to_bus(more);
	writel(left > more ? left - more : 1, timers + EVENT + COUNTER);
}

static struct clock_event_device event = {
	.name = "upp-wd2-event",
	.features = CLOCK_EVT_FEAT_ONESHOT,
	.rating = 200,
	.set_next_event = event_next,
	.set_state_oneshot = event_oneshot,
	.set_state_shutdown = event_shutdown,
	.cpumask = cpu_possible_mask,
};

static int __init upp_timers_init(struct device_node *node)
{
	u32 hz;
	int irq, n;

	timers = of_iomap(node, 0);
	irq = irq_of_parse_and_map(node, 0);
	if (!timers || !irq || of_property_read_u32(node, "clock-frequency", &hz))
		return -EINVAL;

	/* Not timer 5, which ngage_sleep_begin() starts. */
	for (n = 0; n < TIMERS - 1; n++) {
		writel(0, timers + TIMER(n) + MODE);
		writel(0, timers + TIMER(n) + PRESCALER);
	}
	full_hz = hz;
	writel(~0, timers + SOURCE + COUNTER);
	writel(1, timers + SOURCE + MODE);
	sched_clock_register(sched_read, 32, hz);
	clocksource_register_hz(&source, hz);

	if (request_irq(irq, event_irq, IRQF_TIMER | IRQF_IRQPOLL, "timer", &event))
		return -EINVAL;
	event.irq = irq;
	clockevents_config_and_register(&event, hz, 100, FAR_AWAY);
	return 0;
}
TIMER_OF_DECLARE(upp_wd2, "nokia,upp-wd2-timer", upp_timers_init);
