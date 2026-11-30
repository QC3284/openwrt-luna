// SPDX-License-Identifier: GPL-2.0-only
/*
 * CPU clock and reset driver for the GLB block of the Realtek RTL9607DQ
 * (Cortina Access) SoC.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * The Cortex-A55 cluster runs from the CPLL in the GLB syscon block. On reset
 * the PLL follows the bootstrap speed strap in GLB_STRAP. A rate change parks
 * the cluster on the FPLL-derived backup clock (F2C), reprograms the CPLL if
 * needed and waits for it to lock, then sets the Cortex post-divider and
 * switches the glitch-free mux back to the CPLL. The switching sequence
 * follows the Realtek taurus-clk driver (crysister/rtl9617c-immortalwrt).
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/build_bug.h>
#include <linux/clk-provider.h>
#include <linux/clk.h>
#include <linux/cpu.h>
#include <linux/delay.h>
#include <linux/limits.h>
#include <linux/math.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <linux/reset-controller.h>
#include <linux/stop_machine.h>

#define GLB_STRAP			0x0ac
#define  GLB_STRAP_SPEED		GENMASK(3, 1)

#define GLB_CPLLDIV			0x200
#define  GLB_CPLLDIV_CORTEX_DIVSEL	GENMASK(5, 0)
#define  GLB_CPLLDIV_DIV_OVERRIDE	BIT(6)
#define  GLB_CPLLDIV_CF_SEL		BIT(11)
#define  GLB_CPLLDIV_MODE_OVERRIDE	BIT(31)

#define GLB_CPLLMUX			0x204
#define  GLB_CPLLMUX_INIT		0xff000000

#define GLB_PEDIV			0x210
#define  GLB_PEDIV_OFFLOAD_SEL		BIT(6)

#define GLB_CPLL0			0x230
#define GLB_FPLL0			0x240
#define  GLB_PLL0_DIVN			GENMASK(7, 0)
#define  GLB_PLL0_RSTB			GENMASK(11, 10)
#define  GLB_PLL0_PREDIV		GENMASK(13, 12)

#define GLB_PLL0_DIVN_OFFSET		3
#define GLB_PLL0_PREDIV_OFFSET		2

/* reset id = bank * 32 + bit, the banks are consecutive registers */
#define GLB_PON_RESET			0x094
#define GLB_RESET_BANKS			4

/* the PLLs have no lock status bit */
#define CPLL_RESET_US			10
#define CPLL_LOCK_US			2000
#define CPU_MUX_SWITCH_US		20

struct rtl9607dq_cpu_rate {
	u8 mult;
	u8 div;
};

/* rate = parent_rate * mult / div, indexed by GLB_STRAP_SPEED */
static const struct rtl9607dq_cpu_rate rtl9607dq_strap_rates[] = {
	{ 48, 3 },	/*  400 MHz */
	{ 50, 2 },	/*  625 MHz */
	{ 56, 2 },	/*  700 MHz */
	{ 64, 2 },	/*  800 MHz */
	{ 72, 2 },	/*  900 MHz */
	{ 40, 1 },	/* 1000 MHz */
	{ 44, 1 },	/* 1100 MHz */
	{ 48, 1 },	/* 1200 MHz */
};

static_assert(ARRAY_SIZE(rtl9607dq_strap_rates) == 8);

/*
 * The strap rates, and the rates that share the CPLL setting of one of them
 * and only need the Cortex divider: 333 and 500 MHz (1000 MHz CPLL) and
 * 600 MHz (1200 MHz CPLL).
 */
static const struct rtl9607dq_cpu_rate rtl9607dq_cpu_rates[] = {
	{ 40, 3 }, { 48, 3 }, { 40, 2 }, { 48, 2 }, { 50, 2 }, { 56, 2 },
	{ 64, 2 }, { 72, 2 }, { 40, 1 }, { 44, 1 }, { 48, 1 },
};

