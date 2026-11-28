/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * DDR3 bring-up of the RTL9607DQ (Realtek rxi316 controller and its DDR PHY)
 * for BL2. The controller part follows Realtek's ameba-rtos rxi316 driver
 * (rxi316_dram_init.c); the PHY sequence, the Taurus parameters and the
 * training are written from the behaviour of the stock BL2 on this SoC and
 * checked against it register for register in an emulator.
 */

#include <stdint.h>

#include <common/debug.h>

#include <arch_helpers.h>
#include <drivers/delay_timer.h>
#include <lib/mmio.h>
#include <lib/utils_def.h>

#include "rxi316_regs.h"
#include "taurus_ddr.h"

#define JTAG_ID_BGA15		0x6706d8f3U
#define CKREF_MHZ		25U

struct taurus_ddr taurus_ddr;


static int ddr_param_setting(void)
{
	struct taurus_ddr *d = &taurus_ddr;

	d->chip_id = mmio_read_32(GLOBAL_JTAG_ID);
	mmio_write_32(GLOBAL_GPIO_MUX_4, 2);
	mmio_write_32(PER_GPIO4_CFG, 0xffffffffU);
	udelay(100);

	if (mmio_read_32(GLOBAL_GPI_STATUS4) & BIT_32(1)) {
		ERROR("DDR: DDR4 is not supported\n");
		return -1;
	}
	if (d->chip_id != JTAG_ID_BGA15) {
		ERROR("DDR: unknown package (JTAG ID)\n");
		return -1;
	}

	d->dram_type = 3;
	d->freq_mhz = 933;
	d->dq_width = 16;

	VERBOSE("DDR: BGA15 package, DDR%u, %u MHz, %u-bit\n", d->dram_type, d->freq_mhz,
		d->dq_width);
	return 0;
}

/* PLL N/F divider for a 25 MHz reference, as in Ameba DDR_PHY_DLL_CLK_DIV */
static void ddr_pll_divider(uint32_t mhz)
{
	uint32_t n = mhz / CKREF_MHZ - 3U;
	uint32_t f = (mhz * 2048U - CKREF_MHZ * (n + 3U) * 2048U) / CKREF_MHZ;

	clrsetbits(DPI_SSC3, 0xffffU, n | n << 8);
	clrsetbits(DPI_SSC2, 0x07ff07ffU, f | f << 16);
}

/*
 * Post-PI phase selects (DPI_PLL_PI0..3, 5 bits each). The index is the PI
 * number of the stock driver: 0/6/7/8 in PI0, 9/10/12 in PI1, 2/13/14/15 in
 * PI2, 1/3 in PI3. Negative values wrap modulo 32.
 */
static const struct {
	uintptr_t reg;
	uint8_t lo;
} pi_sel[16] = {
	[0] = { DPI_PLL_PI0, 0 },  [6] = { DPI_PLL_PI0, 8 },
	[7] = { DPI_PLL_PI0, 16 }, [8] = { DPI_PLL_PI0, 24 },
	[9] = { DPI_PLL_PI1, 0 },  [10] = { DPI_PLL_PI1, 8 },
	[12] = { DPI_PLL_PI1, 16 },
	[13] = { DPI_PLL_PI2, 0 }, [14] = { DPI_PLL_PI2, 8 },
	[15] = { DPI_PLL_PI2, 16 }, [2] = { DPI_PLL_PI2, 24 },
	[3] = { DPI_PLL_PI3, 0 },  [1] = { DPI_PLL_PI3, 8 },
};

void taurus_ddr_set_pi(unsigned int idx, int val)
{
	if (idx >= ARRAY_SIZE(pi_sel) || pi_sel[idx].reg == 0U)
		return;
	clrsetbits(pi_sel[idx].reg, 0x1fU << pi_sel[idx].lo,
		   ((uint32_t)val & 0x1fU) << pi_sel[idx].lo);
}

unsigned int taurus_ddr_get_pi(unsigned int idx)
{
	return mmio_read_32(pi_sel[idx].reg) >> pi_sel[idx].lo & 0x1fU;
}

