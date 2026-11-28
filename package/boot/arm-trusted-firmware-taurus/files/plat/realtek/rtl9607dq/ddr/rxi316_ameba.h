/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * What the ported Ameba rxi316 code expects from its SoC layer.
 */

#ifndef RXI316_AMEBA_H
#define RXI316_AMEBA_H

#include <stdint.h>

#include <common/debug.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define __IO	volatile
#define __I	volatile const
#define __O	volatile

#include "ameba_ddrc.h"
#include "ameba_ddr_device.h"

/* the rxi316 backend registers of the RTL9607DQ */
#define DDRC_DEV		((DDRC_TypeDef *)0xf4310000UL)

#define RTK_LOGE(tag, ...)	ERROR(__VA_ARGS__)

void rxi316_perf_tune(struct rxi316_dram_device_info *rxi316_dram_info);
void rxi316_dram_init(struct rxi316_dram_device_info *rxi316_dram_info);


#endif /* RXI316_AMEBA_H */
