/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * DDR3 training of the RTL9607DQ: write leveling, DQS gating, RX and TX
 * delay scans with the rxi316 BSTC engine. Written from the behaviour of the
 * stock BL2 and checked against it in an emulator.
 */

#include <stdint.h>

#include <common/debug.h>

#include <arch_helpers.h>
#include <drivers/delay_timer.h>

#include "rxi316_regs.h"
#include "taurus_ddr.h"

#define LANES		2
#define DQ_BITS		16

/* BSTC SRAMs as seen through PCTL_BSTC_MEM_ACCESS */
#define BSTC_CMD_SRAM	0x1040000U
#define BSTC_WD_SRAM	0x1043800U
#define BSTC_RG_SRAM	0x104c000U
#define BSTC_RD_SRAM	0x1054800U
#define BSTC_PAT_WORDS	50
/* one BSTC run: 8 beats of 16 bits each, i.e. 1024 bits */
#define BSTC_BITS	(8U * DQ_BITS * 8U)
#define BSTC_WORDS	(BSTC_BITS / 32U)

static uint32_t bstc_pattern[BSTC_PAT_WORDS];

static void bstc_wr(uint32_t addr, uint32_t val)
{
	mmio_write_32(PCTL_BSTC_MEM_DATA, val);
	mmio_write_32(PCTL_BSTC_MEM_ACCESS, addr | 0xc0000000U);
	for (int n = 10002; n > 0; n--)
		if (!(mmio_read_32(PCTL_BSTC_MEM_ACCESS) & BIT_32(31)))
			return;
	ERROR("DDR: BSTC SRAM access timeout\n");
	for (;;)
		;
}

static uint32_t bstc_rd(uint32_t addr)
{
	mmio_write_32(PCTL_BSTC_MEM_ACCESS, addr | BIT_32(31));
	for (int n = 10002; n > 0; n--)
		if (!(mmio_read_32(PCTL_BSTC_MEM_ACCESS) & BIT_32(31)))
			return mmio_read_32(PCTL_BSTC_MEM_DATA);
	ERROR("DDR: BSTC SRAM access timeout\n");
	for (;;)
		;
}

/* 16 pseudo-random bits from the free-running system timer */
static uint32_t timer_rand16(void)
{
	uint32_t v = mmio_read_32(PER_SYS_TIMER0);
	unsigned int n, shift = v >> 4 & 0xfU;

	for (n = 0; n != shift; n++)
		v = v >> 1 | BIT_32(31);
	udelay(n);
	return v & 0xffffU;
}

/*
 * Load the BSTC engine: one write and one read command over 128 bytes,
 * the write data pattern (random or alternating) and the expected read
 * data, each checked by reading it back.
 */
static void bstc_loop_setup(unsigned int loops, int fixed_pattern)
{
	unsigned int i, words = 8U * DQ_BITS / 4U;
	uint32_t v;

	for (i = 0; i < BSTC_PAT_WORDS; i++) {
		if (fixed_pattern) {
			bstc_pattern[i] = (i & 1) ? 0x33339999U : 0xcccc6666U;
		} else {
			v = timer_rand16() << 16;
			bstc_pattern[i] = v | timer_rand16();
		}
	}

	mmio_write_32(DDRC_CCR, BIT_32(8));
	mmio_write_32(DDRC_BEXPC, 0);
	taurus_ddr_set_csr(1, 0);
	mmio_write_32(DDRC_BCR, 0xf00);		/* flush the command, WD and RG SRAMs */
	mmio_write_32(DDRC_BCR, 0);
	clrsetbits(DDRC_BCR, 0, 0x2aU);
	if (loops)
		clrsetbits(DDRC_BCR, 0x00ff0000U, (loops & 0xffU) << 16 | BIT_32(2));
	else
		clrsetbits(DDRC_BCR, 0x00ff0004U, 0);
	clrsetbits(DDRC_BEXPC, ~(BIT_32(31) | BIT_32(20)),
		   BSTC_WORDS << 21 | BSTC_WORDS << 10 | 4U);

	bstc_wr(BSTC_CMD_SRAM + 0x0, 0x11);
	bstc_wr(BSTC_CMD_SRAM + 0x4, 0);
	bstc_wr(BSTC_CMD_SRAM + 0x8, 0x10);
	bstc_wr(BSTC_CMD_SRAM + 0xc, 0);

	for (i = 0; i < words; i++)
		bstc_wr(BSTC_WD_SRAM + 4U * i, bstc_pattern[i % BSTC_PAT_WORDS]);
	for (i = 0; i < words; i++)
		if (bstc_rd(BSTC_WD_SRAM + 4U * i) != bstc_pattern[i % BSTC_PAT_WORDS])
			ERROR("DDR: BSTC write data 0x%x reads 0x%x, expected 0x%x\n",
			       BSTC_WD_SRAM + 4U * i, bstc_rd(BSTC_WD_SRAM + 4U * i),
			       bstc_pattern[i % BSTC_PAT_WORDS]);
	for (i = 0; i < words; i++)
		bstc_wr(BSTC_RG_SRAM + 4U * i, bstc_pattern[i % BSTC_PAT_WORDS]);
	for (i = 0; i < words; i++)
		if (bstc_rd(BSTC_RG_SRAM + 4U * i) != bstc_pattern[i % BSTC_PAT_WORDS])
			ERROR("DDR: BSTC reference 0x%x reads 0x%x, expected 0x%x\n",
			       BSTC_RG_SRAM + 4U * i, bstc_rd(BSTC_RG_SRAM + 4U * i),
			       bstc_pattern[i % BSTC_PAT_WORDS]);
	/* run once and wait for it, as the stock BL2: starting the test while
	 * this run is still going makes it count errors */
	mmio_write_32(DDRC_CCR, BIT_32(2));
	while (!(mmio_read_32(DDRC_CCR) & BIT_32(2)))
		;
}

