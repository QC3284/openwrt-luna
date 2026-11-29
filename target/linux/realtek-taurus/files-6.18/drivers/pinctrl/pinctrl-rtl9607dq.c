// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pin multiplexing of the Realtek RTL9607DQ (Cortina Access) SoC.
 *
 * Every pin of the five GPIO banks is either a GPIO or its peripheral
 * function, one bit per pin in GLB GPIOx_MUX. The PMUX "pins" are the
 * enables of the multi-pin functions in GLB PIN_MUX and PIN_MUX_NEW. Each
 * pin is a group of its own, with the functions "gpio" and "multi-fn".
 *
 * Based on the pinctrl-taurus driver of the Realtek SDK, as published in
 * crysister/rtl9617c-immortalwrt.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/bits.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/pinctrl/pinconf-generic.h>
#include <linux/pinctrl/pinctrl.h>
#include <linux/pinctrl/pinmux.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/slab.h>

#define GLB_PIN_MUX		0x0f0	/* PMUX_0xx, PMUX_1xx in 0x0f4 */
#define GLB_GPIO_MUX		0x100	/* bank n at 0x100 + 4 * n, 1 = GPIO */

#define GPIO_BANKS		5
#define PMUX_BANKS		2
#define PINS_PER_BANK		32
#define GPIO_PINS		(GPIO_BANKS * PINS_PER_BANK)
#define NUM_PINS		((GPIO_BANKS + PMUX_BANKS) * PINS_PER_BANK)

enum rtl9607dq_func {
	RTL9607DQ_FUNC_GPIO,
	RTL9607DQ_FUNC_MULTI,
};

static const char * const rtl9607dq_funcs[] = {
	[RTL9607DQ_FUNC_GPIO] = "gpio",
	[RTL9607DQ_FUNC_MULTI] = "multi-fn",
};

struct rtl9607dq_pinctrl {
	struct pinctrl_desc desc;
	struct regmap *glb;
	const char *groups[NUM_PINS];
};

/* bank 1 has no pins 4-9 and 11-14 */
static bool rtl9607dq_gpio_pin_valid(unsigned int pin)
{
	return !(pin >= 36 && pin <= 41) && !(pin >= 43 && pin <= 46);
}

static int rtl9607dq_get_groups_count(struct pinctrl_dev *pctldev)
{
	return NUM_PINS;
}

static const char *rtl9607dq_get_group_name(struct pinctrl_dev *pctldev,
					    unsigned int group)
{
	struct rtl9607dq_pinctrl *pc = pinctrl_dev_get_drvdata(pctldev);

	return pc->desc.pins[group].name;
}

static int rtl9607dq_get_group_pins(struct pinctrl_dev *pctldev,
				    unsigned int group,
				    const unsigned int **pins,
				    unsigned int *num_pins)
{
	struct rtl9607dq_pinctrl *pc = pinctrl_dev_get_drvdata(pctldev);

	*pins = &pc->desc.pins[group].number;
	*num_pins = 1;

	return 0;
}

static const struct pinctrl_ops rtl9607dq_pinctrl_ops = {
	.get_groups_count = rtl9607dq_get_groups_count,
	.get_group_name = rtl9607dq_get_group_name,
	.get_group_pins = rtl9607dq_get_group_pins,
	.dt_node_to_map = pinconf_generic_dt_node_to_map_pin,
	.dt_free_map = pinconf_generic_dt_free_map,
};

static int rtl9607dq_get_functions_count(struct pinctrl_dev *pctldev)
{
	return ARRAY_SIZE(rtl9607dq_funcs);
}

static const char *rtl9607dq_get_function_name(struct pinctrl_dev *pctldev,
					       unsigned int func)
{
	return rtl9607dq_funcs[func];
}

static int rtl9607dq_get_function_groups(struct pinctrl_dev *pctldev,
					 unsigned int func,
					 const char * const **groups,
					 unsigned int * const num_groups)
{
	struct rtl9607dq_pinctrl *pc = pinctrl_dev_get_drvdata(pctldev);

	*groups = pc->groups;
	*num_groups = NUM_PINS;

	return 0;
}