static void ddr_pi_defaults(void)
{
	/* CK, command and DQS phases at 0, the DQ phases one PI step later */
	static const struct { uint8_t idx, val; } def[] = {
		{ 0, 0 }, { 6, 6 }, { 2, 0 }, { 3, 0 }, { 7, 0 }, { 8, 0 },
		{ 12, 8 }, { 13, 8 }, { 10, 0 }, { 9, 0 }, { 14, 8 }, { 15, 8 },
	};

	for (unsigned int i = 0; i < ARRAY_SIZE(def); i++)
		taurus_ddr_set_pi(def[i].idx, def[i].val);
}

static void ddr_pll_init(void)
{
	clrsetbits(DPI_CRT_RST_CTL, 0, BIT_32(0));		/* PLL LDO out of reset */
	udelay(10);
	clrsetbits(DPI_PLL_CTL6, 0, 0x3U);
	clrsetbits(DPI_PLL_CTL2, 0xffU, 0);			/* clocks on */
	/* charge pump, loop filter and LDO for 933 MHz */
	clrsetbits(DPI_PLL_CTL3,
		   FMASK(2, 2) | FMASK(11, 8) | FMASK(24, 23) | FMASK(27, 25) |
		   FMASK(21, 19) | FMASK(17, 16) | FMASK(22, 22) | FMASK(7, 4) |
		   FMASK(12, 12) | FMASK(15, 13) | FMASK(1, 0),
		   FLD(1, 0, 3) | FLD(2, 2, 1) |	/* CCO_BAND, CCO_KVCO */
		   FLD(7, 4, 7) |			/* ICP */
		   FLD(11, 8, 5) |			/* LOOP_PI_ISEL */
		   FLD(12, 12, 1) | FLD(15, 13, 2) |	/* LPF_CP, LPF_SR */
		   FLD(21, 19, 3) |			/* PLL_LDO_VSEL */
		   FLD(22, 22, 1) |			/* PLL_SEL_CPMODE */
		   FLD(24, 23, 1) | FLD(27, 25, 1));	/* POST_PI_BIAS, POST_PI_RL/RS */
	ddr_pll_divider(taurus_ddr.freq_mhz);
	ddr_pi_defaults();

	/* DDR3 pin mux for BGA15, then the DPI DDR3 mode bit */
	clrsetbits(DPI_CRT_CTL, ~0xf7fab63fU, 0x40000020U);
	clrsetbits(DPI_CRT_CTL, 0, BIT_32(0));

	/* TX/RX async FIFO start points (0 at 933 MHz) */
	clrsetbits(DPI_AFIFO_STR_0, ~(BIT_32(31) | BIT_32(27) | BIT_32(7) | BIT_32(3)), 0);
	mmio_write_32(DPI_AFIFO_STR_SEL, 0x08020000U);
	clrsetbits(DPI_AFIFO_STR_1, 0x7fU & ~BIT_32(3), 0x300000U | 0x30U | 0x2U);
	udelay(100);

	/* bring up the PLL and the DPI, as Ameba DDR_PHY_CRT_Init */
	clrsetbits(DPI_CRT_RST_CTL, 0, BIT_32(1));		/* SSC NF code sync */
	clrsetbits(DPI_PLL_CTL1, 0, BIT_32(31));		/* mck_mc */
	clrsetbits(DPI_CRT_RST_CTL, BIT_32(3), 0);		/* ptr_rst_n = 0 */
	clrsetbits(DPI_CRT_RST_CTL, 0, BIT_32(2) | BIT_32(3));	/* rst_n, ptr_rst_n */
	clrsetbits(DPI_SSC3, 0, BIT_32(26));			/* toggle OC_EN */
	clrsetbits(DPI_SSC3, BIT_32(26), 0);
	clrsetbits(DPI_SSC0, 0, BIT_32(3));			/* SSC flag init */
	clrsetbits(DPI_PLL_CTL0, 0, 0x1fffU);			/* mck clocks */
	udelay(60);
	clrsetbits(DPI_PLL_CTL1, 0, 0x70000U);			/* clock outputs */
	clrsetbits(DPI_CRT_CTL, ~0xf7fbf7ffU, 0);
	udelay(150);

	while (mmio_read_32(PCTL_PHY_STAT) != 1U)
		ERROR("DDR: PLL not stable\n");
	mmio_write_32(PCTL_RTK_PHY_INIT_CNTL, 0xf03);
}

