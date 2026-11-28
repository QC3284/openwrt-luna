/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * BL33 is stored gzip-compressed in the FIP: it is read into a staging
 * buffer in DRAM and unpacked to its load address. Used by BL2 and by BL31
 * behind the stock BL2.
 */

#include <common/bl_common.h>
#include <common/image_decompress.h>
#include <tf_gunzip.h>

#include <platform_def.h>

#include "taurus_private.h"

/* call before BL33 is read: the read goes to the staging buffer */
void taurus_bl33_load_begin(struct image_info *info)
{
	image_decompress_init(PLAT_TAURUS_BL33_STAGE_BASE,
			      PLAT_TAURUS_BL33_STAGE_SIZE, gunzip);
	image_decompress_prepare(info);
}

/* call after BL33 is read: info->image_size is the unpacked size on return */
int taurus_bl33_load_end(struct image_info *info)
{
	return image_decompress(info);
}
