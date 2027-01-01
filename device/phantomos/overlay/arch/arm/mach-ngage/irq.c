// SPDX-License-Identifier: GPL-2.0
/*
 * UPP_WD2 interrupt controller: three banks of 32 level sources for IRQ, and
 * the same three again for FIQ, which stay off. Nothing has to be
 * acknowledged here; a source goes away when its device lets go.
 */
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqchip.h>
#include <linux/irqdomain.h>
#include <linux/of_address.h>

#include <asm/exception.h>

#include "enos.h"
#include "notes.h"

#define BANKS   3
#define TIMER   1
#define GROUPS  25 /* interrupt groups 2 to 6: ENOS has some, Linux others */
#define BANK(n) ((n) * 0x40)
#define FIQ     0xc0
#define ENABLE  0x08 /* write ones */
#define DISABLE 0x0c /* write ones */
#define FIRST   0x14 /* the first pending enabled source + 1, or 0 */

/*
 * The second level: groups 0 and 1 are source 26, groups 2 to 6 source 25. An
 * event that nobody handles keeps its source pending.
 */
#define EVENTS            0x0c150000
#define EVENTS_OFF(g)     (0x08 + (g) * 4) /* write ones */
#define EVENTS_PENDING(g) ((g) < 2 ? 0xb8 + (g) * 2 : 0xfc + (g) * 2)
#define EVENT_GROUPS      7

static void __iomem *intc, *events;
static struct irq_domain *intc_domain;

static void intc_mask(struct irq_data *d)
{
	writel(BIT(d->hwirq % 32), intc + BANK(d->hwirq / 32) + DISABLE);
}

static void intc_unmask(struct irq_data *d)
{
	writel(BIT(d->hwirq % 32), intc + BANK(d->hwirq / 32) + ENABLE);
}

static struct irq_chip intc_chip = {
	.name = "upp-wd2",
	.irq_mask = intc_mask,
	.irq_unmask = intc_unmask,
};

static int intc_map(struct irq_domain *d, unsigned int virq, irq_hw_number_t hw)
{
	irq_set_chip_and_handler(virq, &intc_chip, handle_level_irq);
	/*
	 * Most of these are ENOS's, so no handler of Linux's takes them. After
	 * 100000 Linux would switch such an interrupt off, and with it the
	 * telephone, the keys and Bluetooth.
	 */
	if (IS_ENABLED(CONFIG_NGAGE_ENOS) && hw == GROUPS)
		irq_set_status_flags(virq, IRQ_IS_POLLED);
	irq_set_status_flags(virq, IRQ_LEVEL);
	return 0;
}

static const struct irq_domain_ops intc_ops = {
	.map = intc_map,
	.xlate = irq_domain_xlate_onecell,
};

/*
 * ENOS switches the interrupt of the MBUS, Nokia's accessory bus, on before it
 * has a handler for it. After Symbian the event can be there already, and
 * nobody would ever clear it. The phone does without that bus.
 */
#define MBUS_ROUNDS 1000
#define MBUS        1 /* in group 0 */
#define MBUS_REG(n) (0x21c + (n) * 2)

static void mbus_off(void)
{
	static bool told;

	if (!(readw(events + EVENTS_PENDING(0)) & readw(events + EVENTS_OFF(0) + 2) & MBUS))
		return;
	writew(MBUS, events + EVENTS_OFF(0));
	if (!told)
		pr_warn("irq: MBUS off, %04x %04x %04x\n", readw(events + MBUS_REG(0)),
		        readw(events + MBUS_REG(1)), readw(events + MBUS_REG(2)));
	told = true;
}

/* Better a restart that says why than a phone that stands still. */
#define ROUNDS 20000
static void intc_stuck(u32 source)
{
	int g = source == GROUPS ? 2 : 0, last = source == GROUPS ? EVENT_GROUPS : 2, n;
	char text[64];

	n = scnprintf(text, sizeof(text), "irq %u", source);
	if (source == GROUPS || source == GROUPS + 1) /* what is pending of what is on */
		for (; g < last; g++)
			n += scnprintf(text + n, sizeof(text) - n, " %x/%x",
			               readw(events + EVENTS_PENDING(g)), readw(events + EVENTS_OFF(g) + 2));
	if (source == TIMER)
		ngage_timer_state(text + n, sizeof(text) - n);
	panic("%s", text);
}

/*
 * The event timer did this on a phone, at 130 MHz in a game: "irq 1". It gets
 * another start before that, and the log its state.
 */
#define TIMER_ROUNDS 2000
static void timer_stuck(void)
{
	static unsigned int times;
	char text[64];

	ngage_timer_state(text, sizeof(text));
	ngage_timer_again();
	if (times++ < 10)
		pr_warn("irq: the timer again,%s\n", text);
}

static void __exception_irq_entry intc_handle(struct pt_regs *regs)
{
	int b, rounds = 0;
	bool again;
	u32 n;

	enos_irq_enter(regs);
	do {
		again = false;
		for (b = 0; b < BANKS; b++) {
			n = readl(intc + BANK(b) + FIRST);
			if (n) {
				if (++rounds > ROUNDS)
					intc_stuck(b * 32 + n - 1);
				if (IS_ENABLED(CONFIG_NGAGE_ENOS) && rounds == MBUS_ROUNDS)
					mbus_off();
				if (rounds % TIMER_ROUNDS == 0 && b * 32 + n - 1 == TIMER)
					timer_stuck();
				if (IS_ENABLED(CONFIG_NGAGE_ENOS) && b * 32 + n - 1 == GROUPS)
					ngage_power_irq();
				if (b * 32 + n - 1 == GROUPS + 1 && !ngage_adsp_irq())
					; /* it was all there was */
				else if (enos_irqs[b] & BIT(n - 1))
					enos_irq(b * 32 + n - 1);
				if (!(enos_irqs[b] & BIT(n - 1)) || b * 32 + n - 1 == GROUPS)
					generic_handle_domain_irq(intc_domain, b * 32 + n - 1);
				again = true;
			}
		}
	} while (again);
}

static int __init intc_init(struct device_node *node, struct device_node *parent)
{
	int b;

	intc = of_iomap(node, 0);
	if (!intc)
		return -ENOMEM;
	for (b = 0; b < BANKS; b++) {
		writel(~0, intc + BANK(b) + DISABLE);
		writel(~0, intc + FIQ + BANK(b) + DISABLE);
	}
	/* Symbian's drivers have left theirs on, and nobody here would handle them. */
	events = ioremap(EVENTS, 0x240);
	if (!events)
		return -ENOMEM;
	for (b = 0; b < EVENT_GROUPS; b++)
		writew(0xffff, events + EVENTS_OFF(b));
	intc_domain = irq_domain_create_linear(of_fwnode_handle(node), BANKS * 32, &intc_ops, NULL);
	if (!intc_domain)
		return -ENOMEM;
	set_handle_irq(intc_handle);
	return 0;
}
IRQCHIP_DECLARE(upp_wd2, "nokia,upp-wd2-intc", intc_init);