/* latch the new delay settings into the PHY (DPI_CTRL_1 write enables) */
void taurus_ddr_dpi_update(void)
{
	clrsetbits(DPI_DPI_CTRL_1, 0, 0xfU);
}

/*
 * RX DQS input delay of four DQ bits (group: 0 = DQ0-3, 1 = DQ4-7,
 * 2 = DQ8-11, 3 = DQ12-15), rising (edge 0) or falling (edge 1).
 */
void taurus_ddr_set_rx_dly(unsigned int group, unsigned int edge,
			   unsigned int t0, unsigned int t1, unsigned int t2,
			   unsigned int t3)
{
	static const uintptr_t reg[2][4] = {
		{ DPI_RW01_DQS_IN_DLY_0_0, DPI_RW01_DQS_IN_DLY_1_0,
		  DPI_RW01_DQS_IN_DLY_0_1, DPI_RW01_DQS_IN_DLY_1_1 },
		{ DPI_RW01_DQS_IN_DLY_2_0, DPI_RW01_DQS_IN_DLY_3_0,
		  DPI_RW01_DQS_IN_DLY_2_1, DPI_RW01_DQS_IN_DLY_3_1 },
	};

	if (group < 4 && edge < 2)
		clrsetbits(reg[edge][group], 0x1f1f1f1fU,
			   (t0 & 0x1f) | (t1 & 0x1f) << 8 | (t2 & 0x1f) << 16 | (t3 & 0x1f) << 24);
	taurus_ddr_dpi_update();
}

static const uintptr_t read_ctrl_0[2] = { DPI_RW01_READ_CTRL_0_0, DPI_RW01_READ_CTRL_0_1 };

/* DQS enable (gate) delay of a byte lane, in READ_CTRL_0[6:0] */
void taurus_ddr_set_dqsen(unsigned int lane, unsigned int val)
{
	if (val >> 7)
		ERROR("DDR: DQS gate value %u out of range\n", val);
	clrsetbits(read_ctrl_0[lane], 0x7fU, val & 0x7fU);
	taurus_ddr_dpi_update();
}

unsigned int taurus_ddr_get_dqsen(unsigned int lane)
{
	return mmio_read_32(read_ctrl_0[lane]) & 0x7fU;
}

static void ddr_phy_defaults(void)
{
	clrsetbits(DPI_DPI_CTRL_2, 0, BIT_32(28));
	clrsetbits(DPI_RW01_DQ_IO_CTL_2_0, 0xf000U, 0x1000U);
	clrsetbits(DPI_RW01_DQ_IO_CTL_2_1, 0xf000U, 0x1000U);
	/* DDR3 VREF for both lanes and the CA pads */
	clrsetbits(DPI_PAD_BUS_2, 0x00fefefeU, 0x16U << 1 | 0x16U << 9 | 0x16U << 17);

	for (unsigned int edge = 0; edge < 2; edge++)
		for (unsigned int g = 0; g < 4; g++)
			taurus_ddr_set_rx_dly(g, edge, 0xd, 0xd, 0xd, 0xd);

	clrsetbits(DPI_RW01_READ_CTRL_0_0, 0x7c000000U, 0x18000000U);
	clrsetbits(DPI_RW01_READ_CTRL_0_1, 0x7c000000U, 0x18000000U);
	clrsetbits(DPI_RW01_DQ_IO_CTL_1_0, 0, BIT_32(0));	/* no read DBI */
	clrsetbits(DPI_RW01_DQ_IO_CTL_1_1, 0, BIT_32(0));
	clrsetbits(DPI_READ_CTRL_1, 0x3fU, 6);			/* tm_rd_fifo default */
	taurus_ddr_set_dqsen(0, 3);
	taurus_ddr_set_dqsen(1, 3);

	clrsetbits(DPI_DPI_CTRL_0, 0xfU, 0x2U | BIT_32(21));	/* fw_set_mode 2 */
	clrsetbits(DPI_DPI_CTRL_0, BIT_32(28) | BIT_32(15) | BIT_32(20), 0x30U);
	clrsetbits(DPI_RW01_READ_CTRL_2_0, 0, 0xc00000U);
	clrsetbits(DPI_RW01_READ_CTRL_2_1, 0, 0xc00000U);
	clrsetbits(DPI_DPI_CTRL_1, 0, 0xc0000000U);
	taurus_ddr_dpi_update();
}

