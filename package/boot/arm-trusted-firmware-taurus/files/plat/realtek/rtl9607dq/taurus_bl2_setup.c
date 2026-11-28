/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * BL2 for the RTL9607DQ. BL1 (mask ROM) loads it into SRAM and enters it at
 * S-EL1. The boot protocol is the stock BL2's, so the vendor fallback keeps
 * working:
 *  - cold boot: set the warm marker, arm the 23 s watchdog, boot fip0;
 *    BL33 clears both once it is up;
 *  - marker still set (the previous boot hung): hand over to the stock BL2
 *    in fip1, which clears the marker and boots the vendor chain.
 */

#include <assert.h>
#include <string.h>

#include <arch_helpers.h>
#include <common/bl_common.h>
#include <common/debug.h>
#include <common/desc_image_load.h>
#include <drivers/console.h>
#include <drivers/delay_timer.h>
#include <lib/mmio.h>
#include <lib/xlat_tables/xlat_tables_v2.h>
#include <plat/common/platform.h>

#include <platform_def.h>

#include "ddr/taurus_ddr.h"
#include "taurus_private.h"

#define WARM_MARKER		0x7761726dU	/* "warm" */

#define PER_WDT_CTRL		(TAURUS_WDT_BASE + 0x00)
#define  WDT_WDTEN		BIT_32(0)
#define  WDT_RSTEN		BIT_32(1)
#define  WDT_CLKSEL		BIT_32(2)
#define PER_WDT_PS		(TAURUS_WDT_BASE + 0x04)
#define PER_WDT_DIV		(TAURUS_WDT_BASE + 0x08)
#define PER_WDT_LD		(TAURUS_WDT_BASE + 0x0c)
#define PER_WDT_LOADE		(TAURUS_WDT_BASE + 0x10)
#define PER_WDT_IE_0		(TAURUS_WDT_BASE + 0x18)
#define PER_WDT_IE_1		(TAURUS_WDT_BASE + 0x24)

/* GLOBAL_CONFIG: what a watchdog reset resets */
#define WD_RESET_SUBSYS_ENABLE	BIT_32(4)
#define WD_RESET_ALL_BLOCKS	BIT_32(6)
#define WD_RESET_REMAP		BIT_32(7)
#define WD_RESET_EXT_RESET	BIT_32(8)

/* GLOBAL_DDR_RESET_MODE */
#define DDR_WARM_RST_MODE	BIT_32(0)

#define RESCUE_MAX_PAGES	((BL2_LIMIT - BL2_BASE) / TAURUS_NAND_PAGE_SIZE)

/* BL1 leaves BL2's memory layout (meminfo, 0x28 bytes) at x1 */
#define BL1_MEMINFO_SIZE	0x28U


static console_t taurus_console;

/* 125 MHz / 125000 / 1000 = 1 Hz ticks, 23 s */
static void wdt_setup(void)
{
	mmio_clrbits_32(PER_WDT_LOADE, BIT_32(1) | BIT_32(0));
	mmio_clrbits_32(PER_WDT_IE_0, BIT_32(0));
	mmio_clrbits_32(PER_WDT_IE_1, BIT_32(0));
	mmio_write_32(PER_WDT_PS, 125000);
	mmio_clrsetbits_32(PER_WDT_DIV, 0xffffU, 1000);
	mmio_clrbits_32(PER_WDT_CTRL, WDT_CLKSEL | WDT_RSTEN | WDT_WDTEN);
}

static void wdt_start(void)
{
	mmio_write_32(PER_WDT_LD, 23);
	mmio_setbits_32(PER_WDT_LOADE, BIT_32(1) | BIT_32(0));
	mmio_setbits_32(PER_WDT_CTRL, WDT_RSTEN | WDT_WDTEN);
}

/* keep the cores BL1 left in reset there, and power them down */
static void hold_secondaries(void)
{
	uint32_t rst = mmio_read_32(TAURUS_GLB_ARM_RESET) & ~GENMASK_32(4, 1);
	uint32_t cfg = mmio_read_32(TAURUS_GLB_ARM_CONFIG_B) & ~GENMASK_32(27, 16);
	uint32_t held = (rst >> 5) & 0xfU;

	mmio_write_32(TAURUS_GLB_ARM_RESET, rst | held << 1);
	mdelay(1);
	for (unsigned int shift = 16; shift <= 24; shift += 4) {
		cfg |= held << shift;
		mmio_write_32(TAURUS_GLB_ARM_CONFIG_B, cfg);
		mdelay(1);
	}
}

