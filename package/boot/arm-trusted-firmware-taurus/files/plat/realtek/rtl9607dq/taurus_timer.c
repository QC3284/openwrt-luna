/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * Delays and timeouts from the generic counter at its fixed 25 MHz. BL1 and
 * the stock BL2 leave CNTFRQ_EL0 at 0, and upstream's generic_delay_timer
 * computes timeouts from CNTFRQ_EL0, so every timeout would expire at once.
 * BL31 (EL3) also programs CNTFRQ_EL0 for the later stages.
 */

#include <arch_helpers.h>
#include <drivers/delay_timer.h>

#include <platform_def.h>

#define TICKS_PER_US	(SYS_COUNTER_FREQ_IN_TICKS / 1000000U)

static uint32_t taurus_get_timer_value(void)
{
	/* delay_timer counts down */
	return (uint32_t)(~read_cntpct_el0());
}

static uint64_t taurus_timeout_init_us(uint32_t us)
{
	return read_cntpct_el0() + (uint64_t)us * TICKS_PER_US;
}

static bool taurus_timeout_elapsed(uint64_t expire)
{
	return read_cntpct_el0() > expire;
}

static const timer_ops_t taurus_timer_ops = {
	.get_timer_value = taurus_get_timer_value,
	.clk_mult = 1,
	.clk_div = TICKS_PER_US,
	.timeout_init_us = taurus_timeout_init_us,
	.timeout_elapsed = taurus_timeout_elapsed,
};

void taurus_timer_init(void)
{
	if (IS_IN_EL3())
		write_cntfrq_el0(SYS_COUNTER_FREQ_IN_TICKS);
	timer_init(&taurus_timer_ops);
}
