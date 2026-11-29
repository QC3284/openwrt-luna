/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * Read-only access to the OTP of the RTL9607DQ, as the stock BL31 reads it:
 * a shadow of the bytes the non-secure world may see, read once at boot.
 * Only read commands are ever issued, programming is not implemented.
 */

#include <stdbool.h>
#include <stdint.h>

#include <common/debug.h>
#include <drivers/delay_timer.h>
#include <lib/mmio.h>

#include <platform_def.h>

#include "taurus_private.h"

#define OTP_CTRL			(TAURUS_OTP_BASE + 0x000)
#define  OTP_CTRL_ENABLE		BIT_32(16)
#define OTP_STATUS			(TAURUS_OTP_BASE + 0x014)
#define  OTP_STATUS_READY		BIT_32(0)
#define  OTP_STATUS_DONE		BIT_32(3)
#define OTP_CMD				(TAURUS_OTP_BASE + 0x800)
#define  OTP_CMD_ADDR_SHIFT		8	/* bits 19:8, bit 31 (program) clear */
#define OTP_DATA			(TAURUS_OTP_BASE + 0x804)
#define  OTP_DATA_VALID			BIT_32(31)

#define OTP_POLL_US			2000U

/* the chip mode words, as the stock BL2 reads them */
#define OTP_CHIP_MODE_FIRST		0x7efU
#define OTP_CHIP_MODE_WORDS		3U

static uint8_t otp_window[TAURUS_OTP_WINDOW_SIZE];
static uint32_t otp_chip_mode;
static bool otp_valid;

static int otp_wait(uint32_t bit)
{
	unsigned int n;

	for (n = 0U; n < OTP_POLL_US; n++) {
		if ((mmio_read_32(OTP_STATUS) & bit) != 0U)
			return 0;
		udelay(1);
	}

	return -1;
}

static int otp_read_byte(uint32_t addr, uint8_t *val)
{
	uint32_t data;

	mmio_write_32(OTP_CMD, (addr & 0xfffU) << OTP_CMD_ADDR_SHIFT);
	if (otp_wait(OTP_STATUS_DONE) != 0)
		return -1;

	data = mmio_read_32(OTP_DATA);
	if ((data & OTP_DATA_VALID) == 0U)
		return -1;

	*val = (uint8_t)data;
	return 0;
}

void taurus_otp_init(void)
{
	uint8_t lo, hi;
	unsigned int i;

	if (otp_wait(OTP_STATUS_READY) != 0) {
		WARN("OTP: controller not ready\n");
		return;
	}
	mmio_setbits_32(OTP_CTRL, OTP_CTRL_ENABLE);

	for (i = 0U; i < TAURUS_OTP_WINDOW_SIZE; i++) {
		if (otp_read_byte(TAURUS_OTP_WINDOW_BASE + i, &otp_window[i]) != 0) {
			WARN("OTP: read of 0x%x failed\n", TAURUS_OTP_WINDOW_BASE + i);
			return;
		}
	}

	/* the last word that was programmed */
	for (i = OTP_CHIP_MODE_WORDS; i > 0U; i--) {
		uint32_t addr = OTP_CHIP_MODE_FIRST + (i - 1U) * 2U;

		if (otp_read_byte(addr, &lo) != 0 ||
		    otp_read_byte(addr + 1U, &hi) != 0)
			return;
		if ((lo | hi) != 0U) {
			otp_chip_mode = lo | ((uint32_t)hi << 8);
			break;
		}
	}

	otp_valid = true;
}

int taurus_otp_read64(uint32_t offset, uint64_t *val)
{
	uint64_t v = 0U;
	unsigned int i;

	if (!otp_valid || (offset % 8U) != 0U ||
	    offset >= TAURUS_OTP_WINDOW_SIZE)
		return -1;

	for (i = 0U; i < 8U; i++)
		v |= (uint64_t)otp_window[offset + i] << (8U * i);

	*val = v;
	return 0;
}

int taurus_otp_chip_mode(uint32_t *mode)
{
	if (!otp_valid)
		return -1;

	*mode = otp_chip_mode;
	return 0;
}
