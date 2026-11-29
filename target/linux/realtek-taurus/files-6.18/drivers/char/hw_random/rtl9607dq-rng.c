// SPDX-License-Identifier: GPL-2.0
/*
 * Realtek RTL9607DQ (Cortina Access Taurus) true random number generator
 *
 * Based on the taurus-trng driver of the Realtek GPL source, as published
 * in crysister/rtl9617c-immortalwrt.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/hw_random.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#define GLB_GLOBAL_CONFIG	0xc0
#define  GLB_TRNG_PD		BIT(20)

#define RNG_CTRL		0x00
#define  RNG_CTRL_SRST		BIT(0)
#define  RNG_CTRL_CORR_BYPASS	BIT(2)
#define  RNG_CTRL_CALI_SRST	BIT(3)
#define  RNG_CTRL_LFSR_BYPASS	BIT(16)
#define  RNG_CTRL_ST_EN		BIT(18)
#define  RNG_CTRL_OPT1		BIT(30)
#define RNG_RETURN0		0x1c
#define  RNG_OUT_READY		BIT(0)
#define RNG_RESULT		0x28
#define RNG_ST_RETURN		0x40
#define RNG_INT			0x54
#define  RNG_INT_PARITY		BIT(2)
#define  RNG_INT_ST_ERR		BIT(3)
#define RNG_INT_EN		0x64

struct rtl9607dq_rng {
	struct hwrng rng;
	void __iomem *base;
	struct device *dev;
};

static void rtl9607dq_rng_reset(struct rtl9607dq_rng *priv, u32 bits)
{
	u32 ctrl = readl(priv->base + RNG_CTRL);

	writel(ctrl | bits, priv->base + RNG_CTRL);
	writel(ctrl & ~bits, priv->base + RNG_CTRL);
}

static int rtl9607dq_rng_read(struct hwrng *rng, void *buf, size_t max,
			      bool wait)
{
	struct rtl9607dq_rng *priv = container_of(rng, struct rtl9607dq_rng, rng);
	size_t read = 0;
	u32 val;

	while (max - read >= sizeof(u32)) {
		if (!(readl(priv->base + RNG_RETURN0) & RNG_OUT_READY) &&
		    (!wait || readl_poll_timeout_atomic(priv->base + RNG_RETURN0,
							val, val & RNG_OUT_READY,
							3, 1500)))
			break;

		*(u32 *)(buf + read) = readl(priv->base + RNG_RESULT);
		read += sizeof(u32);
	}

	return read;
}

static irqreturn_t rtl9607dq_rng_irq(int irq, void *data)
{
	struct rtl9607dq_rng *priv = data;
	u32 status = readl(priv->base + RNG_INT);

	if (status & RNG_INT_PARITY) {
		rtl9607dq_rng_reset(priv, RNG_CTRL_SRST);
	} else if (status & RNG_INT_ST_ERR) {
		dev_warn_ratelimited(priv->dev, "self test error %#x\n",
				     readl(priv->base + RNG_ST_RETURN) & 0xf);
		writel(0, priv->base + RNG_ST_RETURN);
	}
	writel(status, priv->base + RNG_INT);

	return IRQ_HANDLED;
}

static int rtl9607dq_rng_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct rtl9607dq_rng *priv;
	struct regmap *glb;
	u32 ctrl;
	int irq, ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->dev = dev;

	priv->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->base))
		return PTR_ERR(priv->base);

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	glb = syscon_regmap_lookup_by_phandle(dev->of_node, "realtek,glb");
	if (IS_ERR(glb))
		return dev_err_probe(dev, PTR_ERR(glb), "no GLB syscon\n");

	ret = regmap_clear_bits(glb, GLB_GLOBAL_CONFIG, GLB_TRNG_PD);
	if (ret)
		return ret;

	ctrl = readl(priv->base + RNG_CTRL);
	writel(ctrl | RNG_CTRL_SRST | RNG_CTRL_CALI_SRST, priv->base + RNG_CTRL);
	usleep_range(1000, 2000);
	/* self test off, LFSR and corrector in the path */
	ctrl &= ~(RNG_CTRL_SRST | RNG_CTRL_CALI_SRST | RNG_CTRL_ST_EN |
		  RNG_CTRL_OPT1 | RNG_CTRL_LFSR_BYPASS | RNG_CTRL_CORR_BYPASS);
	writel(ctrl, priv->base + RNG_CTRL);

	writel(0, priv->base + RNG_INT_EN);
	ret = devm_request_irq(dev, irq, rtl9607dq_rng_irq, 0, dev_name(dev),
			       priv);
	if (ret)
		return ret;
	writel(RNG_INT_PARITY | RNG_INT_ST_ERR, priv->base + RNG_INT_EN);

	priv->rng.name = dev_name(dev);
	priv->rng.read = rtl9607dq_rng_read;

	return devm_hwrng_register(dev, &priv->rng);
}

static const struct of_device_id rtl9607dq_rng_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-rng" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_rng_of_match);

static struct platform_driver rtl9607dq_rng_driver = {
	.probe = rtl9607dq_rng_probe,
	.driver = {
		.name = "rtl9607dq-rng",
		.of_match_table = rtl9607dq_rng_of_match,
	},
};
module_platform_driver(rtl9607dq_rng_driver);

MODULE_DESCRIPTION("Realtek RTL9607DQ true random number generator");
MODULE_LICENSE("GPL");