static int rtl9607dq_set_mux(struct pinctrl_dev *pctldev, unsigned int func,
			     unsigned int pin)
{
	struct rtl9607dq_pinctrl *pc = pinctrl_dev_get_drvdata(pctldev);
	u32 bit = BIT(pin % PINS_PER_BANK);

	/* a PMUX bit enables its function, a GPIO_MUX bit makes the pin a GPIO */
	if (pin >= GPIO_PINS)
		return regmap_assign_bits(pc->glb,
					  GLB_PIN_MUX + (pin - GPIO_PINS) / PINS_PER_BANK * 4,
					  bit, func == RTL9607DQ_FUNC_MULTI);

	if (!rtl9607dq_gpio_pin_valid(pin))
		return -EINVAL;

	return regmap_assign_bits(pc->glb, GLB_GPIO_MUX + pin / PINS_PER_BANK * 4,
				  bit, func == RTL9607DQ_FUNC_GPIO);
}

/*
 * Route a pin to the GPIO block. It stays routed when the line is freed, as
 * the stock firmware leaves it.
 */
static int rtl9607dq_gpio_request_enable(struct pinctrl_dev *pctldev,
					 struct pinctrl_gpio_range *range,
					 unsigned int pin)
{
	if (pin >= GPIO_PINS)
		return -EINVAL;

	return rtl9607dq_set_mux(pctldev, RTL9607DQ_FUNC_GPIO, pin);
}

static const struct pinmux_ops rtl9607dq_pinmux_ops = {
	.get_functions_count = rtl9607dq_get_functions_count,
	.get_function_name = rtl9607dq_get_function_name,
	.get_function_groups = rtl9607dq_get_function_groups,
	.set_mux = rtl9607dq_set_mux,
	.gpio_request_enable = rtl9607dq_gpio_request_enable,
};

static int rtl9607dq_pinctrl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pinctrl_pin_desc *pins;
	struct rtl9607dq_pinctrl *pc;
	struct pinctrl_dev *pctldev;
	unsigned int i;

	pc = devm_kzalloc(dev, sizeof(*pc), GFP_KERNEL);
	if (!pc)
		return -ENOMEM;

	pc->glb = syscon_node_to_regmap(dev->parent->of_node);
	if (IS_ERR(pc->glb))
		return dev_err_probe(dev, PTR_ERR(pc->glb), "no GLB syscon\n");

	pins = devm_kcalloc(dev, NUM_PINS, sizeof(*pins), GFP_KERNEL);
	if (!pins)
		return -ENOMEM;

	/* GPIO_bnn and PMUX_bnn: bank and pin, as the Realtek SDK names them */
	for (i = 0; i < NUM_PINS; i++) {
		bool gpio = i < GPIO_PINS;
		unsigned int n = gpio ? i : i - GPIO_PINS;

		pins[i].number = i;
		pins[i].name = devm_kasprintf(dev, GFP_KERNEL, "%s_%u%02u",
					      gpio ? "GPIO" : "PMUX",
					      n / PINS_PER_BANK,
					      n % PINS_PER_BANK);
		if (!pins[i].name)
			return -ENOMEM;
		pc->groups[i] = pins[i].name;
	}

	pc->desc.name = dev_name(dev);
	pc->desc.owner = THIS_MODULE;
	pc->desc.pins = pins;
	pc->desc.npins = NUM_PINS;
	pc->desc.pctlops = &rtl9607dq_pinctrl_ops;
	pc->desc.pmxops = &rtl9607dq_pinmux_ops;

	pctldev = devm_pinctrl_register(dev, &pc->desc, pc);

	return PTR_ERR_OR_ZERO(pctldev);
}

static const struct of_device_id rtl9607dq_pinctrl_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-pinctrl" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_pinctrl_of_match);

static struct platform_driver rtl9607dq_pinctrl_driver = {
	.probe = rtl9607dq_pinctrl_probe,
	.driver = {
		.name = "rtl9607dq-pinctrl",
		.of_match_table = rtl9607dq_pinctrl_of_match,
	},
};
module_platform_driver(rtl9607dq_pinctrl_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ pin multiplexing driver");
MODULE_LICENSE("GPL");