static void __dead2 rescue(u_register_t a0, u_register_t a1, u_register_t a2,
			   u_register_t a3)
{

	static uint32_t pages[RESCUE_MAX_PAGES];
	size_t stub = (size_t)(taurus_rescue_stub_end - (const char *)taurus_rescue_stub);
	uintptr_t list = TAURUS_RESCUE_BASE + round_up(stub, 8);
	unsigned int n;
	size_t skip, size;

	if (taurus_io_setup(true) != 0 ||
	    taurus_io_stock_bl2_pages(pages, RESCUE_MAX_PAGES, &n, &skip, &size) != 0) {
		ERROR("BL2: stock BL2 not found in fip1\n");
		panic();
	}
	assert(list + n * sizeof(pages[0]) <= TAURUS_RESCUE_BASE + TAURUS_RESCUE_SIZE);
	NOTICE("BL2: starting the standby BL2 (fip1)\n");
	console_flush();

	/*
	 * BL1 would put the stock BL2's meminfo right after its image: total =
	 * BL1's BL2 region, free = the rest of it. Built from BL1's copy for us.
	 */
	if (a1 >= (uintptr_t)__BL2_END__ && a1 + BL1_MEMINFO_SIZE <= TAURUS_BL1_BL2_END) {
		uint64_t mi[BL1_MEMINFO_SIZE / 8U];
		uintptr_t at = round_up(BL2_BASE + size, 8U);

		memcpy(mi, (const void *)a1, sizeof(mi));
		mi[2] = at;
		mi[3] = TAURUS_BL1_BL2_END - at;
		/* the stub puts it in place after loading the image, see taurus_rescue.S */
		mmio_write_64(TAURUS_RESCUE_MEMINFO, at);
		memcpy((void *)(TAURUS_RESCUE_MEMINFO + 8U), mi, sizeof(mi));
	} else {
		mmio_write_64(TAURUS_RESCUE_MEMINFO, 0);
	}
	/*
	 * BL1 copied this image with its D-cache on, so lines over the stock
	 * BL2's range still hold our bytes. The stub writes with caches off;
	 * once the stock BL2 enables its caches it would read those stale
	 * lines. Drop them without writing back: with caches off our own data
	 * is in SRAM, and everything in this range is replaced anyway.
	 */
	inv_dcache_range(BL2_BASE, TAURUS_RESCUE_BASE + TAURUS_RESCUE_SIZE - BL2_BASE);
	memcpy((void *)TAURUS_RESCUE_BASE, (const void *)taurus_rescue_stub, stub);
	memcpy((void *)list, pages, n * sizeof(pages[0]));
	dsbsy();
	__asm__ volatile("ic iallu" ::: "memory");
	isb();
	((void (*)(uint64_t, uint64_t, uint64_t, uint64_t, const uint32_t *, uint64_t,
		   uint64_t, uint64_t))
		TAURUS_RESCUE_BASE)(a0, a1, a2, a3, (const uint32_t *)list, n, skip, size);
	__builtin_unreachable();
}

void bl2_early_platform_setup2(u_register_t arg0, u_register_t arg1,
			       u_register_t arg2, u_register_t arg3)
{

	console_taurus_register(TAURUS_UART0_BASE, TAURUS_UART0_CLK_IN_HZ,
				TAURUS_UART0_BAUDRATE, &taurus_console);
	taurus_timer_init();

	if (TAURUS_BL2_SHIM != 0 ||
	    mmio_read_32(TAURUS_GLB_SCRATCH) == WARM_MARKER)
		rescue(arg0, arg1, arg2, arg3);

	hold_secondaries();
	wdt_setup();
	mmio_write_32(TAURUS_GLB_SCRATCH, WARM_MARKER);
	mmio_setbits_32(TAURUS_GLB_GLOBAL_CONFIG, WD_RESET_SUBSYS_ENABLE |
			WD_RESET_ALL_BLOCKS | WD_RESET_REMAP | WD_RESET_EXT_RESET);
	wdt_start();
	mmio_write_32(PLAT_TAURUS_FIP_FLAG_ADDR, 1);	/* Active (fip0) */

	if ((mmio_read_32(TAURUS_GLB_DDR_RESET_MODE) & DDR_WARM_RST_MODE) == 0U &&
	    taurus_ddr_init() != 0)
		panic();

	/* BL31's DRAM is secure-only */
	mmio_write_32(TAURUS_DDR_SEC_BASE_0, BL31_BASE);
	mmio_write_32(TAURUS_DDR_SEC_END_0, (BL31_LIMIT - 0x1000U) | 0x3U);
}

