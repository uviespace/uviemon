/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/info_drivers.c
 *
 * @brief the info drivers console subcommand
 *
 * Prints the static device-driver table the console reports for the
 * 'info drivers' subcommand: one block per vendor with the driver index,
 * the driver name, the AMBA device identification and the supported
 * version range. The table describes the built-in device-driver set and
 * is not a property of the connected target, so the listing is the same on
 * every board.
 *
 * @author Armin Luntzer (armin.luntzer@univie.ac.at)
 * @date   October, 2026
 */

#include <stdint.h>
#include <stdio.h>

#include <info_drivers.h>


struct info_driver_vendor {
	uint8_t id;		/*!< vendor identification */
	const char *name;	/*!< vendor name as printed */
};

struct info_driver {
	uint8_t vendor;		/*!< vendor identification */
	uint8_t index;		/*!< driver index within the vendor block */
	uint16_t id;		/*!< AMBA device identification */
	uint8_t minver;		/*!< lowest supported device version */
	uint8_t maxver;		/*!< highest supported device version */
	const char *name;	/*!< driver name */
};

/* the vendor blocks in print order */

static const struct info_driver_vendor info_drivers_vendors[] = {
	{0x01,	"Frontgrade Gaisler"},
	{0x04,	"European Space Agency"},
	{0xac,	"Microsemi Corporation"},
};

/* the device drivers, grouped by vendor */

