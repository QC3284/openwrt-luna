// SPDX-License-Identifier: GPL-2.0-only
/*
 * Second level interrupt controllers of the Realtek RTL9607DQ (Cortina
 * Access) SoC: the peripheral and the network engine aggregators. Each has a
 * status register, write 1 to clear, and an enable register for 32 lines,
 * and drives one GIC interrupt.
 *
 * Based on the irq-taurus-peri driver of the Realtek SDK, as published in
 * crysister/rtl9617c-immortalwrt.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/bitops.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqchip.h>
#include <linux/irqchip/chained_irq.h>
#include <linux/irqdomain.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>

#define INTC_STATUS		0x00
#define INTC_ENABLE		0x04

static void rtl9607dq_intc_handler(struct irq_desc *desc)
{
	struct irq_domain *domain = irq_desc_get_handler_data(desc);
	struct irq_chip_generic *gc = irq_get_domain_generic_chip(domain, 0);
	struct irq_chip *chip = irq_desc_get_chip(desc);
	unsigned long pending;
	unsigned int hwirq;

	chained_irq_enter(chip, desc);

	pending = readl_relaxed(gc->reg_base + INTC_STATUS) & *gc->chip_types->mask_cache;
	for_each_set_bit(hwirq, &pending, 32)
		generic_handle_domain_irq(domain, hwirq);

	chained_irq_exit(chip, desc);
}

static int __init rtl9607dq_intc_init(struct device_node *np,
				      struct device_node *parent)
{
	struct irq_chip_generic *gc;
	struct irq_domain *domain;
	struct irq_chip_type *ct;
	void __iomem *base;
	int parent_irq, ret;

	base = of_iomap(np, 0);
	if (!base)
		return -ENOMEM;

	parent_irq = irq_of_parse_and_map(np, 0);
	if (!parent_irq) {
		ret = -EINVAL;
		goto err_unmap;
	}

	/* everything off, nothing stale */
	writel_relaxed(0, base + INTC_ENABLE);
	writel_relaxed(~0U, base + INTC_STATUS);

	domain = irq_domain_create_linear(of_fwnode_handle(np), 32,
					  &irq_generic_chip_ops, NULL);
	if (!domain) {
		ret = -ENOMEM;
		goto err_dispose;
	}

	ret = irq_alloc_domain_generic_chips(domain, 32, 1, np->name,
					     handle_level_irq,
					     IRQ_NOREQUEST | IRQ_NOPROBE |
					     IRQ_NOAUTOEN, 0,
					     IRQ_GC_INIT_MASK_CACHE);
	if (ret)
		goto err_domain;

	gc = irq_get_domain_generic_chip(domain, 0);
	gc->reg_base = base;
	ct = gc->chip_types;
	ct->regs.ack = INTC_STATUS;
	ct->regs.mask = INTC_ENABLE;
	ct->chip.irq_ack = irq_gc_ack_set_bit;
	ct->chip.irq_mask = irq_gc_mask_clr_bit;
	ct->chip.irq_unmask = irq_gc_mask_set_bit;

	irq_set_chained_handler_and_data(parent_irq, rtl9607dq_intc_handler,
					 domain);

	return 0;

err_domain:
	irq_domain_remove(domain);
err_dispose:
	irq_dispose_mapping(parent_irq);
err_unmap:
	iounmap(base);
	return ret;
}
IRQCHIP_DECLARE(rtl9607dq_intc, "realtek,rtl9607dq-intc", rtl9607dq_intc_init);
