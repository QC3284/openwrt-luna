/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#ifndef TAURUS_DDR_H
#define TAURUS_DDR_H

#include <stdint.h>

#include <lib/mmio.h>
#include <lib/utils_def.h>

struct taurus_ddr {
	uint32_t chip_id;
	uint32_t dram_type;
	uint32_t freq_mhz;
	uint32_t dq_width;
	uint32_t dram_size;	/* address mask, e.g. 0x1fffffff for 4 Gbit */
};

extern struct taurus_ddr taurus_ddr;

static inline void clrsetbits(uintptr_t reg, uint32_t clr, uint32_t set)
{
	mmio_write_32(reg, (mmio_read_32(reg) & ~clr) | set);
}

/* value v in bits hi:lo of a register image */
#define FLD(hi, lo, v)		(((uint32_t)(v) << (lo)) & GENMASK_32(hi, lo))
#define FMASK(hi, lo)		GENMASK_32(hi, lo)

int taurus_ddr_init(void);
int taurus_ddr_train(void);
void taurus_ddr_test(void);

/* rxi316_taurus_params.c */
void taurus_rxi316_init(void);
void taurus_rxi316_set_size(uint32_t size);

void taurus_ddr_set_csr(unsigned int mode, unsigned int dpin);
void taurus_ddr_set_pi(unsigned int idx, int val);
unsigned int taurus_ddr_get_pi(unsigned int idx);
void taurus_ddr_dpi_update(void);
void taurus_ddr_set_rx_dly(unsigned int group, unsigned int edge, unsigned int t0,
			   unsigned int t1, unsigned int t2, unsigned int t3);
void taurus_ddr_set_dqsen(unsigned int lane, unsigned int val);
unsigned int taurus_ddr_get_dqsen(unsigned int lane);

#endif /* TAURUS_DDR_H */