struct rtl9607dq_cpll {
	u8 mult;
	u8 prediv;
	u8 divn;
};

/* mult = divn / prediv */
static const struct rtl9607dq_cpll rtl9607dq_cplls[] = {
	{ 40, 5, 200 },
	{ 44, 5, 220 },
	{ 48, 5, 240 },
	{ 50, 5, 250 },
	{ 56, 3, 168 },
	{ 64, 3, 192 },
	{ 72, 3, 216 },
};

struct rtl9607dq_cpu_clk {
	struct clk_hw hw;
	struct regmap *glb;
	struct notifier_block reboot_nb;
	unsigned long strap_rate;
	bool rebooting;
};

struct rtl9607dq_cpu_switch {
	struct regmap *glb;
	u8 div;
};

struct rtl9607dq_glb_reset {
	struct reset_controller_dev rcdev;
	struct regmap *glb;
};

static struct rtl9607dq_cpu_clk *to_rtl9607dq_cpu_clk(struct clk_hw *hw)
{
	return container_of(hw, struct rtl9607dq_cpu_clk, hw);
}

static unsigned long rtl9607dq_rate(unsigned long parent_rate,
				    const struct rtl9607dq_cpu_rate *r)
{
	return DIV_ROUND_CLOSEST_ULL((u64)parent_rate * r->mult, r->div);
}

static const struct rtl9607dq_cpu_rate *
rtl9607dq_find_rate(unsigned long parent_rate, unsigned long target,
		    unsigned long min_rate, unsigned long max_rate)
{
	const struct rtl9607dq_cpu_rate *best = NULL;
	unsigned long best_diff = ULONG_MAX;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rtl9607dq_cpu_rates); i++) {
		const struct rtl9607dq_cpu_rate *r = &rtl9607dq_cpu_rates[i];
		unsigned long rate = rtl9607dq_rate(parent_rate, r);

		if (rate < min_rate || rate > max_rate)
			continue;

		if (abs_diff(rate, target) < best_diff) {
			best = r;
			best_diff = abs_diff(rate, target);
		}
	}

	return best;
}

static const struct rtl9607dq_cpll *rtl9607dq_find_cpll(u8 mult)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rtl9607dq_cplls); i++)
		if (rtl9607dq_cplls[i].mult == mult)
			return &rtl9607dq_cplls[i];

	return NULL;
}

static unsigned long rtl9607dq_cpu_recalc_rate(struct clk_hw *hw,
					       unsigned long parent_rate)
{
	struct rtl9607dq_cpu_clk *cpu_clk = to_rtl9607dq_cpu_clk(hw);
	unsigned int divn, prediv, div;
	u32 cplldiv, cpll0, strap;

	if (regmap_read(cpu_clk->glb, GLB_CPLLDIV, &cplldiv))
		return 0;

	if (!(cplldiv & GLB_CPLLDIV_MODE_OVERRIDE)) {
		if (regmap_read(cpu_clk->glb, GLB_STRAP, &strap))
			return 0;

		return rtl9607dq_rate(parent_rate,
				      &rtl9607dq_strap_rates[FIELD_GET(GLB_STRAP_SPEED, strap)]);
	}

	if (regmap_read(cpu_clk->glb, GLB_CPLL0, &cpll0))
		return 0;

	divn = FIELD_GET(GLB_PLL0_DIVN, cpll0) + GLB_PLL0_DIVN_OFFSET;
	prediv = FIELD_GET(GLB_PLL0_PREDIV, cpll0) + GLB_PLL0_PREDIV_OFFSET;
	div = 1;
	if (cplldiv & GLB_CPLLDIV_DIV_OVERRIDE)
		div = max_t(u32, FIELD_GET(GLB_CPLLDIV_CORTEX_DIVSEL, cplldiv) >> 1, 1);

	return DIV_ROUND_CLOSEST_ULL((u64)parent_rate * divn, (u64)prediv * div);
}