/* ZQ pad sets: driver (OCD) and termination (ODT) targets for DDR3 */
static const struct {
	const char *name;
	uint16_t ocd, odt;
} zq_set[6] = {
	{ "CK   ", 0x128, 0x028 }, { "CA   ", 0x11e, 0x010 },
	{ "DQ   ", 0x030, 0x014 }, { "DQS  ", 0x114, 0x014 },
	{ "DQS_H", 0x11e, 0x010 }, { "DQS_L", 0x020, 0x008 },
};

/* PAD_CTRL_PROG, calibration engine setup before a run */
static void zq_prepare(uint32_t prog_clr, uint32_t prog_set)
{
	clrsetbits(DPI_PAD_CTRL_PROG, prog_clr, prog_set);
	mmio_write_32(DPI_ZQ_NOCD2, 0);
	clrsetbits(DPI_DPI_CTRL_0, 0x3U, 0x2U);
	clrsetbits(DPI_CRT_CTL, 0, BIT_32(12));
	clrsetbits(DPI_PAD_BUS_1, 0x7fU, 0);
}

static void ddr_zq_calibration(void)
{
	unsigned int i;
	uint32_t st;
	int n;

	/* internal 480 ohm reference first */
	zq_prepare(0x06080000U, 0x04000080U);
	clrsetbits(DPI_PAD_BUS_0, 0x27e40000U, 0x1ee00000U);
	taurus_ddr_dpi_update();
	udelay(50000);
	clrsetbits(DPI_PAD_CTRL_PROG, 0, BIT_32(16));
	udelay(50);
	VERBOSE("DDR: RZQ 480 code 0x%x\n", mmio_read_32(DPI_PAD_RZCTRL_STATUS) >> 1);
	clrsetbits(DPI_PAD_CTRL_PROG, BIT_32(16), 0);

	mmio_write_32(DPI_ODT_TTCP1_SET0, 0);
	mmio_write_32(DPI_ODT_TTCN1_SET0, 0);
	mmio_write_32(DPI_OCDP1_SET0, 0);
	mmio_write_32(DPI_OCDN1_SET0, 0);
	for (i = 0; i < ARRAY_SIZE(zq_set); i++) {
		uintptr_t reg = DPI_PAD_CTRL_ZPROG_0 + 4U * i;

		clrsetbits(reg, 0x073f073fU,
			   (zq_set[i].odt >> 8 & 7U) << 24 | (zq_set[i].odt & 0x3fU) << 16 |
			   (zq_set[i].ocd >> 8 & 7U) << 8 | (zq_set[i].ocd & 0x3fU));
	}

	/* then each pad set against the external ZQ resistor */
	zq_prepare(0x06090000U, 0x0c000080U);
	clrsetbits(DPI_PAD_BUS_0, 0x27e40000U, 0x1e400000U);
	taurus_ddr_dpi_update();
	udelay(50000);
	for (i = 0; i < ARRAY_SIZE(zq_set); i++) {
		clrsetbits(DPI_PAD_CTRL_PROG, 0x7U << 28, i << 28);
		clrsetbits(DPI_PAD_CTRL_PROG, 0, BIT_32(24));
		udelay(50);
		for (n = 3; n > 0; n--)
			if (mmio_read_32(DPI_PAD_ZCTRL_STATUS) & BIT_32(31))
				break;
		if (n == 0)
			ERROR("DDR: ZQ calibration timeout\n");
		VERBOSE("DDR: ZQ %s OCD 0x%03x ODT 0x%03x result 0x%08x\n",
		       zq_set[i].name, zq_set[i].ocd, zq_set[i].odt,
		       mmio_read_32(DPI_PAD_ZCTRL_RESULT));
		st = mmio_read_32(DPI_PAD_ZCTRL_STATUS);
		if (st != BIT_32(31))
			ERROR("DDR: ZQ calibration failed (status 0x%x)\n", st);
		clrsetbits(DPI_PAD_CTRL_PROG, BIT_32(24), 0);
	}

	/* fixed driver strength and termination selects for DDR3 */
	clrsetbits(DPI_OCDP1_SET0, 0xff000000U, 0);
	clrsetbits(DPI_OCDN1_SET0, 0xff000000U, 0);
	mmio_write_32(DPI_DQS_OCD_SEL_0, 0x33333333U);
	mmio_write_32(DPI_DQS_OCD_SEL_1, 0x33333333U);
	mmio_write_32(DPI_DQS_OCD_SEL_2_0, 0x33333333U);
	mmio_write_32(DPI_DQS_OCD_SEL_2_1, 0x77777777U);
	mmio_write_32(DPI_DQS_P_ODT_SEL_0, 0x33443344U);
	mmio_write_32(DPI_DQS_P_ODT_SEL_1, 0x33443344U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_0, 0x44334433U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_1, 0x44334433U);
	mmio_write_32(DPI_DQ_OCD_SEL_0, 0x22222222U);
	mmio_write_32(DPI_DQ_OCD_SEL_1, 0x22222222U);
	mmio_write_32(DPI_DQ_OCD_SEL_2_0, 0x22222222U);
	mmio_write_32(DPI_DQ_OCD_SEL_2_1, 0x77777777U);
	mmio_write_32(DPI_DQ_ODT_SEL_0, 0x22222222U);
	mmio_write_32(DPI_DQ_ODT_SEL_1, 0x22222222U);
	mmio_write_32(DPI_CK_OCD_SEL, 0);
	mmio_write_32(DPI_ADR_OCD_SEL, 0x11111111U);
	mmio_write_32(DPI_CKE_OCD_SEL, 0x11111111U);
	for (i = 0; i < 9; i++)
		mmio_write_32(DPI_OCD_SEL_0 + 4U * i, 0x11111111U);
	mmio_write_32(DPI_ODT_SEL_0, 0x77777777U);
	mmio_write_32(DPI_CKE_ODT_SEL, 0x77777777U);
	mmio_write_32(DPI_CLK_ODT_SEL, 0x77777777U);
	mmio_write_32(DPI_ADR_ODT_SEL, 0x77777777U);
	mmio_write_32(DPI_CS_SEL_EMPH_CTL, 0x11111111U);
	mmio_write_32(DPI_DDR4_CS_EMPH_CTL, 0x11110077U);
	mmio_write_32(DPI_CK_EMPH_CTL, 0x10771077U);
	mmio_write_32(DPI_CK_SEL_EMPH_CTL, 0x11111111U);
	mmio_write_32(DPI_ADR_SEL_EMPH_CTL_0, 0x11111111U);
	mmio_write_32(DPI_ADR_SEL_EMPH_CTL_1, 0x11111111U);
	clrsetbits(DPI_PAD_BUS_1, 0x7fU, 1);
	clrsetbits(DPI_PAD_BUS_0, 0, BIT_32(18));
}