/* run the loaded test once; non-zero if any bit failed (dump: print them) */
static int bstc_start(int dump)
{
	unsigned int i;

	mmio_write_32(DDRC_CCR, BIT_32(8));
	while (!(mmio_read_32(DDRC_CCR) & BIT_32(8)))
		;
	clrsetbits(DDRC_BCR, 0, BIT_32(5));
	clrsetbits(DDRC_BEXPC, ~(BIT_32(31) | BIT_32(20)),
		   BSTC_WORDS << 21 | BSTC_WORDS << 10 | 4U);
	clrsetbits(DDRC_BCR, 0, 0x7000U);
	clrsetbits(DDRC_BCR, 0x7000U, 0);
	mmio_write_32(DDRC_CCR, BIT_32(2));
	while (!(mmio_read_32(DDRC_CCR) & BIT_32(2)))
		;
	mmio_write_32(DDRC_CCR, BIT_32(8));
	while (!(mmio_read_32(DDRC_CCR) & BIT_32(8)))
		;
	if ((mmio_read_32(DDRC_BST) & 0x03ff0000U) == 0U)
		return 0;
	if (dump)
		for (i = 0; i < BSTC_WORDS; i++)
			ERROR("DDR: BSTC read data 0x%x reads 0x%x, expected 0x%x\n",
			       BSTC_RD_SRAM + 4U * i, bstc_rd(BSTC_RD_SRAM + 4U * i),
			       bstc_pattern[i % BSTC_PAT_WORDS]);
	return 1;
}

/* write a mode register through the DPIN command interface */
static void ddr_mr_write(unsigned int rank, unsigned int mr, uint32_t val)
{
	taurus_ddr_set_csr(1, 1);
	clrsetbits(DDRC_CMD_DPIN, ~0x7e000000U,
		   (uint32_t)(rank == 0) << 31 | BIT_32(25) | (uint32_t)(rank != 0) << 24 |
		   (mr & 0xfU) << 17 | (val & 0x1ffffU));
	clrsetbits(DDRC_TIE_DPIN, 0, 0xe0000007U);
	udelay(1);
	for (int i = 0; i < 3; i++) {
		mmio_write_32(DDRC_CCR, BIT_32(3));
		while (!(mmio_read_32(DDRC_CCR) & BIT_32(3)))
			;
	}
}

static void pi_step(unsigned int idx)
{
	taurus_ddr_set_pi(idx, (int)taurus_ddr_get_pi(idx) + 1);
}