void bl2_plat_arch_setup(void)
{
	const mmap_region_t bl_regions[] = {
		MAP_REGION_FLAT(BL_CODE_BASE, BL_CODE_END - BL_CODE_BASE,
				MT_CODE | MT_SECURE),
		MAP_REGION_FLAT(BL_CODE_END, BL2_LIMIT - BL_CODE_END,
				MT_MEMORY | MT_RW | MT_SECURE),
		{0}
	};
	const mmap_region_t plat_regions[] = {
		MAP_REGION_FLAT(TAURUS_SRAM_HANDOFF_BASE, TAURUS_SRAM_HANDOFF_SIZE,
				MT_DEVICE | MT_RW | MT_SECURE),
		MAP_REGION_FLAT(PLAT_TAURUS_PERIPH_BASE, PLAT_TAURUS_PERIPH_SIZE,
				MT_DEVICE | MT_RW | MT_SECURE),
		MAP_REGION_FLAT(BL31_BASE, BL31_LIMIT - BL31_BASE,
				MT_MEMORY | MT_RW | MT_SECURE),
		MAP_REGION_FLAT(PLAT_TAURUS_BL33_BASE,
				PLAT_TAURUS_BL33_MAX_SIZE + PLAT_TAURUS_BL33_STAGE_SIZE,
				MT_MEMORY | MT_RW | MT_NS),
		{0}
	};

	setup_page_tables(bl_regions, plat_regions);
	enable_mmu_el1(0);
}

void bl2_platform_setup(void)
{
	if (taurus_io_setup(false) != 0)
		panic();
}

int bl2_plat_handle_pre_image_load(unsigned int image_id)
{
	if (image_id == BL33_IMAGE_ID)
		taurus_bl33_load_begin(&get_bl_mem_params_node(image_id)->image_info);
	return 0;
}

int bl2_plat_handle_post_image_load(unsigned int image_id)
{
	bl_mem_params_node_t *p = get_bl_mem_params_node(image_id);

	assert(p != NULL);
	if (image_id == BL33_IMAGE_ID) {
		p->ep_info.spsr = SPSR_64(MODE_EL2, MODE_SP_ELX, DISABLE_ALL_EXCEPTIONS);
		return taurus_bl33_load_end(&p->image_info);
	}
	return 0;
}

static bl_mem_params_node_t bl2_mem_params_descs[] = {
	{
		.image_id = BL31_IMAGE_ID,
		SET_STATIC_PARAM_HEAD(ep_info, PARAM_EP, VERSION_2,
				      entry_point_info_t,
				      SECURE | EXECUTABLE | EP_FIRST_EXE),
		.ep_info.pc = BL31_BASE,
		.ep_info.spsr = SPSR_64(MODE_EL3, MODE_SP_ELX, DISABLE_ALL_EXCEPTIONS),
		SET_STATIC_PARAM_HEAD(image_info, PARAM_EP, VERSION_2, image_info_t,
				      IMAGE_ATTRIB_PLAT_SETUP),
		.image_info.image_base = BL31_BASE,
		.image_info.image_max_size = BL31_LIMIT - BL31_BASE,
		.next_handoff_image_id = BL33_IMAGE_ID,
	},
	{
		.image_id = BL33_IMAGE_ID,
		SET_STATIC_PARAM_HEAD(ep_info, PARAM_EP, VERSION_2,
				      entry_point_info_t, NON_SECURE | EXECUTABLE),
		.ep_info.pc = PLAT_TAURUS_BL33_BASE,
		SET_STATIC_PARAM_HEAD(image_info, PARAM_EP, VERSION_2, image_info_t, 0),
		.image_info.image_base = PLAT_TAURUS_BL33_BASE,
		.image_info.image_max_size = PLAT_TAURUS_BL33_MAX_SIZE,
		.next_handoff_image_id = INVALID_IMAGE_ID,
	},
};

REGISTER_BL_IMAGE_DESCS(bl2_mem_params_descs)

bl_load_info_t *plat_get_bl_image_load_info(void)
{
	return get_bl_load_info_from_mem_params_desc();
}

bl_params_t *plat_get_next_bl_params(void)
{
	return get_next_bl_params_from_mem_params_desc();
}

void plat_flush_next_bl_params(void)
{
	flush_bl_params_desc();
}
