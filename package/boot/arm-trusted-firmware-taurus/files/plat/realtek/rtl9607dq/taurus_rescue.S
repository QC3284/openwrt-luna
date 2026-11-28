/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * Rescue stub: read the stock BL2 from fip1 over this BL2 and enter it with
 * BL1's arguments. BL2 copies the stub to TAURUS_RESCUE_BASE (outside its
 * own footprint) and jumps there with the MMU and D-cache off.
 *
 * x0, x2, x3 BL1's arguments (kept; x1 becomes the stock BL2's meminfo when
 * TAURUS_RESCUE_MEMINFO holds one), x4 NAND page list, x5 page count, x6 offset
 * of the image in its first page, x7 image size.
 * Position independent: the flash controller is driven with immediates only,
 * using the same commands as the BL31/BL2 NAND driver (0x13, 0x0f, 0x03).
 */

#include <asm_macros.S>
#include <platform_def.h>

#define SF_START	0x10
#define SF_ACCESS	0x30
#define SF_EXT		0x34
#define SF_ADDR		0x38
#define SF_DATA		0x3c

	.globl	taurus_rescue_stub
	.globl	taurus_rescue_stub_end

/* start the queued command and wait for the controller (busy mask in w17) */
.macro	sf_go
	mov	w16, #2
	str	w16, [x10, #SF_START]
1:	ldr	w16, [x10, #SF_START]
	tst	w16, w17
	b.ne	1b
.endm

func taurus_rescue_stub
	mov_imm	x10, TAURUS_QSPI_BASE
	mov_imm	x9, BL2_BASE
	mov_imm	w17, 0x10002		/* sflashbusy | sflashRegReq */
	cbz	x5, 9f

page:	ldr	w11, [x4], #4

	/* PAGE READ to cache: access code 5, 3-byte row address */
	str	w11, [x10, #SF_ADDR]
	mov	w12, #0x513
	str	w12, [x10, #SF_ACCESS]
	str	wzr, [x10, #SF_EXT]
	sf_go

	/* GET FEATURE 0xc0 until OIP clears */
2:	mov	w12, #0xc0
	str	w12, [x10, #SF_ADDR]
	mov	w12, #0xf0f
	str	w12, [x10, #SF_ACCESS]
	mov_imm	w12, 0xbf00000f		/* enable, no dummy, 1 addr, 1 data */
	str	w12, [x10, #SF_EXT]
	sf_go
	ldr	w12, [x10, #SF_DATA]
	tbnz	w12, #0, 2b

	/* READ FROM CACHE: column 0, 8 dummy clocks, one page in bursts */
	mov	w12, #0x2f00
	str	w12, [x10, #SF_ACCESS]
	str	wzr, [x10, #SF_EXT]
	mov_imm	w12, 0x8727ff03		/* enable, 8 dummy, 2 addr, 2048 data */
	str	w12, [x10, #SF_EXT]
	str	wzr, [x10, #SF_ADDR]
	mov	w13, #(TAURUS_NAND_PAGE_SIZE / 4)
3:	sf_go
	ldr	w12, [x10, #SF_DATA]
	str	w12, [x9], #4
	subs	w13, w13, #1
	b.ne	3b
	mov	w12, #0x1f00
	str	w12, [x10, #SF_ACCESS]
	str	wzr, [x10, #SF_ACCESS]

	subs	x5, x5, #1
	b.ne	page

	/* move the image down to BL2_BASE (word copy, source above destination) */
	mov_imm	x9, BL2_BASE
	add	x12, x9, x6
	add	x7, x7, #3
	lsr	x7, x7, #2
4:	cbz	x7, 9f
	ldr	w13, [x12], #4
	str	w13, [x9], #4
	sub	x7, x7, #1
	b	4b

	/* BL1's meminfo for the stock BL2: copy it after the image, x1 = it */
9:	mov_imm	x12, TAURUS_RESCUE_MEMINFO
	ldr	x13, [x12], #8
	cbz	x13, 8f
	mov	x1, x13
	mov	w14, #5
5:	ldr	x15, [x12], #8
	str	x15, [x13], #8
	subs	w14, w14, #1
	b.ne	5b

	/*
	 * Enter it as BL1 does: all exceptions masked. Our entry unmasked
	 * SError; the stock BL2 never does, and an SError left pending by its
	 * DDR checks would otherwise go to BL1 at EL3.
	 */
8:	msr	daifset, #0xf
	dsb	sy
	ic	iallu
	dsb	sy
	isb
	mov_imm	x9, BL2_BASE
	br	x9
taurus_rescue_stub_end:
endfunc taurus_rescue_stub