/* frontend: read reorder buffer and default QoS of the three ports */
static void ddr_frontend_init(void)
{
	mmio_write_32(DDRF_CFG_C0_FE_RRB, 0x3030);
	mmio_write_32(DDRF_CFG_P0_RQOS, 0x02000c00U);
	mmio_write_32(DDRF_CFG_P0_WQOS, 0);
	mmio_write_32(DDRF_CFG_P0_PORTCTRL, 0);
	mmio_write_32(DDRF_CFG_P1_RQOS, 0x02000c00U);
	mmio_write_32(DDRF_CFG_P1_WQOS, 0);
	mmio_write_32(DDRF_CFG_P1_PORTCTRL, 0);
	mmio_write_32(DDRF_CFG_P2_RQOS, 0x02000c00U);
	mmio_write_32(DDRF_CFG_P2_WQOS, 0);
	mmio_write_32(DDRF_CFG_P2_PORTCTRL, 0);
}

/* CSR: mode request (bits 9:8 as stock "set_csr"), wait until it reads back */
void taurus_ddr_set_csr(unsigned int mode, unsigned int dpin)
{
	uint32_t v = mode << 8 | BIT_32(9) | dpin << 10;

	mmio_write_32(DDRC_CSR, v);
	while (mmio_read_32(DDRC_CSR) != v)
		;
}