/* a failure is only logged: the stock BL2 trains on and lets the tests report it */
static void ddr_write_leveling(void)
{
	/* per lane: the DQS PI and the DQ PI that follows it */
	static const uint8_t dqs_pi[LANES] = { 7, 8 }, dq_pi[LANES] = { 12, 13 };
	unsigned int moves[LANES] = { 0 }, done[LANES] = { 0 };
	unsigned int n, lane;
	uint32_t pat;
	ddr_mr_write(0, 1, mmio_read_32(DDRC_MR1) | BIT_32(7));
	mmio_write_32(DPI_RW01_DQ_IO_CTL_0_0, 0xffff);
	mmio_write_32(DPI_RW01_DQ_IO_CTL_0_1, 0xffff);
	mmio_write_32(DPI_DQ_DQS_CTRL, 0xd);

	/* CK must lead DQS: move CK, CS and command until no lane samples 1 */
	for (n = 0; n < 16; n++) {
		clrsetbits(DPI_DQ_DQS_CTRL, 0, BIT_32(1));
		udelay(50);
		if ((mmio_read_32(DPI_DQ_PAT_IN0) & 0xffffU) == 0U)
			break;
		pi_step(0);
		pi_step(6);
		pi_step(2);
	}
	if (n == 16)
		ERROR("DDR: write leveling failed (CK)\n");
	else
		VERBOSE("DDR: write leveling CK +%u taps\n", n);

	/* then move each DQS (and its DQ) until it samples CK high */
	for (;;) {
		clrsetbits(DPI_DQ_DQS_CTRL, 0, BIT_32(1));
		pat = mmio_read_32(DPI_DQ_PAT_IN0);
		for (lane = 0; lane < LANES; lane++) {
			if (pat >> (8 * lane) & 0xffU) {
				done[lane] = 1;
			} else if (!done[lane]) {
				moves[lane]++;
				pi_step(dqs_pi[lane]);
				pi_step(dq_pi[lane]);
			}
		}
		if (moves[0] > 15 || moves[1] > 15) {
			ERROR("DDR: write leveling failed (DQS)\n");
			break;
		}
		if (done[0] && done[1])
			break;
	}
	VERBOSE("DDR: write leveling DQS +%u/+%u taps\n", moves[0], moves[1]);

	mmio_write_32(DPI_DQ_DQS_CTRL, 0);
	mmio_write_32(DPI_RW01_DQ_IO_CTL_0_0, 0);
	mmio_write_32(DPI_RW01_DQ_IO_CTL_0_1, 0);
	ddr_mr_write(0, 1, mmio_read_32(DDRC_MR1) & ~BIT_32(7));
}

/* reset the read FIFO pointers and the 3-point calibration of the DPI */
static void ddr_dpi_read_reset(void)
{
	clrsetbits(DPI_DPI_CTRL_2, BIT_32(31), 0);
	clrsetbits(DPI_DPI_CTRL_2, FMASK(25, 24), FLD(25, 24, 1));
	clrsetbits(DPI_DPI_CTRL_2, FMASK(25, 24), 0);
	clrsetbits(DPI_DPI_CTRL_2, FMASK(27, 26), FLD(27, 26, 1));
	clrsetbits(DPI_DPI_CTRL_2, FMASK(27, 26), 0);
	clrsetbits(DPI_DPI_CTRL_2, 0, BIT_32(31));
	clrsetbits(DPI_DPI_CTRL_0, 0, 0xcU);
	clrsetbits(DPI_DPI_CTRL_0, FMASK(3, 2), FLD(3, 2, 1));
}

/* one DRAM read through the PHY at the current gate delay */
static unsigned int gate_error(unsigned int lane)
{
	flush_dcache_range(0x100, 4);
	mmio_write_32(0x200, mmio_read_32(0x100));
	return mmio_read_32(DPI_INT_STATUS_0) >> lane & 1U;
}

/*
 * DQS gating: walk the gate delay up from 0, past the region that reports
 * errors, and keep the first value that passes after it; stop at the next
 * error.
 */