static int rtl9607dq_cpu_determine_rate(struct clk_hw *hw,
					struct clk_rate_request *req)
{
	const struct rtl9607dq_cpu_rate *r;

	if (!req->best_parent_rate)
		return -EINVAL;

	r = rtl9607dq_find_rate(req->best_parent_rate, req->rate,
				req->min_rate, req->max_rate);
	if (!r)
		return -EINVAL;

	req->rate = rtl9607dq_rate(req->best_parent_rate, r);

	return 0;
}

/* runs with the other cores stopped: the cluster shares this clock */
static int rtl9607dq_cpu_park(void *data)
{
	struct rtl9607dq_cpu_switch *sw = data;

	regmap_set_bits(sw->glb, GLB_CPLLDIV, GLB_CPLLDIV_CF_SEL);
	udelay(CPU_MUX_SWITCH_US);

	return 0;
}

static int rtl9607dq_cpu_unpark(void *data)
{
	struct rtl9607dq_cpu_switch *sw = data;

	regmap_update_bits(sw->glb, GLB_CPLLDIV,
			   GLB_CPLLDIV_MODE_OVERRIDE | GLB_CPLLDIV_DIV_OVERRIDE |
			   GLB_CPLLDIV_CORTEX_DIVSEL,
			   GLB_CPLLDIV_MODE_OVERRIDE | GLB_CPLLDIV_DIV_OVERRIDE |
			   FIELD_PREP(GLB_CPLLDIV_CORTEX_DIVSEL, sw->div << 1));
	udelay(CPU_MUX_SWITCH_US);
	regmap_clear_bits(sw->glb, GLB_CPLLDIV, GLB_CPLLDIV_CF_SEL);
	udelay(CPU_MUX_SWITCH_US);

	return 0;
}

static int rtl9607dq_cpu_divider_switch(void *data)
{
	rtl9607dq_cpu_park(data);

	return rtl9607dq_cpu_unpark(data);
}

/*
 * All four Cortex-A55 cores run from this one clock, so a switch moves every
 * core onto F2C and back, and a CPLL relock leaves them on F2C for the lock
 * time. The other cores wait in stop_machine() meanwhile, so none of them is
 * executing while its clock source or divider changes. A divider-only switch
 * is short (about 0.36 ms); a relock adds the 2 ms lock wait, which is why
 * the OPPs avoid it.
 */
static int rtl9607dq_cpu_run_quiesced(cpu_stop_fn_t fn,
				      struct rtl9607dq_cpu_switch *sw)
{
	int ret;

	/* cpufreq may get here from CPU hotplug, which holds the lock */
	if (num_online_cpus() > 1 && cpus_read_trylock()) {
		ret = stop_machine_cpuslocked(fn, sw, NULL);
		cpus_read_unlock();
		return ret;
	}

	return fn(sw);
}