/*
 * Write a marker at 0 and at the bus addresses that alias 0 for each DRAM
 * size; whichever marker survives at 0 gives the size. Then program the size,
 * the matching tRFC and the address remap without the unused row bits.
 */
static void ddr_detect_size(void)
{
	static const struct {
		uintptr_t addr;
		uint32_t magic;
		uint32_t size;
		uint32_t trfc_ps;
		const char *name;
	} probe[] = {
		{ 0x000000000UL, 0xcafe9999U, 0x7fffffffU, 550000, "16Gb" },
		{ 0x140000000UL, 0xcaf16384U, 0x3fffffffU, 350000, "8Gb" },
		{ 0x120000000UL, 0xcafe8192U, 0x1fffffffU, 260000, "4Gb" },
		{ 0x110000000UL, 0xcafe4096U, 0x0fffffffU, 160000, "2Gb" },
	};
	uint32_t v, cycles, pctl_ps;
	unsigned int i, n = ARRAY_SIZE(probe);

	taurus_ddr_set_csr(0, 1);
	for (i = 0; i < n; i++) {
		*(volatile uint64_t *)probe[i].addr = probe[i].magic;
		flush_dcache_range(probe[i].addr, 8);
		udelay(1);
	}
	v = *(volatile uint32_t *)0UL;
	for (i = 0; i < n && probe[i].magic != v; i++)
		;
	if (i == n) {
		ERROR("DDR: cannot detect the memory size\n");
		i = 2;
	}

	taurus_ddr.dram_size = probe[i].size;
	mmio_write_32(DDRC_DRAM_SIZE, probe[i].size);
	INFO("DDR: DDR3-%u, %u-bit, %s\n", 2U * taurus_ddr.freq_mhz, taurus_ddr.dq_width,
	     probe[i].name);
	pctl_ps = 2U * (1000000U / taurus_ddr.freq_mhz);
	cycles = (probe[i].trfc_ps + pctl_ps - 1U) / pctl_ps;
	clrsetbits(DDRC_DRR, FMASK(7, 0), FLD(7, 0, cycles));
	clrsetbits(DDRC_TPR3, BIT_32(10), FLD(10, 10, cycles >> 8));
	mmio_write_32(DDRC_CCR, BIT_32(31));

	/* 16-bit bus: row bits above the detected size are not decoded */
	taurus_ddr_set_csr(1, 1);
	taurus_rxi316_set_size(probe[i].size);
}

int taurus_ddr_init(void)
{
	if (ddr_param_setting() != 0)
		return -1;
	mmio_write_32(PCTL_RTK_PHY_INIT_CNTL, 0x700);
	udelay(10);
	ddr_pll_init();
	ddr_phy_defaults();
	ddr_zq_calibration();

	/* controller: CSR to setup mode, then the Ameba rxi316 init */
	taurus_ddr_set_csr(1, 1);
	taurus_rxi316_init();
	ddr_frontend_init();

	if (taurus_ddr_train() != 0)
		return -1;
	ddr_detect_size();
	taurus_ddr_test();
	return 0;
}
