// SPDX-License-Identifier: GPL-2.0-only
/*
 * LED controller of the Realtek RTL9607DQ (Cortina Access) SoC: 16 LEDs,
 * each lit by software or by the traffic of an NI port, and two hardware
 * blink rates.
 *
 * Based on the leds-taurus driver of the Realtek SDK, as published in
 * crysister/rtl9617c-immortalwrt.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/io.h>
#include <linux/leds.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>

#define LED_CONTROL		0x00
#define  LED_CONTROL_RATE1	GENMASK(7, 0)	/* (n + 1) * 16 ms */
#define  LED_CONTROL_RATE2	GENMASK(15, 8)
#define LED_CFG(n)		(0x04 + 4 * (n))
#define  LED_CFG_ON_EVENT	GENMASK(2, 0)
#define  LED_CFG_BLINK_EVENT	GENMASK(5, 3)
#define  LED_CFG_OFF_EVENT	GENMASK(8, 6)
#define  LED_CFG_FORCE_OFF	GENMASK(10, 9)
#define  LED_CFG_PORT		GENMASK(13, 11)
#define  LED_CFG_ACTIVE_LOW	BIT(14)
#define  LED_CFG_SW		BIT(15)
#define  LED_CFG_RATE2		BIT(16)

/* the event masks */
#define LED_EVENT_RX		BIT(0)
#define LED_EVENT_TX		BIT(1)
#define LED_EVENT_SW		BIT(2)

#define LED_COUNT		16
#define LED_PORTS		8
#define LED_RATE_UNIT_MS	16
#define LED_RATE_MAX		0xff

struct rtl9607dq_leds;

struct rtl9607dq_led {
	struct led_classdev cdev;
	struct rtl9607dq_leds *ctrl;
	unsigned int idx;
};

struct rtl9607dq_leds {
	void __iomem *base;
	spinlock_t lock;
	unsigned int rate_ms[2];
};

static void rtl9607dq_led_rmw(struct rtl9607dq_led *led, u32 clr, u32 set)
{
	void __iomem *reg = led->ctrl->base + LED_CFG(led->idx);
	unsigned long flags;

	spin_lock_irqsave(&led->ctrl->lock, flags);
	writel((readl(reg) & ~clr) | set, reg);
	spin_unlock_irqrestore(&led->ctrl->lock, flags);
}

static void rtl9607dq_led_set(struct led_classdev *cdev,
			      enum led_brightness value)
{
	struct rtl9607dq_led *led = container_of(cdev, struct rtl9607dq_led, cdev);

	/* stop a hardware blink, then follow the software level */
	rtl9607dq_led_rmw(led, LED_CFG_BLINK_EVENT | LED_CFG_SW,
			  value ? LED_CFG_SW : 0);
}

static int rtl9607dq_led_blink_set(struct led_classdev *cdev,
				   unsigned long *delay_on,
				   unsigned long *delay_off)
{
	struct rtl9607dq_led *led = container_of(cdev, struct rtl9607dq_led, cdev);
	unsigned int *rate = led->ctrl->rate_ms;
	u32 sel;

	if (!*delay_on && !*delay_off)
		*delay_on = *delay_off = rate[0];

	/* only the two hardware rates, the core blinks in software otherwise */
	if (*delay_on != *delay_off)
		return -EINVAL;
	if (*delay_on == rate[0])
		sel = 0;
	else if (*delay_on == rate[1])
		sel = LED_CFG_RATE2;
	else
		return -EINVAL;

	rtl9607dq_led_rmw(led, LED_CFG_BLINK_EVENT | LED_CFG_RATE2,
			  FIELD_PREP(LED_CFG_BLINK_EVENT, LED_EVENT_SW) |
			  LED_CFG_SW | sel);

	return 0;
}

