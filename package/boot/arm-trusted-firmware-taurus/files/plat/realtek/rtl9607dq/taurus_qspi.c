/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 *
 * RTL9607DQ serial flash controller as a bus for the TF-A spi-mem and
 * spi-nand drivers. Register and field names follow the SoC register map
 * (FLASH_SF_*); the access codes are the ones the stock BL2 uses.
 *
 * Only read commands reach the flash: no program, erase, write-enable or
 * feature write is ever sent.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <drivers/delay_timer.h>
#include <drivers/spi_mem.h>
#include <drivers/spi_nand.h>
#include <lib/mmio.h>
#include <libfdt.h>

#include <platform_def.h>

#define FLASH_TYPE			(TAURUS_QSPI_BASE + 0x0c)
#define  FLASH_TYPE_PIN			BIT_32(15)	/* flashPin; type, width, size 0 */
#define FLASH_FLASH_ACCESS_START	(TAURUS_QSPI_BASE + 0x10)
#define  SFLASH_REG_REQ			BIT_32(1)
#define  SFLASH_BUSY			BIT_32(16)
#define FLASH_SF_ACCESS			(TAURUS_QSPI_BASE + 0x30)
#define  SF_AC_CODE(c)			((uint32_t)(c) << 8)
#define  SF_AC_OPCODE			0x0U	/* command only */
#define  SF_AC_OPCODE_ADDR3		0x5U	/* command + 3 address bytes */
#define  SF_AC_EXTENDED			0xfU	/* counts from FLASH_SF_EXT_ACCESS */
#define  SF_FORCE_TERM			BIT_32(12)
#define  SF_FORCE_BURST			BIT_32(13)
#define  SF_MIO_DATA			BIT_32(24)	/* multi-IO for the data phase */
#define  SF_MIO_QUAD			(2U << 30)
#define FLASH_SF_EXT_ACCESS		(TAURUS_QSPI_BASE + 0x34)
#define  SF_EXT_DATA_COUNT(n)		(((uint32_t)(n) & 0x1fffU) << 8)
#define  SF_EXT_ADDR_COUNT(n)		(((uint32_t)(n) & 0x7U) << 21)
#define  SF_EXT_DUMMY_COUNT(n)		(((uint32_t)(n) & 0x3fU) << 24)
#define  SF_EXT_NO_DUMMY		SF_EXT_DUMMY_COUNT(0x3f)
#define  SF_EXT_DIR_RD_CMD_EN		BIT_32(31)
#define FLASH_SF_ADDRESS		(TAURUS_QSPI_BASE + 0x38)
#define FLASH_SF_DATA			(TAURUS_QSPI_BASE + 0x3c)
#define FLASH_SF_TIMING			(TAURUS_QSPI_BASE + 0x40)
/*
 * Clock width 8: LS_AXI / 2 = 100 MHz, the fastest setting of the
 * controller; read pipe latency 1, 20 clocks idle/hold/setup. The
 * reset value runs the flash at LS_AXI / 18 = 11 MHz.
 */
#define  SF_TIMING_100MHZ		0x18141414U

static int qspi_start(void)
{
	uint64_t timeout = timeout_init_us(200000U);

	mmio_write_32(FLASH_FLASH_ACCESS_START, SFLASH_REG_REQ);
	do {
		if ((mmio_read_32(FLASH_FLASH_ACCESS_START) &
		     (SFLASH_BUSY | SFLASH_REG_REQ)) == 0U)
			return 0;
	} while (!timeout_elapsed(timeout));
	return -ETIMEDOUT;
}

/* command, optional address bytes, optional dummy clocks, data in */
static int qspi_extended(const struct spi_mem_op *op)
{
	unsigned int naddr = op->addr.nbytes, ndummy = op->dummy.nbytes;
	unsigned int len = op->data.nbytes;
	uint64_t addr = op->addr.val;
	uint8_t *buf = op->data.buf;
	uint32_t word;
	int ret = 0;

	/* READ ID: the stock BL2 sends one zero address byte after 0x9f */
	if (naddr == 0U && ndummy <= 1U) {
		naddr = 1U;
		addr = 0U;
		ndummy = 0U;
	}
	if (naddr == 0U || naddr > 4U || op->data.dir != SPI_MEM_DATA_IN ||
	    len == 0U || len > 0x2000U)
		return -EINVAL;

	mmio_write_32(FLASH_SF_ACCESS, SF_AC_CODE(SF_AC_EXTENDED) |
		      (len > 4U ? SF_FORCE_BURST : 0U) |
		      (op->data.buswidth == SPI_MEM_BUSWIDTH_4_LINE ?
		       SF_MIO_QUAD | SF_MIO_DATA : 0U));
	mmio_write_32(FLASH_SF_EXT_ACCESS, SF_EXT_DIR_RD_CMD_EN | op->cmd.opcode |
		      SF_EXT_DATA_COUNT(len - 1U) | SF_EXT_ADDR_COUNT(naddr - 1U) |
		      (ndummy ? SF_EXT_DUMMY_COUNT(8U * ndummy - 1U) : SF_EXT_NO_DUMMY));
	mmio_write_32(FLASH_SF_ADDRESS, (uint32_t)addr);

	for (unsigned int i = 0; i < len; i += 4U) {
		ret = qspi_start();
		if (ret != 0)
			break;
		word = mmio_read_32(FLASH_SF_DATA);
		memcpy(buf + i, &word, len - i < 4U ? len - i : 4U);
	}

	if (len > 4U)
		mmio_write_32(FLASH_SF_ACCESS, SF_AC_CODE(SF_AC_EXTENDED) | SF_FORCE_TERM);
	mmio_write_32(FLASH_SF_ACCESS, 0U);
	return ret;
}

