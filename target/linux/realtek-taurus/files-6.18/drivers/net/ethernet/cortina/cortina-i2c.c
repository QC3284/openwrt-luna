// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2015 Cortina-Access Limited
 * Copyright (C) BRULE Herman <alpha_one_x86@first-world.info>
 *
 * Register access to the BOSA laser driver and the transceiver DDM, on the
 * I2C bus the "i2c-bus" property of the PON node names.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/i2c.h>
#include <linux/of.h>

#include "cortina-i2c.h"

static struct i2c_adapter *cgi2c_adap;

/* the BOSA is programmed before ranging, so the GPON probe waits for the bus */
int cg_i2c_init(struct device *dev)
{
	struct device_node *np;

	if (cgi2c_adap)
		return 0;

	np = of_parse_phandle(dev->of_node, "i2c-bus", 0);
	if (!np)
		return -ENODEV;

	cgi2c_adap = of_get_i2c_adapter_by_node(np);
	of_node_put(np);

	return cgi2c_adap ? 0 : -EPROBE_DEFER;
}

void cg_i2c_exit(void)
{
	if (cgi2c_adap)
		i2c_put_adapter(cgi2c_adap);
	cgi2c_adap = NULL;
}

int cg_i2c_write_byte(u8 addr, u8 reg, u8 val)
{
	union i2c_smbus_data data = { .byte = val };

	if (!cgi2c_adap)
		return -ENODEV;

	return i2c_smbus_xfer(cgi2c_adap, addr, 0, I2C_SMBUS_WRITE, reg,
			      I2C_SMBUS_BYTE_DATA, &data);
}

int cg_i2c_read_byte(u8 addr, u8 reg, u8 *val)
{
	union i2c_smbus_data data;
	int ret;

	if (!cgi2c_adap)
		return -ENODEV;

	ret = i2c_smbus_xfer(cgi2c_adap, addr, 0, I2C_SMBUS_READ, reg,
			     I2C_SMBUS_BYTE_DATA, &data);
	if (!ret)
		*val = data.byte;

	return ret;
}