static void ddr_dqs_gating(unsigned int lane)
{
	unsigned int v = 0, cur, seen_err = 0, passes = 0, best = 0, err;

	taurus_ddr_set_csr(0, 1);
	/* DDR3: swap the DQS ODT selects while the gate is searched */
	mmio_write_32(DPI_DQS_P_ODT_SEL_0, 0x44334433U);
	mmio_write_32(DPI_DQS_P_ODT_SEL_1, 0x44334433U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_0, 0x33443344U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_1, 0x33443344U);

	do {
		taurus_ddr_set_dqsen(lane, v);
		cur = v;
		err = gate_error(lane);
		if (!seen_err) {
			v++;
			if (err) {
				seen_err = 1;
				err = 0;
			}
		} else if (!passes) {
			v++;
			if (err) {
				err = 0;
			} else {
				passes = 1;
				best = cur;
			}
		} else if (!err) {
			passes++;
			v++;
		}
		mmio_write_32(DPI_INT_STATUS_0, 0);
		clrsetbits(DPI_INT_CTRL, 0, 0x30U);
		ddr_dpi_read_reset();
		clrsetbits(DPI_DPI_CTRL_2, FMASK(27, 26), FLD(27, 26, 1));
		clrsetbits(DPI_DPI_CTRL_2, FMASK(27, 26), 0);
	} while (!err);

	taurus_ddr_set_dqsen(lane, best);
	VERBOSE("DDR: lane %u DQS gate %u\n", lane, taurus_ddr_get_dqsen(lane));

	mmio_write_32(DPI_DQS_P_ODT_SEL_0, 0x33443344U);
	mmio_write_32(DPI_DQS_P_ODT_SEL_1, 0x33443344U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_0, 0x44334433U);
	mmio_write_32(DPI_DQS_N_ODT_SEL_1, 0x44334433U);
}

struct window {
	unsigned int start, end;
	unsigned int started, ended;
};

/* track one bit's passing window over the scanned taps */
static void window_step(struct window *w, unsigned int tap, unsigned int fail)
{
	if (!fail) {
		if (!w->started) {
			w->start = tap;
			w->started = 1;
		}
	} else if (w->started && !w->ended) {
		if (tap - w->start < 6) {
			w->start = tap;		/* too short: start again */
		} else {
			w->end = tap - 1;
			w->ended = 1;
		}
	}
	if (tap == 31 && !w->ended) {
		w->end = 31;
		w->ended = 1;
	}
}

/*
 * RX: sweep the DQS input delay of every DQ bit (rising and falling edge
 * capture) over 0..31, find each bit's passing window with BSTC and set it
 * to the middle.
 */
static void ddr_rx_dqs_scan(void)
{
	static struct window win[2][DQ_BITS];
	static unsigned int set[2][DQ_BITS];
	unsigned int def = mmio_read_32(DPI_RW01_DQS_IN_DLY_0_0) & 0x1fU;
	unsigned int tap, edge, g, bit, i;
	uint32_t err[2], x;

	for (edge = 0; edge < 2; edge++)
		for (bit = 0; bit < DQ_BITS; bit++)
			win[edge][bit] = (struct window){ 0 };

	for (tap = 0; tap < 32; tap++) {
		for (edge = 0; edge < 2; edge++)
			for (g = 0; g < DQ_BITS / 4; g++)
				taurus_ddr_set_rx_dly(g, edge, tap, tap, tap, tap);
		udelay(10);
		bstc_start(0);

		/* read data against write data: low half rising, high half falling */
		err[0] = err[1] = 0;
		for (i = 0; i < BSTC_WORDS; i++) {
			x = bstc_rd(BSTC_WD_SRAM + 4U * i) ^ bstc_rd(BSTC_RD_SRAM + 4U * i);
			err[1] |= x >> 16;
			err[0] |= x & 0xffffU;
		}
		for (bit = 0; bit < DQ_BITS; bit++)
			for (edge = 0; edge < 2; edge++)
				window_step(&win[edge][bit], tap, err[edge] >> bit & 1U);
	}

	for (edge = 0; edge < 2; edge++) {
		for (bit = 0; bit < DQ_BITS; bit++) {
			struct window *w = &win[edge][bit];

			set[edge][bit] = (w->start + w->end) >> 1;
			VERBOSE("DDR: RX DQ%02u %s %02u-%02u, set %u\n", bit,
			       edge ? "falling" : "rising ", w->start, w->end, set[edge][bit]);
			if (w->end - w->start < 5) {
				set[edge][bit] = def;
				WARN("DDR: RX window unstable, default %u\n", def);
			}
		}
	}
	for (edge = 0; edge < 2; edge++)
		for (g = 0; g < DQ_BITS / 4; g++)
			taurus_ddr_set_rx_dly(g, edge, set[edge][4 * g], set[edge][4 * g + 1],
					      set[edge][4 * g + 2], set[edge][4 * g + 3]);
}