static int taurus_qspi_exec_op(const struct spi_mem_op *op)
{
	/* multi-IO only in the data phase, of the cache reads */
	if (op->cmd.buswidth > 1U || op->addr.buswidth > 1U ||
	    op->dummy.buswidth > 1U ||
	    (op->data.buswidth > 1U &&
	     op->cmd.opcode != SPI_NAND_OP_READ_FROM_CACHE_4X))
		return -ENOTSUP;

	switch (op->cmd.opcode) {
	case SPI_NAND_OP_RESET:
		mmio_write_32(FLASH_SF_ACCESS, SF_AC_CODE(SF_AC_OPCODE) | op->cmd.opcode);
		return qspi_start();
	case SPI_NAND_OP_LOAD_PAGE:
		if (op->addr.nbytes != 3U || op->data.nbytes != 0U)
			return -EINVAL;
		mmio_write_32(FLASH_SF_ADDRESS, (uint32_t)op->addr.val);
		mmio_write_32(FLASH_SF_ACCESS, SF_AC_CODE(SF_AC_OPCODE_ADDR3) | op->cmd.opcode);
		mmio_write_32(FLASH_SF_EXT_ACCESS, 0U);
		return qspi_start();
	case SPI_NAND_OP_SET_FEATURE:
		/*
		 * spi-nand switches on-die ECC off to read bad-block markers.
		 * Nothing is written to the chip: ECC stays on as BL1 left it,
		 * which leaves the spare-area marker bytes as they are.
		 */
		return op->addr.val == SPI_NAND_REG_CFG ? 0 : -EPERM;
	case SPI_NAND_OP_GET_FEATURE:
	case SPI_NAND_OP_READ_ID:
	case SPI_NAND_OP_READ_FROM_CACHE:
	case SPI_NAND_OP_READ_FROM_CACHE_4X:
		return qspi_extended(op);
	default:
		/* no program, erase, write-enable or set-feature */
		return -EPERM;
	}
}


static int taurus_qspi_claim_bus(unsigned int cs)
{
	return cs == 0U ? 0 : -EINVAL;
}

static void taurus_qspi_release_bus(void)
{
}

static int taurus_qspi_set_speed(unsigned int hz)
{
	return 0;	/* fixed 100 MHz, set in taurus_qspi_init() */
}

static int taurus_qspi_set_mode(unsigned int mode)
{
	return (mode & ~SPI_RX_QUAD) == 0U ? 0 : -ENOTSUP;
}

static const struct spi_bus_ops taurus_qspi_ops = {
	.claim_bus = taurus_qspi_claim_bus,
	.release_bus = taurus_qspi_release_bus,
	.set_speed = taurus_qspi_set_speed,
	.set_mode = taurus_qspi_set_mode,
	.exec_op = taurus_qspi_exec_op,
};

/*
 * spi-mem reads its slave from a DT node; BL1 passes no DTB, so describe the
 * one fixed SPI-NAND here.
 */
int taurus_qspi_init(void)
{
	static uint64_t fdt[32];
	int ret;

	/*
	 * SPI-NAND mode as the stock BL2 sets it; BL1 leaves flashSize = 3,
	 * with which page-sized burst reads return zeros.
	 */
	mmio_write_32(FLASH_TYPE, FLASH_TYPE_PIN);
	mmio_write_32(FLASH_SF_TIMING, SF_TIMING_100MHZ);

	ret = fdt_create(fdt, sizeof(fdt));
	ret |= fdt_finish_reservemap(fdt);
	ret |= fdt_begin_node(fdt, "");
	ret |= fdt_begin_node(fdt, "spi");
	ret |= fdt_begin_node(fdt, "flash@0");
	ret |= fdt_property_u32(fdt, "reg", 0);
	ret |= fdt_property_u32(fdt, "spi-max-frequency", 100000000);
	ret |= fdt_property_u32(fdt, "spi-rx-bus-width", 4);
	ret |= fdt_end_node(fdt);
	ret |= fdt_end_node(fdt);
	ret |= fdt_end_node(fdt);
	ret |= fdt_finish(fdt);
	if (ret != 0)
		return -ENOMEM;

	return spi_mem_init_slave(fdt, fdt_path_offset(fdt, "/spi"), &taurus_qspi_ops);
}

int plat_get_spi_nand_data(struct spinand_device *device)
{
	device->nand_dev->page_size = TAURUS_NAND_PAGE_SIZE;
	device->nand_dev->block_size = TAURUS_NAND_BLOCK_SIZE;
	device->nand_dev->size = TAURUS_NAND_SIZE;
	/* 1-1-4 cache read; the FM25S01A needs no quad-enable bit */
	device->spi_read_cache_op.cmd.opcode = SPI_NAND_OP_READ_FROM_CACHE_4X;
	device->spi_read_cache_op.data.buswidth = SPI_MEM_BUSWIDTH_4_LINE;
	return 0;
}