static const struct info_driver info_drivers_table[] = {
	{0x01,   0, 0x002,   0,   1,	"LEON2 Debug Support Unit"},
	{0x01,   1, 0x003,   0,   3,	"LEON3 SPARC V8 Processor"},
	{0x01,   2, 0x004,   0,   1,	"LEON3 Debug Support Unit"},
	{0x01,   3, 0x006,   0,   0,	"AHB/APB Bridge"},
	{0x01,   4, 0x007,   0,   0,	"AHB Debug UART"},
	{0x01,   5, 0x008,   0,   0,	"Simple SRAM Controller"},
	{0x01,   6, 0x009,   0,   1,	"PC133 SDRAM Controller"},
	{0x01,   7, 0x00a,   0,   0,	"Synchronous SRAM Controller"},
	{0x01,   8, 0x00b,   0,   1,	"I2C to AHB Bridge"},
	{0x01,   9, 0x00c,   0,   1,	"Generic UART"},
	{0x01,  10, 0x00d,   0,   4,	"Multi-processor Interrupt Ctrl."},
	{0x01,  11, 0x00e,  63,   0,	"Single-port AHB SRAM module"},
	{0x01,  12, 0x00f,  63,   0,	"Dual-port AHB SRAM module"},
	{0x01,  13, 0x011,   0,   1,	"Modular Timer Unit"},
	{0x01,  14, 0x012,   0,   1,	"Simple 32-bit PCI Target"},
	{0x01,  15, 0x014,   0,   1,	"Fast 32-bit PCI Bridge"},
	{0x01,  16, 0x015,   0,   1,	"32-bit PCI Trace Buffer"},
	{0x01,  17, 0x017,   0,   2,	"AMBA Trace Buffer"},
	{0x01,  18, 0x019,   0,   7,	"OC CAN AHB interface"},
	{0x01,  19, 0x01a,   0,   2,	"General Purpose I/O port"},
	{0x01,  20, 0x01c,   0,   1,	"JTAG Debug Link"},
	{0x01,  21, 0x01d,   0,   0,	"GR Ethernet MAC"},
	{0x01,  22, 0x01f,   0,   0,	"SpaceWire Serial Link"},
	{0x01,  23, 0x020,   0,   2,	"AHB-to-AHB Bridge"},
	{0x01,  24, 0x021,   0, 255,	"GR USB 2.0 Device Controller"},
	{0x01,  25, 0x023,   0,   0,	"Multi-port DDR controller"},
	{0x01,  26, 0x025,   0,   0,	"Single-port DDR266 controller"},
	{0x01,  27, 0x026,   0,   1,	"USB Enhanced Host Controller"},
	{0x01,  28, 0x027,   0,   1,	"USB Universal Host Controller"},
	{0x01,  29, 0x028,   0,   3,	"AMBA Wrapper for OC I2C-master"},
	{0x01,  30, 0x029,   0,   0,	"GRSPW2 SpaceWire Serial Link"},
	{0x01,  31, 0x02c,   0,   1,	"Clock gating unit"},
	{0x01,  32, 0x02d,   0,   5,	"SPI Controller"},
	{0x01,  33, 0x02e,   0,   1,	"Single-port DDR2 controller"},
	{0x01,  34, 0x030,   0,   1,	"CCSDS Telemetry Encoder"},
	{0x01,  35, 0x031,   0,   2,	"CCSDS Telecommand Decoder"},
	{0x01,  36, 0x034,   0,   1,	"ESA HurriCANe CAN with DMA"},
	{0x01,  37, 0x037,   0,   0,	"General Purpose I/O with Pulses"},
	{0x01,  38, 0x038,   0,   1,	"Timer Unit with Latches"},
	{0x01,  39, 0x03d,   0,   0,	"CAN Controller with DMA"},
	{0x01,  40, 0x03e,   0,   1,	"I2C Slave"},
	{0x01,  41, 0x045,   0,   1,	"SPI Memory Controller"},
	{0x01,  42, 0x047,   0,   0,	"LEON4 Statistics Unit"},
	{0x01,  43, 0x048,   0,   1,	"LEON4 SPARC V8 Processor"},
	{0x01,  44, 0x049,   0,   1,	"LEON4 Debug Support Unit"},
	{0x01,  45, 0x04a,   0,   1,	"PWM generator"},
	{0x01,  46, 0x04b,   0,   1,	"L2-Cache Controller"},
	{0x01,  47, 0x04c,   0,   1,	"64-bit PC133 SDRAM Controller"},
	{0x01,  48, 0x04d,   0,   0,	"MIL-STD-1553B Interface"},
	{0x01,  49, 0x04f,   0,   1,	"IO Memory Management Unit"},
	{0x01,  50, 0x050,  63,   0,	"Generic FT AHB SRAM module"},
	{0x01,  51, 0x051,   0,   3,	"Simple FT SRAM Controller"},
	{0x01,  52, 0x052,   0,   0,	"AHB Status Register"},
	{0x01,  53, 0x053,   0,   3,	"LEON3FT SPARC V8 Processor"},
	{0x01,  54, 0x054,   0,   1,	"Memory controller with EDAC"},
	{0x01,  55, 0x055,   0,   1,	"FT PC133 SDRAM Controller"},
	{0x01,  56, 0x056,   0,   0,	"FT 8-bit SRAM/16-bit IO Ctrl"},
	{0x01,  57, 0x057,   0,   0,	"AHB Memory Scrubber"},
	{0x01,  58, 0x058,   0,   0,	"64-bit FT SDRAM Controller"},
	{0x01,  59, 0x059,   0, 255,	"NAND Flash Controller"},
	{0x01,  60, 0x05b,   0,   1,	"N2X PLL Dynamic Config. i/f"},
	{0x01,  61, 0x05c,   0,   0,	"SPI to AHB Bridge"},
	{0x01,  62, 0x05d,   0, 255,	"Muxed FT DDR/SDRAM controller"},
	{0x01,  63, 0x060,   0,   2,	"PS2 interface"},
	{0x01,  64, 0x062,   0,   0,	"On chip Logic Analyzer"},
	{0x01,  65, 0x063,   0,   1,	"SVGA frame buffer"},
	{0x01,  66, 0x06b,   0,   0,	"Xilinx MIG DDR2 Controller"},
	{0x01,  67, 0x06d,   0, 255,	"Switchover Logic"},
	{0x01,  68, 0x06e,   0,   1,	"UART with large FIFO"},
	{0x01,  69, 0x06f,   0, 255,	"Analogue multiplexer control"},
	{0x01,  70, 0x070,   0,   1,	"AMBA Wrapper for Core1553BBC"},
	{0x01,  71, 0x071,   0,   1,	"AMBA Wrapper for Core1553BRT"},
	{0x01,  72, 0x072,   0,   1,	"AMBA Wrapper for Core1553BRM"},
	{0x01,  73, 0x075,   0,   1,	"AMBA Wrapper for CorePCIF"},
	{0x01,  74, 0x07c,   0,   1,	"GRPCI2 PCI/AHB bridge"},
	{0x01,  75, 0x07e,   0,   0,	"GRPCI2 Trace buffer"},
	{0x01,  76, 0x080,   0,   1,	"SatCAN controller"},
	{0x01,  77, 0x087,   0,   0,	"General Purpose Register"},
	{0x01,  78, 0x08a,   0,   0,	"GRSPW Router DMA interface"},
	{0x01,  79, 0x08b,   0,   0,	"GRSPW Router"},
	{0x01,  80, 0x08f,   0,   0,	"General Purpose Register Bank"},
	{0x01,  81, 0x090,   0,   0,	"Xilinx MIG DDR3 Controller"},
	{0x01,  82, 0x091,   0,   0,	"GRSPW Router SIST"},
	{0x01,  83, 0x095,   0,   2,	"GRDMAC DMA Controller"},
	{0x01,  84, 0x096,   0,   0,	"Avalon-MM memory controller"},
	{0x01,  85, 0x097,   0,   2,	"CCSDS TDP / SpaceWire I/F"},
	{0x01,  86, 0x098,   0,   1,	"LEON3 Statistics Unit"},
	{0x01,  87, 0x09a,   0,   2,	"Reconfiguration Module"},
	{0x01,  88, 0x09b,   0,   2,	"CCSDS Memory Access Protocol"},
	{0x01,  89, 0x09c,   0,   2,	"Discrete Command Pulse Gen"},
	{0x01,  90, 0x09d,   0,   2,	"AMBA Protection Unit"},
	{0x01,  91, 0x0a1,   0,   2,	"FDIR Reset Controller"},
	{0x01,  92, 0x0a3,  63,   0,	"Dual-port AHB(/CPU) On-Chip RAM"},

	{0x04,   0, 0x002,   0,   0,	"LEON2 SPARC V8 Processor"},
	{0x04,   1, 0x003,   0,   0,	"LEON2 Peripheral Bus"},
	{0x04,   2, 0x005,   0,   0,	"LEON2 Interrupt Controller"},
	{0x04,   3, 0x006,   0,   0,	"LEON2 Timer"},
	{0x04,   4, 0x007,   0,   1,	"LEON2 UART"},
	{0x04,   5, 0x008,   0,   0,	"LEON2 Configuration Register"},
	{0x04,   6, 0x009,   0,   0,	"LEON2 Input/Output"},
	{0x04,   7, 0x00f,   0,   1,	"LEON2 Memory Controller"},
	{0x04,   8, 0x013,   0,   0,	"LEON2 AHB Debug UART"},
	{0x04,   9, 0x016,   0,   0,	"LEON2 Secondary Irq Controller"},
	{0x04,  10, 0x017,   0,   0,	"LEON2 AHB Status Register"},
	{0x04,  11, 0x018,   0,   0,	"LEON2 Write Protection"},
	{0x04,  12, 0x019,   0,   0,	"LEON2 Extended Write Protection"},
	{0x04,  13, 0x022,   0,   1,	"AT697 PCI interface"},

	{0xac,   0, 0x002,  63,   0,	"RTG4 FDDR East Controller"},
	{0xac,   1, 0x003,  63,   0,	"RTG4 FDDR West Controller"},
	{0xac,   2, 0x005,  63,   0,	"MDDR Bridge"},
	{0xac,   3, 0x007,  63,   0,	"SERDES Interface"},
	{0xac,   4, 0x00a,  63,   0,	"RTG4 SERDES Interface"},
};


/**
 * @brief print the available device drivers
 */

void info_drivers(void)
{
	uint32_t i;
	uint32_t n;

	const struct info_driver *drv;

	const struct info_driver_vendor *ven;

	char buf[64];


	n = sizeof(info_drivers_table) / sizeof(info_drivers_table[0]);

	for (ven = &info_drivers_vendors[0]; ven->name; ven++) {
		snprintf(buf, sizeof(buf), "%s (0x%02x)", ven->name, ven->id);
		printf("   %-41sID        VERSION\n", buf);

		for (i = 0; i < n; i++) {
			drv = &info_drivers_table[i];
			if (drv->vendor != ven->id)
				continue;

			printf("%7u %-35s0x%03x%7u - %-3u\n", drv->index,
			       drv->name, drv->id, drv->minver, drv->maxver);
		}
	}
}