/* read FIFO latency: step down from the default until BSTC fails, keep +2 */
static void ddr_tm_rd_fifo(void)
{
	unsigned int def, v;

	taurus_ddr_set_csr(1, 0);
	def = mmio_read_32(DPI_READ_CTRL_1) & 0x3fU;
	for (v = def;; v--) {
		clrsetbits(DPI_READ_CTRL_1, 0x3fU, v & 0x3fU);
		taurus_ddr_dpi_update();
		if (bstc_start(0) != 0)
			break;
	}
	clrsetbits(DPI_READ_CTRL_1, 0x3fU, (v + 2U) & 0x3fU);
	taurus_ddr_dpi_update();
	VERBOSE("DDR: read FIFO %u (default %u)\n", mmio_read_32(DPI_READ_CTRL_1) & 0x3fU, def);
}

/* step a PI one tap at a time from its current value (negated if neg) */
static void pi_move(unsigned int idx, int target, int neg)
{
	int start = (int)taurus_ddr_get_pi(idx);
	int v;

	if (neg)
		start = -start;
	v = start;
	do {
		if (start < target)
			v++;
		else if (start > target)
			v--;
		taurus_ddr_set_pi(idx, v & 0x1f);
	} while (v != target);
}

/* find the passing TX PI window around the default and centre it (adj taps) */
static void ddr_tx_pi_scan(unsigned int idx, const char *name, int adj)
{
	int def = (int)taurus_ddr_get_pi(idx);
	int left = 0, right = 0, wrapped = 0, mid;

	for (int phase = 0; phase < 2; phase++) {
		int off = 0;

		for (;;) {
			int v = def + off, done = 0;

			taurus_ddr_set_pi(idx, v);
			if (bstc_start(0)) {
				if (phase) {
					left = v + 1;
					if (v < 0)
						wrapped = 1;
				} else {
					right = v - 1;
				}
				done = 1;
			} else {
				off += phase ? -1 : 1;
			}
			if (def + off == 31) {
				right = 31;
				break;
			}
			if (def + off == 0) {
				left = 0;
				break;
			}
			if ((off < 0 ? -off : off) > 20)
				ERROR("DDR: TX PI scan found no window\n");
			if (done)
				break;
		}
		ddr_dpi_read_reset();
		pi_move(idx, def, wrapped);
	}

	mid = (left + right) / 2 + adj;
	if (mid < 0)
		mid = 0;
	pi_move(idx, mid, 0);
	VERBOSE("DDR: TX %s PI %d-%d, adj %d, set %d (default %d)\n",
	       name, left, right, adj, mid, def);
}

static void set_tx_dly(unsigned int bit, unsigned int val)
{
	uintptr_t reg = bit < 8 ? DPI_RW01_DQ_DLY_0_0 : DPI_RW01_DQ_DLY_0_1;
	unsigned int sh = (bit % 8U) * 4U;

	clrsetbits(reg, 0xfU << sh, (val & 0xfU) << sh);
	taurus_ddr_dpi_update();
}

/*
 * Raise the TX delay of all DQ bits together until each bit fails, then set
 * every bit to its last passing tap minus a frequency-dependent margin. The
 * DQS delay of each lane gets half of the lane's largest setting.
 */
static void ddr_tx_dq_delay(void)
{
	unsigned int max[DQ_BITS] = { 0 }, failed[DQ_BITS] = { 0 };
	unsigned int set[DQ_BITS], grp[2] = { 0, 0 };
	unsigned int margin, bit, tap;
	uint32_t fail = 0;

	taurus_ddr_set_csr(1, 0);
	for (tap = 0; tap < 16; tap++) {
		for (bit = 0; bit < DQ_BITS; bit++)
			set_tx_dly(bit, tap);
		if (!bstc_start(0))
			continue;
		for (uint32_t a = BSTC_WD_SRAM; a != BSTC_WD_SRAM + 4U * BSTC_WORDS; a += 4U) {
			uint32_t wd = bstc_rd(a);
			uint32_t x = wd ^ bstc_rd(a - BSTC_WD_SRAM + BSTC_RD_SRAM);

			fail |= (x & 0xffffU) | x >> 16;
		}
		for (bit = 0; bit < DQ_BITS; bit++) {
			if ((fail >> bit & 1U) && !failed[bit]) {
				max[bit] = tap ? tap - 1 : 0;
				failed[bit] = 1;
			}
		}
	}
	for (bit = 0; bit < DQ_BITS; bit++)
		if (!failed[bit])
			max[bit] = 15;

	margin = (taurus_ddr.freq_mhz > 1065 || taurus_ddr.freq_mhz == 933) ? 13 : 15;
	for (bit = 0; bit < DQ_BITS; bit++) {
		set[bit] = max[bit] < margin ? 0 : max[bit] - margin;
		VERBOSE("DDR: TX DQ%02u max %02u, set %u\n", bit, max[bit], set[bit]);
		if (grp[bit / 8] < set[bit])
			grp[bit / 8] = set[bit] >> 1;
	}
	for (bit = 0; bit < DQ_BITS; bit++)
		set_tx_dly(bit, set[bit]);
	clrsetbits(DPI_RW01_DQ_DLY_1_0, FMASK(7, 4), FLD(7, 4, grp[0]));
	clrsetbits(DPI_RW01_DQ_DLY_1_1, FMASK(7, 4), FLD(7, 4, grp[1]));
}

