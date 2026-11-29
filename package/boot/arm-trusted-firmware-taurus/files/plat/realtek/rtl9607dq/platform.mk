# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
#

PLAT_INCLUDES		:=	-Iplat/realtek/rtl9607dq/include

include lib/xlat_tables_v2/xlat_tables.mk
include lib/libfdt/libfdt.mk
GICV3_SUPPORT_GIC600	:=	1
include drivers/arm/gic/v3/gicv3.mk

PLAT_BL_COMMON_SOURCES	:=	${XLAT_TABLES_LIB_SRCS}				\
				plat/realtek/rtl9607dq/taurus_console.S		\
				plat/realtek/rtl9607dq/taurus_helpers.S

# BL33 is stored gzip-compressed in the FIP
include lib/zlib/zlib.mk

# NAND and FIP image loading, shared by BL2 and BL31
TAURUS_IO_SOURCES	:=	${LIBFDT_SRCS}					\
				plat/realtek/rtl9607dq/taurus_bl33.c		\
				common/image_decompress.c			\
				${ZLIB_SOURCES}					\
				common/desc_image_load.c			\
				drivers/io/io_fip.c				\
				drivers/io/io_mtd.c				\
				drivers/io/io_storage.c				\
				drivers/mtd/nand/core.c				\
				drivers/mtd/nand/spi_nand.c			\
				drivers/mtd/spi-mem/spi_mem.c			\
				drivers/delay_timer/delay_timer.c		\
				plat/realtek/rtl9607dq/taurus_timer.c		\
				plat/realtek/rtl9607dq/taurus_io.c		\
				plat/realtek/rtl9607dq/taurus_qspi.c

TAURUS_DDR_SOURCES	:=	$(addprefix plat/realtek/rtl9607dq/ddr/,	\
				rxi316_dram_init.c rxi316_taurus_params.c	\
				taurus_ddr.c taurus_ddr_train.c)

BL2_SOURCES		+=	lib/cpus/aarch64/cortex_a55.S			\
				${TAURUS_IO_SOURCES}				\
				${TAURUS_DDR_SOURCES}				\
				plat/realtek/rtl9607dq/taurus_bl2_setup.c	\
				plat/realtek/rtl9607dq/taurus_rescue.S

BL31_SOURCES		+=	lib/cpus/aarch64/cortex_a55.S			\
				drivers/arm/cci/cci.c				\
				${TAURUS_IO_SOURCES}				\
				plat/common/plat_psci_common.c			\
				plat/common/plat_gicv3.c			\
				${GICV3_SOURCES}				\
				plat/realtek/rtl9607dq/taurus_bl31_setup.c	\
				plat/realtek/rtl9607dq/taurus_pm.c		\
				plat/realtek/rtl9607dq/taurus_otp.c		\
				plat/realtek/rtl9607dq/taurus_sip_svc.c

USE_COHERENT_MEM	:=	0
HW_ASSISTED_COHERENCY	:=	1
CTX_INCLUDE_AARCH32_REGS :=	0
COLD_BOOT_SINGLE_CPU	:=	1
PROGRAMMABLE_RESET_ADDRESS :=	1
RESET_TO_BL31		:=	0
ENABLE_PIE		:=	0
MULTI_CONSOLE_API	:=	1

# DDR training and size detection access DRAM at low addresses (0, 0x100)
TF_CFLAGS		+=	-fno-delete-null-pointer-checks --param=min-pagesize=0

# 1: BL2 always hands over to the stock BL2 in fip1 (bring-up of BL2 itself)
TAURUS_BL2_SHIM		?=	0
$(eval $(call add_define,TAURUS_BL2_SHIM))



