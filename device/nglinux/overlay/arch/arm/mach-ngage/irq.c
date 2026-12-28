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

#define BANKS		3
#define GROUPS		25	/* interrupt groups 2 to 6: ENOS has some, Linux others */
#define BANK(n)		((n) * 0x40)
#define FIQ		0xc0
#define ENABLE		0x08	/* write ones */
#define DISABLE		0x0c	/* write ones */
#define FIRST		0x14	/* the first pending enabled source + 1, or 0 */

static void __iomem *intc;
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
	.name		= "upp-wd2",
	.irq_mask	= intc_mask,
	.irq_unmask	= intc_unmask,
};

static int intc_map(struct irq_domain *d, unsigned int virq, irq_hw_number_t hw)
{
	irq_set_chip_and_handler(virq, &intc_chip, handle_level_irq);
	irq_set_status_flags(virq, IRQ_LEVEL);
	return 0;
}

static const struct irq_domain_ops intc_ops = {
	.map	= intc_map,
	.xlate	= irq_domain_xlate_onecell,
};

static void __exception_irq_entry intc_handle(struct pt_regs *regs)
{
	bool again;
	u32 n;
	int b;

	enos_irq_enter(regs);
	do {
		again = false;
		for (b = 0; b < BANKS; b++) {
			n = readl(intc + BANK(b) + FIRST);
			if (n) {
				if (IS_ENABLED(CONFIG_NGAGE_ENOS) && b * 32 + n - 1 == GROUPS)
					ngage_power_irq();
				if (enos_irqs[b] & BIT(n - 1))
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
	intc_domain = irq_domain_create_linear(of_fwnode_handle(node), BANKS * 32, &intc_ops, NULL);
	if (!intc_domain)
		return -ENOMEM;
	set_handle_irq(intc_handle);
	return 0;
}
IRQCHIP_DECLARE(upp_wd2, "nokia,upp-wd2-intc", intc_init);
