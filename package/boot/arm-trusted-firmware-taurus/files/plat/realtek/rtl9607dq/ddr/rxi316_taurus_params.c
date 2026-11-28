/*
 * Copyright (c) 2024 Realtek Semiconductor Corp.
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * DDR3 parameters of the RTL9607DQ (BGA15, 16-bit DDR3-1866, 4 Gbit) in the
 * form of Realtek's ameba-rtos ameba_ddr_param_defs.h. The values give the
 * register settings the stock BL2 of this SoC programs.
 */

#include "rxi316_ameba.h"

static struct rxi316_dram_info taurus_ddr3_dev = {
	DDR_3,
	PAGE_2K,
	BANK_8,
	BST_LEN_8,
	SENQUENTIAL,
	HYBR_256MB,
	DQ_16,
	10,		/* dram_colu_bits */
};

static struct rxi316_dram_mode_reg_info taurus_ddr3_mode_reg_933mhz = {
	9,		/* dram_wr_lat (CWL) */
	13,		/* dram_rd_lat (CL) */
	0,		/* dram_add_lat */
	0,		/* dram_par_lat */
	6,		/* tphy_wd */
	6,		/* tphy_rd */
	0x100,		/* MR0: DLL reset */
	0x42,		/* MR1: RZQ/7 driver, RZQ/2 Rtt_nom */
	0x200,		/* MR2: RZQ/4 Rtt_wr */
	0, 0, 0, 0, 0, 0, 0, 0, 0,
};

/*
 * JEDEC DDR3-1866 (13-13-13). tRFC is the long value the init sequence runs
 * with (257 controller clocks, as the stock BL2); taurus_ddr.c sets the
 * 4 Gbit value (260 ns) once training is done. tWR, tWTR and tCKE are the
 * stock settings.
 */
static struct rxi316_dram_timing_info taurus_ddr3_timing_933mhz = {
	550000,		/* trfc_ps */
	7800000,	/* trefi_ps */
	13910,		/* trcd_ps */
	13910,		/* trp_ps */
	34000,		/* tras_ps */
	6000,		/* trrd_ps, 2 KB page */
	14994,		/* twr_ps, nWR = 14 */
	10,		/* twtr_tck */
	12,		/* tmrd_tck (tMOD) */
	7500,		/* trtp_ps */
	4,		/* trtp_tck */
	4,		/* tccd_tck */
	47910,		/* trc_ps */
	0, 0, 0,	/* DDR4 only */
	35000,		/* tfaw_ps */
	12852,		/* tcke_ps */
	6000,		/* txp_ps */
	0,		/* tdqsck_ps */
	64,		/* tzqcs_tck */
	0,		/* trpab_ps */
	0,		/* tppd_tck */
	14,		/* nWR */
	0,		/* RTP */
};

static struct rxi316_dram_ctrl_info_common taurus_ctrl_common = {
	0x316,		/* idr */
	0, 0, 0, 0, 0, 0, 0,	/* rank2, wr/rd dbi, par, gear down, bg2, bg_remap */
	0,		/* zqc */
	0,		/* full_wr */
	2,		/* rmw_gra */
	1,		/* odt_2pins */
	0,		/* cke_nop */
	1,		/* stc_cke: static during training */
	1,		/* stc_odt */
	1,		/* cmd_2t_en */
	0,		/* rtw_2t_dis */
	0,		/* half_csn */
	0,		/* rd_pipe */
	0, 0, 0,	/* dual_ch_en, addr_share_en, ac_share_en */
	1,		/* ref_num */
	1,		/* ref_dis: no refresh until training is done */
	0,		/* zqcl_inv */
	1,		/* tpd_en */
	3,		/* zqc_inv / init_ref_num */
	CR_CHOP_SIZE_128B,
};

/* bus address bits -> DRAM column, bank and row, 16-bit bus, rows up to 16 */
static struct bus_addr_remap_info taurus_ddr3_remap_4gb = {
	UNREAMP, UNREAMP, UNREAMP,
	COLU2_REMAP, COLU3_REMAP, COLU4_REMAP, COLU5_REMAP, COLU6_REMAP,
	BANK2_REMAP,
	COLU7_REMAP, COLU8_REMAP, COLU9_REMAP,
	BANK0_REMAP, BANK1_REMAP,
	ROW0_REMAP, ROW1_REMAP, ROW2_REMAP, ROW3_REMAP, ROW4_REMAP, ROW5_REMAP,
	ROW6_REMAP, ROW7_REMAP, ROW8_REMAP, ROW9_REMAP, ROW10_REMAP, ROW11_REMAP,
	ROW12_REMAP, ROW13_REMAP, ROW14_REMAP, ROW15_REMAP, ROW16_REMAP,
	UNREAMP,
};

static struct slot_starve_reg_info taurus_slot_starve = {
	0,		/* cr_wslot_def */
	8,		/* cr_idle_window */
	2, 2, 2,	/* cr_lpw/hpr/lpr_starve */
	0xff,		/* cr_base_starve */
	32, 16, 32,	/* cr_lpw/hpr/lpr_isu_limit */
	48,		/* cr_lpr_freeslot_num */
	0xf,		/* cr_lpr_rmw_run_len */
	0,		/* cr_dis_wmg */
	1,		/* cr_pageopen */
	0xf,		/* cr_wmg_num_threshold */
	0xf,		/* cr_lpw_rmw_run_len */
	0xffffffff,	/* cr_lpr_max_starve */
	0xffffffff,	/* cr_hpr_max_starve */
	0xffffffff,	/* cr_lpw_max_starve */
	0xffffffff,	/* cr_lpr_rmw_max_starve */
	0xffffffff,	/* cr_lpw_rmw_max_starve */
	2,		/* cr_ba_sel_times (unused on this revision) */
};

static struct rxi316_dram_ctrl_info taurus_dramc_info = {
	&taurus_ctrl_common,
	&taurus_ddr3_remap_4gb,
	&taurus_slot_starve,
};

static struct rxi316_dram_device_info taurus_ddr3_1866 = {
	&taurus_ddr3_dev,
	&taurus_ddr3_mode_reg_933mhz,
	&taurus_ddr3_timing_933mhz,
	&taurus_dramc_info,
	1071,		/* ddr_period_ps: 933 MHz */
	DFI_RATIO_2,
};

void taurus_rxi316_init(void)
{
	rxi316_perf_tune(&taurus_ddr3_1866);
	rxi316_dram_init(&taurus_ddr3_1866);
}

/* 16-bit bus: row bits above the detected size are not decoded */
void taurus_rxi316_set_size(uint32_t size)
{
	if (size <= 0x3fffffffU)
		taurus_ddr3_remap_4gb.bus_addr_30 = UNREAMP;
	if (size <= 0x1fffffffU)
		taurus_ddr3_remap_4gb.bus_addr_29 = UNREAMP;
	if (size <= 0x0fffffffU)
		taurus_ddr3_remap_4gb.bus_addr_28 = UNREAMP;
	rxi316_perf_tune(&taurus_ddr3_1866);
}