static int rtl9607dq_led_register(struct device *dev,
				  struct rtl9607dq_leds *ctrl,
				  struct device_node *np)
{
	struct led_init_data init = { .fwnode = of_fwnode_handle(np) };
	struct rtl9607dq_led *led;
	u32 idx, port, cfg;

	if (of_property_read_u32(np, "reg", &idx) || idx >= LED_COUNT)
		return dev_err_probe(dev, -EINVAL, "%pOF: bad reg\n", np);

	led = devm_kzalloc(dev, sizeof(*led), GFP_KERNEL);
	if (!led)
		return -ENOMEM;
	led->ctrl = ctrl;
	led->idx = idx;

	cfg = FIELD_PREP(LED_CFG_ON_EVENT, LED_EVENT_SW);
	if (of_property_read_bool(np, "active-low"))
		cfg |= LED_CFG_ACTIVE_LOW;
	/* blink with the traffic of a port, lit by software in between */
	if (!of_property_read_u32(np, "realtek,port", &port)) {
		if (port >= LED_PORTS)
			return dev_err_probe(dev, -EINVAL, "%pOF: bad port\n", np);
		cfg |= FIELD_PREP(LED_CFG_PORT, port) |
		       FIELD_PREP(LED_CFG_BLINK_EVENT, LED_EVENT_RX | LED_EVENT_TX);
	}
	if (led_init_default_state_get(init.fwnode) == LEDS_DEFSTATE_ON) {
		cfg |= LED_CFG_SW;
		led->cdev.brightness = LED_FULL;
	}
	writel(cfg, ctrl->base + LED_CFG(idx));

	led->cdev.max_brightness = 1;
	led->cdev.brightness_set = rtl9607dq_led_set;
	led->cdev.blink_set = rtl9607dq_led_blink_set;

	return devm_led_classdev_register_ext(dev, &led->cdev, &init);
}

static unsigned int rtl9607dq_leds_rate(struct device_node *np,
					unsigned int idx, unsigned int def_ms)
{
	u32 ms = def_ms;

	of_property_read_u32_index(np, "realtek,blink-rates-ms", idx, &ms);

	return clamp(ms / LED_RATE_UNIT_MS, 1U, LED_RATE_MAX + 1U) - 1;
}

static int rtl9607dq_leds_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct rtl9607dq_leds *ctrl;
	unsigned int i, rate[2];
	int ret;

	ctrl = devm_kzalloc(dev, sizeof(*ctrl), GFP_KERNEL);
	if (!ctrl)
		return -ENOMEM;
	spin_lock_init(&ctrl->lock);

	ctrl->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ctrl->base))
		return PTR_ERR(ctrl->base);

	rate[0] = rtl9607dq_leds_rate(dev->of_node, 0, 256);
	rate[1] = rtl9607dq_leds_rate(dev->of_node, 1, 512);
	for (i = 0; i < 2; i++)
		ctrl->rate_ms[i] = (rate[i] + 1) * LED_RATE_UNIT_MS;
	writel(FIELD_PREP(LED_CONTROL_RATE1, rate[0]) |
	       FIELD_PREP(LED_CONTROL_RATE2, rate[1]), ctrl->base + LED_CONTROL);

	/* the LEDs not described stay off */
	for (i = 0; i < LED_COUNT; i++)
		writel(LED_CFG_FORCE_OFF, ctrl->base + LED_CFG(i));

	for_each_available_child_of_node_scoped(dev->of_node, child) {
		ret = rtl9607dq_led_register(dev, ctrl, child);
		if (ret)
			return ret;
	}

	return 0;
}

static const struct of_device_id rtl9607dq_leds_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-leds" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_leds_of_match);

static struct platform_driver rtl9607dq_leds_driver = {
	.probe = rtl9607dq_leds_probe,
	.driver = {
		.name = "rtl9607dq-leds",
		.of_match_table = rtl9607dq_leds_of_match,
	},
};
module_platform_driver(rtl9607dq_leds_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ LED controller driver");
MODULE_LICENSE("GPL");