static int rtl9607dq_cpu_set_rate(struct clk_hw *hw, unsigned long rate,
				  unsigned long parent_rate)
{
	struct rtl9607dq_cpu_clk *cpu_clk = to_rtl9607dq_cpu_clk(hw);
	struct rtl9607dq_cpu_switch sw = { .glb = cpu_clk->glb };
	const struct rtl9607dq_cpu_rate *r;
	const struct rtl9607dq_cpll *pll;
	u32 cplldiv, cpll0, fpll0, pediv;
	bool cpll_ok;
	int ret;

	if (cpu_clk->rebooting)
		return -EBUSY;

	r = rtl9607dq_find_rate(parent_rate, rate, 0, ULONG_MAX);
	if (!r)
		return -EINVAL;

	pll = rtl9607dq_find_cpll(r->mult);
	if (!pll)
		return -EINVAL;
	sw.div = r->div;

	ret = regmap_read(cpu_clk->glb, GLB_CPLLDIV, &cplldiv) ?:
	      regmap_read(cpu_clk->glb, GLB_CPLL0, &cpll0) ?:
	      regmap_read(cpu_clk->glb, GLB_FPLL0, &fpll0) ?:
	      regmap_read(cpu_clk->glb, GLB_PEDIV, &pediv);
	if (ret)
		return ret;

	/* the cluster runs from F2C while the CPLL is reprogrammed */
	if (!FIELD_GET(GLB_PLL0_RSTB, fpll0))
		return -EIO;

	cpll_ok = (cplldiv & GLB_CPLLDIV_MODE_OVERRIDE) &&
		  FIELD_GET(GLB_PLL0_RSTB, cpll0) == 1 &&
		  FIELD_GET(GLB_PLL0_DIVN, cpll0) == pll->divn - GLB_PLL0_DIVN_OFFSET &&
		  FIELD_GET(GLB_PLL0_PREDIV, cpll0) == pll->prediv - GLB_PLL0_PREDIV_OFFSET;

	if (cpll_ok)
		return rtl9607dq_cpu_run_quiesced(rtl9607dq_cpu_divider_switch, &sw);

	/* the packet engine may also be clocked from the CPLL */
	if (pediv & GLB_PEDIV_OFFLOAD_SEL)
		return -EBUSY;

	ret = rtl9607dq_cpu_run_quiesced(rtl9607dq_cpu_park, &sw);
	if (ret)
		return ret;

	regmap_clear_bits(cpu_clk->glb, GLB_CPLL0, GLB_PLL0_RSTB);
	udelay(CPLL_RESET_US);
	regmap_update_bits(cpu_clk->glb, GLB_CPLL0,
			   GLB_PLL0_PREDIV | GLB_PLL0_DIVN,
			   FIELD_PREP(GLB_PLL0_PREDIV, pll->prediv - GLB_PLL0_PREDIV_OFFSET) |
			   FIELD_PREP(GLB_PLL0_DIVN, pll->divn - GLB_PLL0_DIVN_OFFSET));
	regmap_set_bits(cpu_clk->glb, GLB_CPLLDIV, GLB_CPLLDIV_MODE_OVERRIDE);
	regmap_update_bits(cpu_clk->glb, GLB_CPLL0, GLB_PLL0_RSTB,
			   FIELD_PREP(GLB_PLL0_RSTB, 1));

	if (system_state == SYSTEM_RUNNING)
		usleep_range(CPLL_LOCK_US, CPLL_LOCK_US + 500);
	else
		udelay(CPLL_LOCK_US);

	return rtl9607dq_cpu_run_quiesced(rtl9607dq_cpu_unpark, &sw);
}

static const struct clk_ops rtl9607dq_cpu_clk_ops = {
	.recalc_rate = rtl9607dq_cpu_recalc_rate,
	.determine_rate = rtl9607dq_cpu_determine_rate,
	.set_rate = rtl9607dq_cpu_set_rate,
};

/* the boot loader after a warm reboot expects the strap rate */
static int rtl9607dq_cpu_reboot(struct notifier_block *nb, unsigned long action,
				void *data)
{
	struct rtl9607dq_cpu_clk *cpu_clk =
		container_of(nb, struct rtl9607dq_cpu_clk, reboot_nb);

	clk_set_rate(cpu_clk->hw.clk, cpu_clk->strap_rate);
	cpu_clk->rebooting = true;

	return NOTIFY_DONE;
}

static int rtl9607dq_reset_update(struct reset_controller_dev *rcdev,
				  unsigned long id, bool assert)
{
	struct rtl9607dq_glb_reset *rst =
		container_of(rcdev, struct rtl9607dq_glb_reset, rcdev);

	return regmap_assign_bits(rst->glb, GLB_PON_RESET + id / 32 * 4,
				  BIT(id % 32), assert);
}

