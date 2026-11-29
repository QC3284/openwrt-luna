/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#ifndef TAURUS_PRIVATE_H
#define TAURUS_PRIVATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <drivers/console.h>

int console_taurus_register(uintptr_t base_addr, uint32_t clock, uint32_t baud,
			    console_t *console);

void taurus_timer_init(void);
void taurus_otp_init(void);
int taurus_otp_read64(uint32_t offset, uint64_t *val);
int taurus_otp_chip_mode(uint32_t *mode);
int taurus_qspi_init(void);
int taurus_io_setup(bool standby);
int taurus_io_load(unsigned int image_id, uintptr_t base, size_t max, size_t *len);
int taurus_io_stock_bl2_pages(uint32_t *pages, unsigned int max, unsigned int *count,
			      size_t *skip, size_t *size);

/* gzip-compressed BL33, see taurus_bl33.c */
struct image_info;
void taurus_bl33_load_begin(struct image_info *info);
int taurus_bl33_load_end(struct image_info *info);

void taurus_rescue_stub(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
			const uint32_t *pages, uint64_t count, uint64_t skip,
			uint64_t size);
extern const char taurus_rescue_stub_end[];

#endif /* TAURUS_PRIVATE_H */
