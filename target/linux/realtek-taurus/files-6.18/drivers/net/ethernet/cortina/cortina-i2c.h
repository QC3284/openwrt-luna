/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2015 Cortina-Access Limited
 * Copyright (C) BRULE Herman <alpha_one_x86@first-world.info>
 *
 * Register access to the BOSA and the transceiver DDM over I2C.
 */

#ifndef _CORTINA_I2C_H_
#define _CORTINA_I2C_H_

#include <linux/types.h>

struct device;

int cg_i2c_init(struct device *dev);
void cg_i2c_exit(void);
int cg_i2c_write_byte(u8 addr, u8 reg, u8 val);
int cg_i2c_read_byte(u8 addr, u8 reg, u8 *val);

#endif /* _CORTINA_I2C_H_ */
