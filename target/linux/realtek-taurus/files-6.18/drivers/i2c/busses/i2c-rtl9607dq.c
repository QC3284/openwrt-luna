// SPDX-License-Identifier: GPL-2.0-only
/*
 * I2C master of the Realtek RTL9607DQ (Cortina Access) SoC: the "BIW"
 * controller, an OpenCores style engine that moves one byte per command
 * strobe. A byte takes about 90 us at 100 kHz, so it is polled.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define BIW_CFG			0x00
#define  BIW_CFG_CORE_EN	BIT(0)
#define  BIW_CFG_SOFT_RESET	BIT(1)
#define  BIW_CFG_PRER		GENMASK(31, 16)	/* pclk / (5 * SCL) - 1 */
#define BIW_CTRL		0x04
#define  BIW_CTRL_DONE		BIT(0)	/* write back to clear */
#define  BIW_CTRL_NAK		BIT(3)	/* NAK the byte read */
#define  BIW_CTRL_WRITE		BIT(4)
#define  BIW_CTRL_READ		BIT(5)
#define  BIW_CTRL_STOP		BIT(6)
#define  BIW_CTRL_START		BIT(7)
#define BIW_TXR			0x08
#define BIW_RXR			0x0c
#define BIW_ACK			0x10
#define  BIW_ACK_AL		BIT(0)	/* arbitration lost */
#define  BIW_ACK_BUSY		BIT(1)
#define  BIW_ACK_RXNAK		BIT(2)	/* the slave NAKed */
#define BIW_IE0			0x14
#define BIW_IE1			0x1c

#define BIW_BYTE_TIMEOUT_US	10000
#define BIW_BUSY_TIMEOUT_US	100000

struct rtl9607dq_i2c {
	struct i2c_adapter adap;
	void __iomem *base;
	u32 prer;
};

static int rtl9607dq_i2c_cmd(struct rtl9607dq_i2c *i2c, u32 ctrl)
{
	u32 val;
	int ret;

	writel(ctrl, i2c->base + BIW_CTRL);
	ret = readl_poll_timeout(i2c->base + BIW_CTRL, val, val & BIW_CTRL_DONE,
				 10, BIW_BYTE_TIMEOUT_US);
	if (ret)
		return ret;
	writel(val, i2c->base + BIW_CTRL);

	val = readl(i2c->base + BIW_ACK);
	if (val & BIW_ACK_AL)
		return -EAGAIN;
	/* the slave acks the address and the bytes written */
	if (!(ctrl & BIW_CTRL_READ) && (val & BIW_ACK_RXNAK))
		return -ENXIO;

	return 0;
}

static int rtl9607dq_i2c_msg(struct rtl9607dq_i2c *i2c, struct i2c_msg *msg,
			     bool last)
{
	bool rd = msg->flags & I2C_M_RD;
	u32 stop;
	u16 i;
	int ret;

	writel(i2c_8bit_addr_from_msg(msg), i2c->base + BIW_TXR);
	ret = rtl9607dq_i2c_cmd(i2c, BIW_CTRL_START | BIW_CTRL_WRITE |
				(last && !msg->len ? BIW_CTRL_STOP : 0));
	if (ret)
		return ret;

	for (i = 0; i < msg->len; i++) {
		stop = last && i == msg->len - 1 ? BIW_CTRL_STOP : 0;

		if (rd) {
			ret = rtl9607dq_i2c_cmd(i2c, BIW_CTRL_READ | stop |
						(i == msg->len - 1 ? BIW_CTRL_NAK : 0));
			if (ret)
				return ret;
			msg->buf[i] = readl(i2c->base + BIW_RXR);
		} else {
			writel(msg->buf[i], i2c->base + BIW_TXR);
			ret = rtl9607dq_i2c_cmd(i2c, BIW_CTRL_WRITE | stop);
			if (ret)
				return ret;
		}
	}

	return 0;
}

static int rtl9607dq_i2c_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs,
			      int num)
{
	struct rtl9607dq_i2c *i2c = i2c_get_adapdata(adap);
	u32 val;
	int i, ret;

	ret = readl_poll_timeout(i2c->base + BIW_ACK, val, !(val & BIW_ACK_BUSY),
				 10, BIW_BUSY_TIMEOUT_US);
	if (ret)
		return -EBUSY;

	for (i = 0; i < num; i++) {
		ret = rtl9607dq_i2c_msg(i2c, &msgs[i], i == num - 1);
		if (ret) {
			/* release the bus for the next transfer */
			rtl9607dq_i2c_cmd(i2c, BIW_CTRL_STOP);
			return ret;
		}
	}

	return num;
}

static u32 rtl9607dq_i2c_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C | I2C_FUNC_SMBUS_EMUL;
}

static const struct i2c_algorithm rtl9607dq_i2c_algo = {
	.xfer = rtl9607dq_i2c_xfer,
	.functionality = rtl9607dq_i2c_func,
};

static void rtl9607dq_i2c_hw_init(struct rtl9607dq_i2c *i2c)
{
	u32 cfg = readl(i2c->base + BIW_CFG);

	/* the boot loader may have left it running */
	if (cfg & BIW_CFG_CORE_EN) {
		writel(cfg | BIW_CFG_SOFT_RESET, i2c->base + BIW_CFG);
		msleep(50);
		writel(cfg & ~BIW_CFG_SOFT_RESET, i2c->base + BIW_CFG);
	}

	writel(FIELD_PREP(BIW_CFG_PRER, i2c->prer) | BIW_CFG_CORE_EN,
	       i2c->base + BIW_CFG);
	msleep(50);
	writel(0, i2c->base + BIW_IE0);
	writel(0, i2c->base + BIW_IE1);
}

static int rtl9607dq_i2c_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct rtl9607dq_i2c *i2c;
	struct i2c_timings t;
	struct clk *clk;

	i2c = devm_kzalloc(dev, sizeof(*i2c), GFP_KERNEL);
	if (!i2c)
		return -ENOMEM;

	i2c->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(i2c->base))
		return PTR_ERR(i2c->base);

	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "no clock\n");

	i2c_parse_fw_timings(dev, &t, true);
	if (!t.bus_freq_hz || t.bus_freq_hz > I2C_MAX_FAST_MODE_FREQ)
		return dev_err_probe(dev, -EINVAL, "unsupported bus frequency\n");
	i2c->prer = DIV_ROUND_UP(clk_get_rate(clk), 5 * t.bus_freq_hz) - 1;

	rtl9607dq_i2c_hw_init(i2c);

	i2c->adap.owner = THIS_MODULE;
	i2c->adap.algo = &rtl9607dq_i2c_algo;
	i2c->adap.dev.parent = dev;
	i2c->adap.dev.of_node = dev->of_node;
	strscpy(i2c->adap.name, dev_name(dev), sizeof(i2c->adap.name));
	i2c_set_adapdata(&i2c->adap, i2c);

	return devm_i2c_add_adapter(dev, &i2c->adap);
}

static const struct of_device_id rtl9607dq_i2c_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_i2c_of_match);

static struct platform_driver rtl9607dq_i2c_driver = {
	.probe = rtl9607dq_i2c_probe,
	.driver = {
		.name = "rtl9607dq-i2c",
		.of_match_table = rtl9607dq_i2c_of_match,
	},
};
module_platform_driver(rtl9607dq_i2c_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ I2C master driver");
MODULE_LICENSE("GPL");
