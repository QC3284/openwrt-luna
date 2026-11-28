/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * Image loading for BL2 and BL31: upstream io_mtd + io_fip over spi-nand.
 * fip0 is the Active slot, fip1 the Standby (vendor) slot.
 */

#include <assert.h>
#include <errno.h>
#include <string.h>

#include <common/debug.h>
#include <drivers/io/io_driver.h>
#include <drivers/io/io_fip.h>
#include <drivers/io/io_mtd.h>
#include <drivers/io/io_storage.h>
#include <drivers/nand.h>
#include <drivers/spi_nand.h>
#include <tools_share/firmware_image_package.h>

#include <platform_def.h>

#include "taurus_private.h"

static const io_dev_connector_t *mtd_dev_con, *fip_dev_con;
static uintptr_t mtd_dev_handle, fip_dev_handle;

static io_mtd_dev_spec_t nand_dev_spec = {
	.ops = {
		.init = spi_nand_init,
		.read = nand_read,
		.seek = nand_seek_bb,
	},
};

static io_block_spec_t fip_spec = {
	.offset = TAURUS_FIP0_OFFSET,
	.length = TAURUS_FIP_SIZE,
};

static const io_uuid_spec_t bl31_uuid = { .uuid = UUID_EL3_RUNTIME_FIRMWARE_BL31 };
static const io_uuid_spec_t bl33_uuid = { .uuid = UUID_NON_TRUSTED_FIRMWARE_BL33 };

int plat_get_image_source(unsigned int image_id, uintptr_t *dev_handle,
			  uintptr_t *image_spec)
{
	switch (image_id) {
	case FIP_IMAGE_ID:
		*dev_handle = mtd_dev_handle;
		*image_spec = (uintptr_t)&fip_spec;
		return 0;
	case BL31_IMAGE_ID:
		*image_spec = (uintptr_t)&bl31_uuid;
		break;
	case BL33_IMAGE_ID:
		*image_spec = (uintptr_t)&bl33_uuid;
		break;
	default:
		return -ENOENT;
	}
	*dev_handle = fip_dev_handle;
	return io_dev_init(fip_dev_handle, FIP_IMAGE_ID);
}

int taurus_io_setup(bool standby)
{
	int ret;

	fip_spec.offset = standby ? TAURUS_FIP1_OFFSET : TAURUS_FIP0_OFFSET;
	if (mtd_dev_handle != 0U)
		return 0;

	ret = taurus_qspi_init();
	if (ret == 0)
		ret = register_io_dev_mtd(&mtd_dev_con);
	if (ret == 0)
		ret = io_dev_open(mtd_dev_con, (uintptr_t)&nand_dev_spec, &mtd_dev_handle);
	if (ret == 0)
		ret = register_io_dev_fip(&fip_dev_con);
	if (ret == 0)
		ret = io_dev_open(fip_dev_con, 0, &fip_dev_handle);
	if (ret != 0)
		ERROR("NAND/FIP I/O setup failed (%d)\n", ret);
	return ret;
}

/* BL31 behind the stock BL2: load one FIP image without the BL2 framework */
int taurus_io_load(unsigned int image_id, uintptr_t base, size_t max, size_t *len)
{
	uintptr_t dev, spec, handle;
	size_t size;
	int ret;

	ret = plat_get_image_source(image_id, &dev, &spec);
	if (ret != 0)
		return ret;
	ret = io_open(dev, spec, &handle);
	if (ret != 0)
		return ret;
	ret = io_size(handle, &size);
	if (ret == 0 && (size == 0U || size > max))
		ret = -EFBIG;
	if (ret == 0)
		ret = io_read(handle, base, size, len);
	io_close(handle);
	return ret;
}

/*
 * NAND page numbers of the stock BL2 in fip1, for the rescue stub that reads
 * it over this BL2 with the MMU off. Bad blocks are skipped as nand_read does.
 */
int taurus_io_stock_bl2_pages(uint32_t *pages, unsigned int max, unsigned int *count,
			      size_t *skip, size_t *size)
{
	static const uuid_t bl2 = UUID_TRUSTED_BOOT_FIRMWARE_BL2;
	struct nand_device *nand = get_nand_device();
	static uint64_t page[TAURUS_NAND_PAGE_SIZE / sizeof(uint64_t)];
	fip_toc_header_t *toc = (fip_toc_header_t *)page;
	fip_toc_entry_t *e = (fip_toc_entry_t *)(toc + 1);
	fip_toc_entry_t *end = (fip_toc_entry_t *)((uint8_t *)page + sizeof(page));
	size_t len, extra;
	unsigned int n;
	int ret;

	ret = nand_seek_bb(TAURUS_FIP1_OFFSET, 0, &extra);
	if (ret == 0)
		ret = nand_read(TAURUS_FIP1_OFFSET + extra, (uintptr_t)page, sizeof(page), &len);
	if (ret != 0 || toc->name != TOC_HEADER_NAME)
		return -EIO;

	for (; e + 1 <= end; e++) {
		if (memcmp(&e->uuid, &bl2, sizeof(bl2)) == 0)
			break;
	}
	if (e + 1 > end || e->size == 0U)
		return -ENOENT;

	/* the image need not start on a page: read whole pages, skip the head */
	*skip = e->offset_address % nand->page_size;
	*size = e->size;
	if ((*skip % 4U) != 0U)
		return -EINVAL;
	n = (unsigned int)((*skip + e->size + nand->page_size - 1U) / nand->page_size);
	if (n > max)
		return -EFBIG;

	for (unsigned int i = 0; i < n; i++) {
		unsigned int off = (unsigned int)(e->offset_address - *skip) + i * nand->page_size;
		unsigned int phys, block;

		ret = nand_seek_bb(TAURUS_FIP1_OFFSET, off, &extra);
		if (ret != 0)
			return ret;
		phys = TAURUS_FIP1_OFFSET + off + extra;
		block = phys / nand->block_size;
		while (nand->mtd_block_is_bad(block) == 1) {
			block++;
			phys += nand->block_size;
		}
		pages[i] = phys / nand->page_size;
	}
	*count = n;
	return 0;
}
