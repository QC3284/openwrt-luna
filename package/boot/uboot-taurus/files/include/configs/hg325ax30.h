/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * Configuration for the VSOL HG325AX30 (Realtek RTL9607DQ)
 */

#ifndef __HG325AX30_H
#define __HG325AX30_H

#define CFG_SYS_SDRAM_BASE		0x00000000

/* the APB clock feeding the Cortina UART and watchdog */
#define CORTINA_UART_CLOCK		125000000
#define CORTINA_PER_IO_FREQ		125000000

#endif