int taurus_ddr_train(void)
{
	taurus_ddr_set_csr(1, 1);
	ddr_write_leveling();
	for (unsigned int lane = 0; lane < LANES; lane++)
		ddr_dqs_gating(lane);
	bstc_loop_setup(50, 0);
	ddr_rx_dqs_scan();
	ddr_tm_rd_fifo();
	ddr_tx_pi_scan(12, "DQ0", -1);
	ddr_tx_pi_scan(13, "DQ1", -1);
	ddr_tx_dq_delay();
	return 0;
}

/* leave the training setup: refresh on, CKE/ODT dynamic, normal mode */
static void ddr_final_settings(void)
{
	clrsetbits(DPI_DPI_CTRL_0, FMASK(5, 4) | FMASK(1, 0), 0);
	mmio_write_32(DDRC_ICG_EN, 0);
	clrsetbits(DDRC_DRR, BIT_32(28), 0);
	clrsetbits(DDRC_IOCR, FMASK(3, 2), 0);
	taurus_ddr_set_csr(0, 1);
	mmio_write_32(DPI_INT_STATUS_0, 0);
}

static uint32_t ddr_mem_test(uintptr_t base, uint32_t len)
{
	uint32_t pat[32], err = 0, total = 0, v, exp, off;

	for (unsigned int i = 0; i < ARRAY_SIZE(pat); i++) {
		v = timer_rand16() << 16;
		pat[i] = v | timer_rand16();
	}
	taurus_ddr_set_csr(0, 1);
	for (off = 0; off < len; off += 4U)
		mmio_write_32(base + off, pat[(off & 0x7cU) / 4U]);
	flush_dcache_range(base, len);
	for (off = 0; off < len; off += 4U) {
		v = mmio_read_32(base + off);
		exp = pat[(off & 0x7cU) / 4U];
		if (v != exp) {
			err = v ^ exp;
			total |= err;
			ERROR("DDR: 0x%08x reads 0x%08x, expected 0x%08x (bits 0x%08x, all 0x%08x)\n",
			       (uint32_t)(base + off), v, exp, err, total);
		}
	}
	return err;
}

/* each address bit must reach its own cell: write through the 4 GiB alias */
static int ddr_address_toggle(void)
{
	unsigned int top = 31U - (unsigned int)__builtin_clz(taurus_ddr.dram_size);
	uint64_t v;
	int fail = 0;

	taurus_ddr_set_csr(0, 1);
	for (unsigned int bit = 10; bit < top; bit++) {
		uintptr_t a = (1UL << 32) + (1UL << bit);

		mmio_write_64(0, 0);
		flush_dcache_range(0, 8);
		mmio_write_64(a, 0xcafe9999U);
		flush_dcache_range(a, 8);
		v = mmio_read_64(a);
		if (v != 0xcafe9999U)
			ERROR("DDR: 0x%llx reads 0x%llx after a marker write\n", (unsigned long long)a, (unsigned long long)v);
		if (mmio_read_64(0) == 0xcafe9999U) {
			fail = 1;
			ERROR("DDR: address line 0x%llx aliases address 0\n", (unsigned long long)a);
		}
	}
	return fail;
}

void taurus_ddr_test(void)
{
	bstc_loop_setup(200, 1);
	if (bstc_start(1) != 0)
		ERROR("DDR: BSTC test failed\n");
	ddr_final_settings();
	if (ddr_mem_test(0x3fc0000, 0x8000) != 0)
		ERROR("DDR: memory test failed\n");
	if (ddr_address_toggle() != 0)
		ERROR("DDR: address line test failed\n");
}