static int rtl9607dq_reset_assert(struct reset_controller_dev *rcdev,
				  unsigned long id)
{
	return rtl9607dq_reset_update(rcdev, id, true);
}

static int rtl9607dq_reset_deassert(struct reset_controller_dev *rcdev,
				    unsigned long id)
{
	return rtl9607dq_reset_update(rcdev, id, false);
}

static int rtl9607dq_reset_status(struct reset_controller_dev *rcdev,
				  unsigned long id)
{
	struct rtl9607dq_glb_reset *rst =
		container_of(rcdev, struct rtl9607dq_glb_reset, rcdev);
	u32 val;
	int ret;

	ret = regmap_read(rst->glb, GLB_PON_RESET + id / 32 * 4, &val);

	return ret ?: !!(val & BIT(id % 32));
}

static const struct reset_control_ops rtl9607dq_reset_ops = {
	.assert = rtl9607dq_reset_assert,
	.deassert = rtl9607dq_reset_deassert,
	.status = rtl9607dq_reset_status,
};

static int rtl9607dq_reset_register(struct device *dev, struct regmap *glb)
{
	struct rtl9607dq_glb_reset *rst;

	rst = devm_kzalloc(dev, sizeof(*rst), GFP_KERNEL);
	if (!rst)
		return -ENOMEM;

	rst->glb = glb;
	rst->rcdev.owner = THIS_MODULE;
	rst->rcdev.ops = &rtl9607dq_reset_ops;
	rst->rcdev.of_node = dev->of_node;
	rst->rcdev.nr_resets = GLB_RESET_BANKS * 32;

	return devm_reset_controller_register(dev, &rst->rcdev);
}

static const struct clk_parent_data rtl9607dq_cpu_parent[] = {
	{ .index = 0 },
};

static int rtl9607dq_clk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_init_data init = {};
	struct rtl9607dq_cpu_clk *cpu_clk;
	int ret;

	cpu_clk = devm_kzalloc(dev, sizeof(*cpu_clk), GFP_KERNEL);
	if (!cpu_clk)
		return -ENOMEM;

	cpu_clk->glb = syscon_node_to_regmap(dev->of_node);
	if (IS_ERR(cpu_clk->glb))
		return dev_err_probe(dev, PTR_ERR(cpu_clk->glb),
				     "failed to get GLB regmap\n");

	/* as the Realtek driver does before any rate change */
	ret = regmap_write(cpu_clk->glb, GLB_CPLLMUX, GLB_CPLLMUX_INIT);
	if (ret)
		return ret;

	init.name = "cpu";
	init.ops = &rtl9607dq_cpu_clk_ops;
	init.parent_data = rtl9607dq_cpu_parent;
	init.num_parents = ARRAY_SIZE(rtl9607dq_cpu_parent);
	init.flags = CLK_IS_CRITICAL;

	cpu_clk->hw.init = &init;

	ret = devm_clk_hw_register(dev, &cpu_clk->hw);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register CPU clock\n");

	ret = rtl9607dq_reset_register(dev, cpu_clk->glb);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register resets\n");

	cpu_clk->strap_rate = clk_hw_get_rate(&cpu_clk->hw);
	cpu_clk->reboot_nb.notifier_call = rtl9607dq_cpu_reboot;
	ret = devm_register_reboot_notifier(dev, &cpu_clk->reboot_nb);
	if (ret)
		return ret;

	return devm_of_clk_add_hw_provider(dev, of_clk_hw_simple_get,
					   &cpu_clk->hw);
}

static const struct of_device_id rtl9607dq_clk_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-glb" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_clk_of_match);

static struct platform_driver rtl9607dq_clk_driver = {
	.probe = rtl9607dq_clk_probe,
	.driver = {
		.name = "rtl9607dq-clk",
		.of_match_table = rtl9607dq_clk_of_match,
	},
};
module_platform_driver(rtl9607dq_clk_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ CPU clock and reset driver");
MODULE_LICENSE("GPL");
