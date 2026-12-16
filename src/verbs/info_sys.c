/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/info_sys.c
 *
 * @brief per-device system device report
 *
 * The device listing behind the 'ambapp' and 'info sys' console commands:
 * reads the AMBA plug and play configuration through ambapp_scan() and
 * prints the installed components either as one-line kernel-style records
 * (ambapp_list) or as the per-device report (info_sys).
 *
 * The info_sys() report prints one block per component with the instance
 * name, the vendor, the long device name, the AHB master index, the
 * decoded AHB/APB address ranges, the interrupt line and the disabled
 * state of a component whose clock gate is closed. A device present
 * both as AHB master and AHB slave prints once under its master record,
 * folding in the slave banks (as for satcan0 and grtc0). Every AHB record
 * prints its first matching unused APB record as an additional address
 * range; the interrupt line comes from the master, else the slave, else
 * the merged APB record. The device names, the instance name prefixes and
 * the 'adevN' fallback cover the GR712RC and GR740 components.
 *
 * The GR740 scan is rooted at the debug link bus AMBA I/O area so that the
 * buses are visited root-first, the debug bus then the main, L2 and bus2
 * buses through the AHB-to-AHB bridge chain, and the collected records
 * print in bus order. The instance number counts the already printed
 * records that share the name prefix, and the 'adevN' fallback is the
 * printed position of the record.
 *
 * @author Armin Luntzer (armin.luntzer@univie.ac.at)
 * @date   September, 2026
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <address_map.h>
#include <ambapp.h>
#include <clkgate.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <target.h>


enum info_sys_gate_mode {
	INFO_SYS_GATE_SHARED,
	INFO_SYS_GATE_INSTANCE,
	INFO_SYS_GATE_FIRST_ONLY
};

struct ambapp_device_info {
	uint16_t device;	/*!< Gaisler device identification */
	const char *prefix;	/*!< instance name prefix, NULL for adevN */
	const char *name;	/*!< full device name */
};

struct info_sys_gate {
	uint16_t device;	/*!< Gaisler device identification */
	const char *core;	/*!< clock gate core name */
	uint8_t mode;		/*!< instance selection for the gate */
};

/* full device names and instance name prefixes of the GR712RC/GR740
 * plug and play devices; the LEON3/LEON4/LEON4DSU names extend the
 * LEON3FT entry in the same naming scheme
 */

static const struct ambapp_device_info info_sys_devices[] = {
	{AMBAPP_GAISLER_LEON3,		"cpu",		"LEON3 SPARC V8 Processor"},
	{AMBAPP_GAISLER_LEON3DSU,	"dsu",		"LEON3 Debug Support Unit"},
	{AMBAPP_GAISLER_APBMST,		"apbmst",	"AHB/APB Bridge"},
	{AMBAPP_GAISLER_APBUART,	"uart",		"Generic UART"},
	{AMBAPP_GAISLER_IRQMP,		"irqmp",	"Multi-processor Interrupt Ctrl."},
	{AMBAPP_GAISLER_AHBRAM,		"ahbram",	"Generic FT AHB SRAM module"},
	{AMBAPP_GAISLER_GPTIMER,	"gptimer",	"Modular Timer Unit"},
	{AMBAPP_GAISLER_DSUCTRL,	"dsu",		"LEON3 Debug Support Unit"},
	{AMBAPP_GAISLER_CANAHB,		"occan",	"OC CAN AHB interface"},
	{AMBAPP_GAISLER_GPIO,		"gpio",		"General Purpose I/O port"},
	{AMBAPP_GAISLER_AHBJTAG,	"ahbjtag",	"JTAG Debug Link"},
	{AMBAPP_GAISLER_ETHMAC,		"greth",	"GR Ethernet MAC"},
	{AMBAPP_GAISLER_I2CMST,		"i2cmst",	"AMBA Wrapper for OC I2C-master"},
	{AMBAPP_GAISLER_SPW2,		"grspw",	"GRSPW2 SpaceWire Serial Link"},
	{AMBAPP_GAISLER_CLKGATE,	"grcg",		"Clock gating unit"},
	{AMBAPP_GAISLER_SPICTRL,	"spi",		"SPI Controller"},
	{AMBAPP_GAISLER_SLINK,		NULL,		"SLINK Master"},
	{AMBAPP_GAISLER_GRTM,		NULL,		"CCSDS Telemetry Encoder"},
	{AMBAPP_GAISLER_GRTC,		NULL,		"CCSDS Telecommand Decoder"},
	{AMBAPP_GAISLER_GRHCAN,		"occan",	"OC CAN AHB interface"},
	{AMBAPP_GAISLER_GRTIMER,	"grtimer",	"Timer Unit with Latches"},
	{AMBAPP_GAISLER_ASCS,		NULL,		"ASCS Master"},
	{AMBAPP_GAISLER_LEON4,		"cpu",		"LEON4 SPARC V8 Processor"},
	{AMBAPP_GAISLER_LEON4DSU,	"dsu",		"LEON4 Debug Support Unit"},
	{AMBAPP_GAISLER_FTAHBRAM,	"ahbram",	"Generic FT AHB SRAM module"},
	{AMBAPP_GAISLER_AHBSTAT,	"ahbstat",	"AHB Status Register"},
	{AMBAPP_GAISLER_LEON3FT,	"cpu",		"LEON3FT SPARC V8 Processor"},
	{AMBAPP_GAISLER_FTMCTRL,	"mctrl",	"Memory controller with EDAC"},
	{AMBAPP_GAISLER_B1553BRM,	NULL,		"AMBA Wrapper for Core1553BRM"},
	{AMBAPP_GAISLER_SATCAN,		NULL,		"SatCAN controller"},
	{AMBAPP_GAISLER_CANMUX,		NULL,		"CAN Bus multiplexer"},
	{AMBAPP_GAISLER_GPREG,		"gpreg",	"General Purpose Register"},
	{AMBAPP_GAISLER_AHB2AHB,	"ahb2ahb",	"AHB-to-AHB Bridge"},
	{AMBAPP_GAISLER_L2CACHE,	"l2cache",	"L2-Cache Controller"},
	{AMBAPP_GAISLER_GRIOMMU,	"iommu",	"IO Memory Management Unit"},
	{AMBAPP_GAISLER_GRIOMMU2,	NULL,		"IOMMU secondary master i/f"},
	{AMBAPP_GAISLER_MEMSCRUB,	"memscrub",	"AHB Memory Scrubber"},
	{AMBAPP_GAISLER_AHBTRACE,	"ahbtrace",	"AMBA Trace Buffer"},
	{AMBAPP_GAISLER_DDRSDMUX,	"ddrsdmux",	"Muxed FT DDR/SDRAM controller"},
	{AMBAPP_GAISLER_DDRSP,		"ddrspa",	"Single-port DDR266 controller"},
	{AMBAPP_GAISLER_SDCTRL64,	"sdctrl",	"64-bit PC133 SDRAM Controller"},
	{AMBAPP_GAISLER_GRPCI2,		"pci",		"GRPCI2 PCI/AHB bridge"},
	{AMBAPP_GAISLER_GRPCI2_TB,	"pcitrace",	"GRPCI2 Trace buffer"},
	{AMBAPP_GAISLER_SPWROUTER,	"spwrtr",	"GRSPW Router"},
	{AMBAPP_GAISLER_SPW2_DMA,	"grspw",	"GRSPW Router DMA interface"},
	{AMBAPP_GAISLER_L4STAT,		"l4stat",	"LEON4 Statistics Unit"},
	{AMBAPP_GAISLER_GRCAN,		"grcan",	"CAN Controller with DMA"},
	{AMBAPP_GAISLER_GR1553B,	"gr1553b",	"MIL-STD-1553B Interface"},
	{AMBAPP_GAISLER_GPREGBANK,	"gpreg",	"General Purpose Register Bank"},
	{AMBAPP_GAISLER_SPWTDP,		"spwtdp",	"CCSDS TDP / SpaceWire I/F"},
	{AMBAPP_GAISLER_GR740THS,	NULL,		"Temperature sensor"},
	{AMBAPP_GAISLER_EDCLMST,	"edcl",		"EDCL master interface"},
	{0,				NULL,		NULL}
};

/* clock gate mapping of the version 1 clock gating unit: the gates of the
 * GR740 table, keyed by the plug and play device of each gated component.
 * A version 0 unit carries no gate table, so every device keeps its report.
 */

static const struct info_sys_gate info_sys_gates[] = {
	{AMBAPP_GAISLER_ETHMAC,		"GRETH",	INFO_SYS_GATE_INSTANCE},
	{AMBAPP_GAISLER_SPWROUTER,	"SPWRTR",	INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_GRPCI2,		"PCI",		INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_GRPCI2_TB,	"PCI",		INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_GR1553B,	"GR1553B",	INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_GRCAN,		"GRCAN",	INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_L4STAT,		"L4STAT",	INFO_SYS_GATE_INSTANCE},
	{AMBAPP_GAISLER_APBUART,	"APBUART",	INFO_SYS_GATE_INSTANCE},
	{AMBAPP_GAISLER_SPICTRL,	"SPICTRL",	INFO_SYS_GATE_SHARED},
	{AMBAPP_GAISLER_FTMCTRL,	"MCTRL",	INFO_SYS_GATE_SHARED},
	{0,				NULL,		0}
};

/* cache replacement policy names, indexed by the REPL field of the ASI 2
 * cache configuration registers
 */

static const char *const info_sys_replacement[] = {
	", dir",
	", lru",
	", lrr",
	", rnd"
};

/* floating-point unit names, indexed by the FPU field of ASR17 */

static const char *const info_sys_fpu[] = {
	NULL,
	", GRFPU",
	", Meiko FPU",
	", GRFPU-lite"
};

/* fixed AMBA I/O area of the GR740 debug link bus: the plug and play
 * root that puts the buses in the visit order, the debug bus first and
 * the main, L2 and bus2 buses reached through the AHB-to-AHB bridge
 * chain
 */
#define INFO_SYS_GR740_DBUS	0xeff00000

#define INFO_SYS_GR740_SPW_APB	0xe4000000

/* record type of the synthesized GR740 SDRAM controller device; it lies
 * outside the AMBAPP_VISIT_* range so that the record sorts and renders
 * after every scanned record
 */
#define INFO_SYS_SYNTH_TYPE	0x7f

/* the baud rate the console reports when the target clock was not detected
 * and the APBUART FIFO probe control bit
 */
#define INFO_SYS_UART_DEFAULT_BAUD	38400

#define INFO_SYS_UART_CTRL_FA		(1U << 11)

/* GR740 AHB memory scrubber, L2-cache, statistics unit, timer, SpaceWire
 * router, Ethernet and IOMMU registers the per-device detail report decodes
 */
#define INFO_SYS_MEMSCRUB_RANGE		0x1c

#define INFO_SYS_L2C_STATUS		0x04

#define INFO_SYS_L2C_SPLIT		0x3c

#define INFO_SYS_AHBTRACE_INDEX		0x04

#define INFO_SYS_AHBTRACE_NI_LINES	0x1000

#define INFO_SYS_L4STAT_CAP		0x80

#define INFO_SYS_TIMER_CONFIG		0x08

#define INFO_SYS_TIMER_SCALER		0x04

#define INFO_SYS_TIMER_RELOAD		0x14

#define INFO_SYS_SPWRTR_CFG		0xa00

#define INFO_SYS_SPWRTR_VER		0xa08

#define INFO_SYS_GRETH_GA		(1U << 27)

#define INFO_SYS_GRETH_EA		(1U << 31)

#define INFO_SYS_GRETH_EDCL_IP		0x1c

#define INFO_SYS_IOMMU_A		(1U << 31)

#define INFO_SYS_IOMMU_AC		(1U << 30)

#define INFO_SYS_IOMMU_I		(1U << 15)

#define INFO_SYS_IOMMU_IT		(1U << 14)

#define INFO_SYS_IOMMU_MB		(1U << 8)

/* GR712RC memory controller fields the info sys bank report decodes */
#define INFO_SYS_MCFG1_PROM_WIDTH_SHIFT	8

#define INFO_SYS_MCFG2_SDRAM_COLSZ_SHIFT	21

#define INFO_SYS_MCFG2_SDRAM_TCAS	(1U << 26)

#define INFO_SYS_MCFG3_REFRESH_SHIFT	12

#define INFO_SYS_MCFG3_REFRESH_MASK	0x7fff

#define INFO_SYS_GR712RC_SDRAM_WIDTH	32

/* GR740 SDCFG1 fields the synthesized SDRAM controller detail decodes */
#define INFO_SYS_SDCFG1_TCAS		(1U << 26)

#define INFO_SYS_SDCFG1_BSZ_SHIFT	23

#define INFO_SYS_SDCFG1_BSZ_MASK	(7U << INFO_SYS_SDCFG1_BSZ_SHIFT)

#define INFO_SYS_SDCFG1_COL_SHIFT	21

#define INFO_SYS_SDCFG1_64BIT		(1U << 15)

#define INFO_SYS_SDCFG1_REFRESH_MASK	0x7fff

/* ASI 2 system registers the DSU detail report reads, and the 80-byte CPU
 * capability line wrapped at 64 characters
 */
#define INFO_SYS_CACHE_ASI		0x02

#define INFO_SYS_CACHE_CTRL		0x00

#define INFO_SYS_ICACHE_CFG		0x08

#define INFO_SYS_DCACHE_CFG		0x0c

#define INFO_SYS_CPU_LINE_SIZE		80

#define INFO_SYS_CPU_LINE_BREAK		64

#define INFO_SYS_CPU_LINE_PREFIX	"       "


static uint32_t info_sys_scan(struct ambapp_dev *devs, uint32_t max)
{
	uint32_t root;


	root = info_sys_scan_root();

	return ambapp_scan(root, 0, 0, AMBAPP_VISIT_AHBMASTER | AMBAPP_VISIT_AHBSLAVE |
			   AMBAPP_VISIT_APBSLAVE, devs, max);
}


/* the GR740 SDRAM controller behind the DDRSDMUX controller: it has no
 * plug and play record, so a device entry is synthesized and reported
 * after every scanned record with the DDRSDMUX window as its banks
 */

static uint32_t info_sys_add_sdctrl(struct ambapp_dev *devs, uint32_t n, uint32_t max)
{
	uint32_t i;

	struct ambapp_dev *dev;

	const struct ambapp_dev *mux;


	mux = NULL;

	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER ||
		    devs[i].device != AMBAPP_GAISLER_DDRSDMUX ||
		    devs[i].type != AMBAPP_VISIT_AHBSLAVE)
			continue;

		mux = &devs[i];
		break;
	}

	if (!mux || n >= max)
		return n;

	dev = &devs[n];

	memset(dev, 0, sizeof(*dev));

	dev->vendor = AMBAPP_VENDOR_GAISLER;
	dev->device = AMBAPP_GAISLER_SDCTRL64;
	dev->type   = INFO_SYS_SYNTH_TYPE;
	dev->base   = mux->base;

	for (i = 0; i < AMBA_AHB_NBARS; i++)
		dev->bar[i] = mux->bar[i];

	return n + 1;
}


static const struct ambapp_device_info *info_sys_device(uint8_t vendor, uint16_t device)
{
	const struct ambapp_device_info *adev;


	adev = &info_sys_devices[0];

	if (vendor != AMBAPP_VENDOR_GAISLER)
		return NULL;

	while (adev->name) {
		if (adev->device == device)
			return adev;

		adev++;
	}

	return NULL;
}


/* stable sort of the collected records into the render order: the
 * record type groups (AHB masters, then AHB slaves, then APB slaves) and
 * within each group the bus ordinal, preserving the scan order inside a
 * bus
 */

static void info_sys_sort(struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;
	uint32_t j;

	struct ambapp_dev tmp;


	for (i = 1; i < n; i++) {
		tmp = devs[i];

		for (j = i; j > 0 && (devs[j - 1].type << 8 | devs[j - 1].bus) >
		     (tmp.type << 8 | tmp.bus); j--)
			devs[j] = devs[j - 1];

		devs[j] = tmp;
	}
}


/* GR740 DSU APB SpaceWire: a GRSPW2 core whose APB bank sits at the DSU
 * APB base is named spwdsu and does not consume a grspw number
 */

static bool info_sys_dsu_spw(const struct ambapp_dev *devs, uint32_t n, uint32_t i)
{
	uint32_t j;


	if (devs[i].vendor != AMBAPP_VENDOR_GAISLER || devs[i].device != AMBAPP_GAISLER_SPW2)
		return false;

	for (j = 0; j < n; j++) {
		if (devs[j].type != AMBAPP_VISIT_APBSLAVE)
			continue;

		if (devs[j].vendor == devs[i].vendor && devs[j].device == devs[i].device &&
		    devs[j].base == INFO_SYS_GR740_SPW_APB)
			return true;
	}

	return false;
}


/* instance number of the record: the count of already printed records
 * that share its name prefix
 */

static uint32_t info_sys_number(const struct ambapp_dev *devs, uint32_t n,
				const uint8_t *rend, uint32_t i,
				const struct ambapp_device_info *adev)
{
	uint32_t j;
	uint32_t num;


	num = 0;

	for (j = 0; j < n; j++) {
		const struct ambapp_device_info *o;


		if (!rend[j] || j == i)
			continue;

		if (info_sys_dsu_spw(devs, n, j))
			continue;

		o = info_sys_device(devs[j].vendor, devs[j].device);
		if (o && o->prefix && !strcmp(o->prefix, adev->prefix))
			num++;
	}

	return num;
}


/* instance name of the record: prefix followed by its instance number,
 * or the 'adevN' fallback for prefix-less devices, with N being the
 * printed position of the record
 */

static void info_sys_make_name(const struct ambapp_dev *devs, uint32_t n,
			       const uint8_t *rend, uint32_t rendered, uint32_t i,
			       const struct ambapp_device_info *adev,
			       uint32_t *num, char *buf, size_t size)
{
	if (info_sys_dsu_spw(devs, n, i)) {
		(*num) = 0;
		snprintf(buf, size, "spwdsu%u", (*num));
	} else if (adev && adev->prefix) {
		(*num) = info_sys_number(devs, n, rend, i, adev);
		snprintf(buf, size, "%s%u", adev->prefix, (*num));
	} else {
		(*num) = rendered;
		snprintf(buf, size, "adev%u", rendered);
	}
}


/* size of a decoded bank: the mask stored by ambapp_scan() is the two's
 * complement of the bank size, so the size is the mask plus one for every
 * bank type; a zero mask identifies an absent bank
 */

static uint32_t info_sys_bank_size(const struct ambapp_bank *bar)
{
	if (!bar->mask)
		return 0;

	return bar->mask + 1;
}


/* first unused APB record of the same device, or n when none exists */

static uint32_t info_sys_merge(const struct ambapp_dev *devs, uint32_t n, const uint8_t *used, uint32_t i)
{
	uint32_t j;


	for (j = 0; j < n; j++) {
		if (!used[j] && devs[j].type == AMBAPP_VISIT_APBSLAVE &&
		    devs[j].vendor == devs[i].vendor && devs[j].device == devs[i].device)
			return j;
	}

	return n;
}


/* first unused AHB slave record of the same device, or n when none exists */

static uint32_t info_sys_ahb_merge(const struct ambapp_dev *devs, uint32_t n, const uint8_t *used, uint32_t i)
{
	uint32_t j;


	for (j = 0; j < n; j++) {
		if (!used[j] && devs[j].type == AMBAPP_VISIT_AHBSLAVE &&
		    devs[j].vendor == devs[i].vendor && devs[j].device == devs[i].device)
			return j;
	}

	return n;
}


static void info_sys_print_header(const struct ambapp_dev *dev, const char *name)
{
	const char *vendor;
	const char *devname;


	devname = info_sys_device_name(dev->vendor, dev->device);
	vendor  = info_sys_vendor(dev->vendor);

	printf("  %-11s%-14s  %s    \n", name, vendor, devname);
}


static bool info_sys_print_bank(const struct ambapp_bank *bar)
{
	uint32_t size;


	size = info_sys_bank_size(bar);
	if (!size)
		return false;

	printf("             AHB: %08x - %08x\n", bar->start, bar->start + size);

	return true;
}


static void info_sys_print_apb(const struct ambapp_dev *apb)
{
	printf("             APB: %08x - %08x\n", apb->base, apb->base + apb->mask + 1);
}


static void info_sys_print_irq(uint32_t irq)
{
	if (irq)
		printf("             IRQ: %u\n", irq);
}


/* interrupt line of the record: the master id, else the matching AHB
 * slave id, else the record's own id, else the merged APB id
 */

static uint32_t info_sys_irq(const struct ambapp_dev *devs, uint32_t n,
			     uint32_t i, uint32_t mst, uint32_t slv, uint32_t merge)
{
	if (mst < n && devs[mst].irq)
		return devs[mst].irq;

	if (slv < n && devs[slv].irq)
		return devs[slv].irq;

	if (devs[i].irq)
		return devs[i].irq;

	if (merge < n && devs[merge].irq)
		return devs[merge].irq;

	return 0;
}


static const struct ambapp_dev *info_sys_clkgate(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;


	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_CLKGATE)
			return &devs[i];
	}

	return NULL;
}


static const struct info_sys_gate *info_sys_gate(uint8_t vendor, uint16_t device)
{
	const struct info_sys_gate *gate;


	gate = &info_sys_gates[0];

	if (vendor != AMBAPP_VENDOR_GAISLER)
		return NULL;

	while (gate->core) {
		if (gate->device == device)
			return gate;

		gate++;
	}

	return NULL;
}


static bool info_sys_gate_enabled(const struct ambapp_dev *unit, const struct info_sys_gate *gate,
				  uint32_t instance)
{
	if (!unit)
		return true;

	if (gate->mode == INFO_SYS_GATE_INSTANCE)
		return clkgate_core_enabled_at(unit, gate->core, instance);

	if (gate->mode == INFO_SYS_GATE_FIRST_ONLY && instance)
		return true;

	return clkgate_core_enabled_at(unit, gate->core, 0);
}


static uint32_t info_sys_first_bank(const struct ambapp_dev *devs, uint32_t n,
				    const struct info_sys_entry *entry)
{
	uint32_t k;

	const struct ambapp_dev *dev;


	dev = &devs[entry->i];

	for (k = 0; k < AMBA_AHB_NBARS; k++) {
		if (info_sys_bank_size(&dev->bar[k]))
			return dev->bar[k].start;
	}

	if (entry->slv < n) {
		for (k = 0; k < AMBA_AHB_NBARS; k++) {
			if (info_sys_bank_size(&devs[entry->slv].bar[k]))
				return devs[entry->slv].bar[k].start;
		}
	}

	return 0;
}


static void info_sys_print_memory(const struct ambapp_dev *devs, uint32_t n,
				  const struct info_sys_entry *entry)
{
	uint32_t i;
	uint32_t mb;
	uint32_t nb;
	uint32_t cas;
	uint32_t freq;
	uint32_t count;
	uint32_t mcfg1;
	uint32_t mcfg2;
	uint32_t mcfg3;
	uint32_t reload;
	uint32_t sram_size;
	uint32_t sram_start;
	uint32_t sdram_start;

	const struct ambapp_dev *dev;

	struct target_ram_bank banks[4];


	dev = &devs[entry->i];
	if (dev->vendor != AMBAPP_VENDOR_GAISLER || dev->device != AMBAPP_GAISLER_FTMCTRL)
		return;

	mcfg1 = target_mcfg_get_reset_value(0);
	printf("             %u-bit prom @ 0x%08x\n",
	       8u << ((mcfg1 >> INFO_SYS_MCFG1_PROM_WIDTH_SHIFT) & 3),
	       info_sys_first_bank(devs, n, entry));

	if (target_get_connected_cpu_type() != GR712RC)
		return;

	mcfg2 = target_mcfg_get_reset_value(1);
	mcfg3 = target_mcfg_get_reset_value(2);

	sdram_start = 0;
	sram_start  = 0;
	sram_size   = 0;

	nb = target_get_ram_banks(banks, 4);
	for (i = 0; i < nb; i++) {
		if (banks[i].kind == RAM_BANK_SRAM) {
			sram_start = banks[i].start;
			sram_size  = banks[i].size;
		}

		if (banks[i].kind == RAM_BANK_SDRAM)
			sdram_start = banks[i].start;
	}

	if (sram_size) {
		printf("             %u-bit static ram: 1 * %u kbyte " "@ 0x%08x\n",
		       target_get_sram_width(), sram_size >> 10, sram_start);
	}

	mb = target_get_sdram_bank_size(&count);
	if (mb) {
		printf("             %u-bit sdram: %u * %u Mbyte @ 0x%08x\n",
		       INFO_SYS_GR712RC_SDRAM_WIDTH, count, mb, sdram_start);

		reload = (mcfg3 >> INFO_SYS_MCFG3_REFRESH_SHIFT) & INFO_SYS_MCFG3_REFRESH_MASK;
		freq = target_get_clock_frequency() / 1000000;
		cas = 2;

		if (mcfg2 & INFO_SYS_MCFG2_SDRAM_TCAS)
			cas += 1;
		else
			cas += 0;

		printf("             col %u, cas %u, ref ",
		       8 + ((mcfg2 >> INFO_SYS_MCFG2_SDRAM_COLSZ_SHIFT) & 3), cas);

		if (freq)
			printf("%3.1f us\n", (double)(reload + 1) / (double)freq);
		else
			printf("inf us\n");
	}
}


static uint32_t info_sys_cpu_count(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;
	uint32_t cpus;


	cpus = 0;

	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_LEON3 ||
		    devs[i].device == AMBAPP_GAISLER_LEON3FT ||
		    devs[i].device == AMBAPP_GAISLER_LEON4)
			cpus++;
	}

	return cpus;
}


static int info_sys_cpu_break(char *line, int len)
{
	if (len <= INFO_SYS_CPU_LINE_BREAK)
		return len;

	printf("             %s\n", line);

	return snprintf(line, INFO_SYS_CPU_LINE_SIZE, INFO_SYS_CPU_LINE_PREFIX);
}


static void info_sys_print_icache(uint32_t cfg, uint32_t repl)
{
	if (!cfg) {
		printf("                    icache not implemented\n");
		return;
	}

	printf("                    icache %u * %u kB, %u B/line%s\n", ((cfg >> 24) & 7) + 1,
	       1u << ((cfg >> 20) & 0xf), 4u << ((cfg >> 16) & 7), info_sys_replacement[repl]);
}


static void info_sys_print_dcache(uint32_t cfg, uint32_t ccr, uint32_t repl)
{
	const char *snoop;


	snoop = "";

	if (ccr & (1u << 17))
		snoop = ", snoop tags";

	if (!cfg) {
		printf("                    dcache not implemented\n");
		return;
	}

	printf("                    dcache %u * %u kB, %u B/line%s%s\n", ((cfg >> 24) & 7) + 1,
	       1u << ((cfg >> 20) & 0xf), 4u << ((cfg >> 16) & 7), info_sys_replacement[repl],
	       snoop);
}


static void info_sys_print_cpu(uint32_t cpu, uint32_t sp)
{
	int len;

	uint32_t ccr;
	uint32_t fpu;
	uint32_t dcfg;
	uint32_t icfg;
	uint32_t asr17;

	char line[INFO_SYS_CPU_LINE_SIZE];


	dsu_set_asi_reg(cpu, INFO_SYS_CACHE_ASI);

	ccr   = dsu_asi_read(cpu, INFO_SYS_CACHE_CTRL);
	icfg  = dsu_asi_read(cpu, INFO_SYS_ICACHE_CFG);
	dcfg  = dsu_asi_read(cpu, INFO_SYS_DCACHE_CFG);
	asr17 = dsu_get_reg_asr17(cpu);

	len = snprintf(line, sizeof(line), "CPU%u:  win %u", cpu, (asr17 & 0x1f) + 1);

	if ((asr17 >> 5) & 7) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", nwp %u", (asr17 >> 5) & 7);
	}

	if (dsu_get_instr_trace_buf_lines()) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", itrace %u",
				dsu_get_instr_trace_buf_lines());
	}

	if (asr17 & (1u << 8)) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", V8 mul/div");
	}

	if (dcfg & (1u << 3)) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", srmmu");
	}

	if ((asr17 >> 23) & 3) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", REX");
	}

	len = info_sys_cpu_break(line, len);
	len += snprintf(line + len, sizeof(line) - len, ", lddel %u", ((asr17 >> 12) & 1) + 1);

	fpu = (asr17 >> 10) & 3;
	if (fpu) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, "%s", info_sys_fpu[fpu]);
	}

	if ((ccr >> 19) & 3) {
		len = info_sys_cpu_break(line, len);
		len += snprintf(line + len, sizeof(line) - len, ", FT");
	}

	printf("             %s\n", line);

	printf("                    stack pointer 0x%08x\n", sp);

	info_sys_print_icache(icfg, 3);
	info_sys_print_dcache(dcfg, ccr, 3);
}


static void info_sys_print_dsu(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;
	uint32_t sp;
	uint32_t psr;
	uint32_t cpus;
	uint32_t ctrl;


	ctrl = dsu_get_ahb_trace_ctrl(0);
	printf("             AHB trace: %u lines, %u-bit bus\n",
	       DSU_AHB_TRCE_BUF_LINES, 32u << ((ctrl >> 3) & 3));

	psr = dsu_get_reg_psr(0);
	sp = dsu_get_reg_sp(0, psr & (NWINDOWS - 1));

	cpus = info_sys_cpu_count(devs, n);

	for (i = 0; i < cpus; i++)
		info_sys_print_cpu(i, sp);
}


static void info_sys_print_memscrub(const struct ambapp_dev *devs, uint32_t n,
				    const struct info_sys_entry *entry)
{
	uint32_t base;
	uint32_t orig;
	uint32_t burst;


	base = info_sys_first_bank(devs, n, entry);

	if (target_get_no_init()) {
		burst = 0;
	} else {
		orig = ioread32(base + INFO_SYS_MEMSCRUB_RANGE);
		iowrite32(base + INFO_SYS_MEMSCRUB_RANGE, 0);
		burst = ioread32(base + INFO_SYS_MEMSCRUB_RANGE) + 1;
		iowrite32(base + INFO_SYS_MEMSCRUB_RANGE, orig);
	}

	printf("             burst length: %u bytes\n", burst);
}


static void info_sys_print_l2cache(const struct ambapp_dev *devs, uint32_t n,
				   const struct info_sys_entry *entry)
{
	uint32_t base;
	uint32_t orig;
	uint32_t size;
	uint32_t ways;
	uint32_t split;
	uint32_t status;

	const char *ft;
	const char *ahb_split;


	if (entry->slv < n)
		base = devs[entry->slv].base;
	else
		base = info_sys_first_bank(devs, n, entry);

	status = ioread32(base + INFO_SYS_L2C_STATUS);

	ways = (status & 3) + 1;
	size = (status >> 2) & 0x7ff;

	orig = ioread32(base + INFO_SYS_L2C_SPLIT);
	iowrite32(base + INFO_SYS_L2C_SPLIT, orig ^ 2);
	split = ioread32(base + INFO_SYS_L2C_SPLIT);
	iowrite32(base + INFO_SYS_L2C_SPLIT, orig);
	split = ((orig ^ split) >> 1) & 1;

	ft = "";
	ahb_split = "";

	if ((status >> 22) & 1)
		ft = ", FT";

	if (split)
		ahb_split = ", AHB SPLIT support";

	printf("             L2C: %u-ways, cachesize: %u kB, mtrr: %u%s%s\n",
	       ways, ways * size, (status >> 16) & 0x3f, ft, ahb_split);
}


static void info_sys_print_ahbtrace(const struct ambapp_dev *devs, uint32_t n,
				    const struct info_sys_entry *entry)
{
	uint32_t base;
	uint32_t orig;
	uint32_t index;


	base = info_sys_first_bank(devs, n, entry);

	if (target_get_no_init()) {
		printf("             Trace buffer size: %u lines\n", INFO_SYS_AHBTRACE_NI_LINES);
		return;
	}

	orig = ioread32(base + INFO_SYS_AHBTRACE_INDEX);
	iowrite32(base + INFO_SYS_AHBTRACE_INDEX, 0xffffffff);
	index = ioread32(base + INFO_SYS_AHBTRACE_INDEX);
	iowrite32(base + INFO_SYS_AHBTRACE_INDEX, orig);

	printf("             Trace buffer size: %u lines\n", (index >> 4) + 1);
}


static void info_sys_print_ddrsdmux(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;
	uint32_t num;


	num = 0;

	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER ||
		    devs[i].type != INFO_SYS_SYNTH_TYPE ||
		    devs[i].device != AMBAPP_GAISLER_SDCTRL64)
			continue;

		printf("             Backend: sdctrl%u\n", num);
		return;
	}
}


static void info_sys_print_spwrtr(const struct ambapp_dev *devs, uint32_t n,
				  const struct info_sys_entry *entry)
{
	uint32_t cfg;
	uint32_t base;


	base = info_sys_apb_base(devs, n, entry);
	cfg = ioread32(base + INFO_SYS_SPWRTR_CFG);

	printf("             Instance id: %u\n", ioread32(base + INFO_SYS_SPWRTR_VER) & 0xff);
	printf("             SpW ports: %2u  AMBA ports: %2u  " "FIFO ports: %2u\n",
	       (cfg >> 27) & 0x1f, (cfg >> 22) & 0x1f, (cfg >> 17) & 0x1f);
}


static void info_sys_print_l4stat(const struct ambapp_dev *devs, uint32_t n,
				  const struct info_sys_entry *entry)
{
	uint32_t base;
	uint32_t ctrl;


	base = info_sys_apb_base(devs, n, entry);
	ctrl = ioread32(base + INFO_SYS_L4STAT_CAP);

	printf("             cpus: %u, counters: %u, i/f index: %u\n",
	       ((ctrl >> 28) & 0xf) + 1, ((ctrl >> 23) & 0x1f) + 1, devs[entry->i].bus);
}


static void info_sys_print_greth(const struct ambapp_dev *devs, uint32_t n,
				 const struct info_sys_entry *entry)
{
	uint32_t ip;
	uint32_t base;
	uint32_t ctrl;


	base = info_sys_apb_base(devs, n, entry);
	ctrl = ioread32(base);
	if (ctrl & INFO_SYS_GRETH_GA)
		printf("             1000 Mbit capable\n");

	if (ctrl & INFO_SYS_GRETH_EA) {
		ip = ioread32(base + INFO_SYS_GRETH_EDCL_IP);
		printf("             edcl ip %u.%u.%u.%u, buffer %u kbyte\n",
		       (ip >> 24) & 0xff, (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff,
		       1u << ((ctrl >> 28) & 7));
	}
}


static uint32_t info_sys_field_width(uint32_t value)
{
	uint32_t width;


	value >>= 1;
	if (!value)
		return 1;

	width = 0;

	while (value) {
		value >>= 1;
		width++;
	}

	return width + 1;
}


static void info_sys_print_timer(const struct ambapp_dev *devs, uint32_t n,
				 const struct info_sys_entry *entry)
{
	uint32_t cfg;
	uint32_t div;
	uint32_t base;
	uint32_t freq;
	uint32_t value;
	uint32_t reload;
	uint32_t scaler;
	uint32_t timers;


	base = info_sys_apb_base(devs, n, entry);
	cfg = ioread32(base + INFO_SYS_TIMER_CONFIG);

	freq = target_get_clock_frequency();
	if (freq)
		div = (freq + 500000) / 1000000;
	else
		div = 1;

	if (target_get_no_init()) {
		scaler = 0;
		timers = 0;
	} else {
		reload = ioread32(base + INFO_SYS_TIMER_SCALER);
		iowrite32(base + INFO_SYS_TIMER_SCALER, 0xffffffff);
		value = ioread32(base + INFO_SYS_TIMER_SCALER);
		iowrite32(base + INFO_SYS_TIMER_SCALER, reload);
		scaler = info_sys_field_width(value);

		reload = ioread32(base + INFO_SYS_TIMER_RELOAD);
		iowrite32(base + INFO_SYS_TIMER_RELOAD, 0xffffffff);
		value = ioread32(base + INFO_SYS_TIMER_RELOAD);
		iowrite32(base + INFO_SYS_TIMER_RELOAD, reload);
		timers = info_sys_field_width(value);
	}

	printf("             %u-bit scaler, %u * %u-bit timers, divisor %u\n",
	       scaler, cfg & 7, timers, div);
}


static void info_sys_print_ahbram(const struct ambapp_dev *devs, uint32_t n,
				  const struct info_sys_entry *entry)
{
	char unit;

	uint32_t i;
	uint32_t bits;
	uint32_t size;
	uint32_t count;
	uint32_t group;
	uint32_t shift;

	struct target_ram_bank banks[4];


	size = 0;

	if (!target_get_no_init()) {
		count = target_get_ram_banks(banks, 4);

		for (i = 0; i < count; i++) {
			if (banks[i].kind == RAM_BANK_AHB_SRAM)
				size = banks[i].size;
		}
	}

	if (!size)
		size = 1u << devs[entry->i].ver;

	bits = size >> 1;
	if (!bits) {
		shift = 0;
		unit  = 'G';
	} else {
		group = 0;

		while (bits) {
			bits >>= 1;
			group++;
		}

		group = (group / 10) * 10;
		shift = group;

		if (group == 10)
			unit = 'k';
		else if (group == 20)
			unit = 'M';
		else
			unit = 'G';
	}

	printf("             32-bit SRAM: %u %cB @ 0x%08x\n",
	       size >> shift, unit, devs[entry->i].base);
}


static void info_sys_print_sdctrl(const struct ambapp_dev *devs, uint32_t n,
				  const struct info_sys_entry *entry)
{
	uint32_t bsz;
	uint32_t cas;
	uint32_t sd1;
	uint32_t base;
	uint32_t freq;
	uint32_t count;
	uint32_t width;
	uint32_t per_cs;
	uint32_t reload;


	base = info_sys_first_bank(devs, n, entry);
	sd1 = target_get_sdram_config();
	count = target_get_sdram_cs_count();
	if (!count) {
		printf("             No sdram found\n");
		return;
	}

	bsz = (sd1 & INFO_SYS_SDCFG1_BSZ_MASK) >> INFO_SYS_SDCFG1_BSZ_SHIFT;

	if (sd1 & INFO_SYS_SDCFG1_64BIT) {
		per_cs = 8u << bsz;
		width  = 64;
	} else {
		per_cs = 4u << bsz;
		width  = 32;
	}

	reload = sd1 & INFO_SYS_SDCFG1_REFRESH_MASK;
	freq = target_get_clock_frequency();
	cas = 2;

	if (sd1 & INFO_SYS_SDCFG1_TCAS)
		cas += 1;
	else
		cas += 0;

	printf("             %u-bit sdram: %u * %u Mbyte @ 0x%08x, \n", width, count, per_cs, base);
	printf("             col %u, cas %u, ref ", 8 + ((sd1 >> INFO_SYS_SDCFG1_COL_SHIFT) & 3),
	       cas);

	if (freq)
		printf("%3.1f us\n", (double)reload * 1000000.0 / (double)freq);
	else
		printf("inf us\n");
}


static void info_sys_print_iommu(const struct ambapp_dev *devs, uint32_t n,
				 const struct info_sys_entry *entry)
{
	uint32_t base;
	uint32_t cap0;
	uint32_t cap1;
	uint32_t cap2;
	uint32_t caddr;
	uint32_t cmask;
	uint32_t csize;


	base = info_sys_first_bank(devs, n, entry);
	cap0 = ioread32(base);
	cap1 = ioread32(base + 0x04);
	cap2 = ioread32(base + 0x08);

	caddr = cap1 & 0xfff00000;
	cmask = (cap1 >> 16) & 0xf;
	csize = (cap1 >> 5) & 7;

	printf("             Device index: %u\n", entry->num);

	if (cap0 & INFO_SYS_IOMMU_A) {
		if (cap0 & INFO_SYS_IOMMU_I)
			printf("             Protection modes: APV " "and IOMMU\n");
		else
			printf("             Protection mode: Access " "Protection Vector\n");
	} else {
		if (cap0 & INFO_SYS_IOMMU_I)
			printf("             Protection mode: IOMMU\n");
		else
			printf("             Protection Mode: Only " "group assignments\n");
	}

	printf("             msts: %u, grps: %u, accsz: %u bits\n",
	       (cap0 & 0xf) + 1, ((cap0 >> 4) & 0xf) + 1, 1u << (csize + 5));

	if (cap0 & INFO_SYS_IOMMU_AC) {
		printf("             APV cache lines: %u, " "line size: %u bytes\n",
		       1u << (cap1 & 0x1f), 1u << (csize + 2));
		printf("             cached area: 0x%08x - 0x%08x\n", caddr,
		       caddr + ~(0xffffffffu >> cmask));
	}

	if (cap0 & INFO_SYS_IOMMU_IT) {
		printf("             IOMMU TLB entries: %u, " "entry size: %u bytes\n",
		       1u << (cap2 & 0x1f), 1u << (((cap2 >> 5) & 7) + 2));
		printf("             translation mask: 0x%08x\n", cap2 & 0xff000000);
	}

	if (cap0 & INFO_SYS_IOMMU_MB)
		printf("             Core has multi-bus support\n");

	if ((cap0 >> 20) & 0xf)
		printf("             Core has %u ASMP register blocks\n", (cap0 >> 20) & 0xf);
}


static void info_sys_print_details(const struct ambapp_dev *devs, uint32_t n,
				   const struct info_sys_entry *entry)
{
	uint32_t po;
	uint32_t base;
	uint32_t baud;
	uint32_t ctrl;
	uint32_t freq;
	uint32_t probe;
	uint32_t scaler;

	bool fifo;

	const char *mode;

	const struct ambapp_dev *dev;


	dev = &devs[entry->i];

	if (info_sys_entry_disabled(devs, n, entry)) {
		printf("             Device is clockgated\n");
		return;
	}

	info_sys_print_memory(devs, n, entry);

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_LEON3DSU ||
		    dev->device == AMBAPP_GAISLER_LEON4DSU || dev->device == AMBAPP_GAISLER_DSUCTRL)
			info_sys_print_dsu(devs, n);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_SPW2 || dev->device == AMBAPP_GAISLER_SPW2_DMA) {
			base = info_sys_apb_base(devs, n, entry);
			ctrl = ioread32(base);
			po = (ctrl >> 26) & 1;
			printf("             Number of ports: %u\n", po + 1);
		}
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_FTAHBRAM)
			info_sys_print_ahbram(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_IRQMP) {
			base = info_sys_apb_base(devs, n, entry);
			ctrl = ioread32(base + 0x10);
			printf("             EIRQ: %u\n", (ctrl >> 16) & 0xf);
		}
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_APBUART) {
			base = info_sys_apb_base(devs, n, entry);
			ctrl = ioread32(base + 0x08);
			scaler = ioread32(base + 0x0c) & 0xfff;

			freq = target_get_clock_frequency();
			if (freq)
				baud = freq / (8 * (scaler + 1));
			else
				baud = INFO_SYS_UART_DEFAULT_BAUD;

			fifo = dev->ver >= 2;
			if (!fifo) {
				if (ctrl & INFO_SYS_UART_CTRL_FA) {
					fifo = true;
				} else {
					iowrite32(base + 0x08, ctrl | INFO_SYS_UART_CTRL_FA);
					probe = ioread32(base + 0x08);
					iowrite32(base + 0x08, ctrl);
					fifo = (probe & INFO_SYS_UART_CTRL_FA) != 0;
				}
			}

			printf("             Baudrate %u\n", baud);

			if (fifo)
				mode = "FIFO debug mode available";
			else
				mode = "Loop-back mode available";

			printf("             %s\n", mode);
		}
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_SPICTRL) {
			base = info_sys_apb_base(devs, n, entry);
			ctrl = ioread32(base);
			if (!(ctrl & (1U << 16))) {
				printf("             FIFO depth: %u, " "no slave select lines\n",
				       (ctrl >> 8) & 0xff);
			}

			printf("             Maximum word length: 32 bits\n");
			printf("             Controller index: %u\n",
			       entry->num);
		}
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_CLKGATE) {
			printf("             Clocks were not enabled "
			       "during initialization\n");
		}
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_MEMSCRUB)
			info_sys_print_memscrub(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_L2CACHE)
			info_sys_print_l2cache(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_AHBTRACE)
			info_sys_print_ahbtrace(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_DDRSDMUX)
			info_sys_print_ddrsdmux(devs, n);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_SPWROUTER)
			info_sys_print_spwrtr(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_CANAHB || dev->device == AMBAPP_GAISLER_GRHCAN)
			printf("             cores: %u\n", dev->ver + 1);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_L4STAT)
			info_sys_print_l4stat(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_ETHMAC)
			info_sys_print_greth(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_GPTIMER || dev->device == AMBAPP_GAISLER_GRTIMER)
			info_sys_print_timer(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_GRIOMMU)
			info_sys_print_iommu(devs, n, entry);
	}

	if (dev->vendor == AMBAPP_VENDOR_GAISLER) {
		if (dev->device == AMBAPP_GAISLER_SDCTRL64)
			info_sys_print_sdctrl(devs, n, entry);
	}
}


/* merge group of an AHB record: the master id, the matching unused AHB
 * slave id and the unused APB record, marking the folded records used
 */

static void info_sys_group(const struct ambapp_dev *devs, uint32_t n,
			   uint8_t *used, uint32_t i, uint32_t *mst, uint32_t *slv, uint32_t *merge)
{
	(*mst) = n;
	(*slv) = n;

	if (devs[i].type == AMBAPP_VISIT_AHBMASTER) {
		(*mst) = i;
		(*slv) = info_sys_ahb_merge(devs, n, used, i);
		if ((*slv) < n)
			used[(*slv)] = 1;
	}

	if ((*slv) < n)
		(*merge) = info_sys_merge(devs, n, used, (*slv));
	else
		(*merge) = info_sys_merge(devs, n, used, i);

	if ((*merge) < n)
		used[(*merge)] = 1;
}


static void info_sys_print_usr(const struct ambapp_dev *dev)
{
	uint32_t k;


	if (dev->type != AMBAPP_VISIT_AHBSLAVE)
		return;

	for (k = 0; k < AMBA_AHB_NUSER; k++) {
		if (dev->user[k])
			printf("             USR: %08x\n", dev->user[k]);
	}
}


static void info_sys_print_entry(const struct ambapp_dev *devs, uint32_t n,
				 const struct info_sys_entry *entry, bool list)
{
	uint32_t k;

	const struct ambapp_dev *dev;


	dev = &devs[entry->i];

	info_sys_print_header(dev, entry->name);

	if (dev->type == AMBAPP_VISIT_AHBMASTER)
		printf("             AHB Master %u\n", dev->index);

	if (dev->type != AMBAPP_VISIT_APBSLAVE) {
		for (k = 0; k < AMBA_AHB_NBARS; k++)
			info_sys_print_bank(&dev->bar[k]);
	}

	if (entry->slv < n) {
		for (k = 0; k < AMBA_AHB_NBARS; k++)
			info_sys_print_bank(&devs[entry->slv].bar[k]);

		info_sys_print_usr(&devs[entry->slv]);
	} else {
		info_sys_print_usr(dev);
	}

	if (entry->apb < n)
		info_sys_print_apb(&devs[entry->apb]);

	info_sys_print_irq(info_sys_irq(devs, n, entry->i, entry->mst, entry->slv, entry->merge));

	if (!list)
		info_sys_print_details(devs, n, entry);
}


const char *info_sys_vendor(uint8_t vendor)
{
	const char *name;


	if (vendor == AMBAPP_VENDOR_GAISLER)
		return "Frontgrade Gaisler";

	name = ambapp_vendor_str(vendor);
	if (name)
		return name;

	return "UNKNOWN";
}


uint32_t info_sys_apb_base(const struct ambapp_dev *devs, uint32_t n, const struct info_sys_entry *entry)
{
	if (entry->apb < n)
		return devs[entry->apb].base;

	return devs[entry->i].base;
}


/* build the printed entries in report order: one entry per AHB master,
 * then the AHB slaves not folded into a master, then the APB slaves not
 * folded into an AHB record
 */

uint32_t info_sys_build(const struct ambapp_dev *devs, uint32_t n, struct info_sys_entry *entries)
{
	uint32_t e;
	uint32_t i;
	uint32_t rendered;

	uint8_t rend[AMBAPP_IDENT_MAX];
	uint8_t used[AMBAPP_IDENT_MAX];


	for (i = 0; i < n; i++) {
		rend[i] = 0;
		used[i] = 0;
	}

	rendered = 0;
	e = 0;

	/* AHB masters */
	for (i = 0; i < n; i++) {
		const struct ambapp_device_info *adev;

		struct info_sys_entry *entry;


		if (devs[i].type != AMBAPP_VISIT_AHBMASTER)
			continue;

		adev = info_sys_device(devs[i].vendor, devs[i].device);
		entry = &entries[e];

		entry->i = i;
		info_sys_group(devs, n, used, i, &entry->mst, &entry->slv, &entry->merge);
		entry->apb = entry->merge;
		info_sys_make_name(devs, n, rend, rendered, i, adev, &entry->num, entry->name,
				   sizeof(entry->name));

		rend[i] = 1;
		rendered++;
		e++;
	}

	/* AHB slaves not folded into a master record */
	for (i = 0; i < n; i++) {
		const struct ambapp_device_info *adev;

		struct info_sys_entry *entry;


		if (devs[i].type != AMBAPP_VISIT_AHBSLAVE || used[i])
			continue;

		adev = info_sys_device(devs[i].vendor, devs[i].device);
		entry = &entries[e];

		entry->i = i;
		info_sys_group(devs, n, used, i, &entry->mst, &entry->slv, &entry->merge);
		entry->apb = entry->merge;
		info_sys_make_name(devs, n, rend, rendered, i, adev, &entry->num, entry->name,
				   sizeof(entry->name));

		rend[i] = 1;
		rendered++;
		e++;
	}

	/* remaining APB slaves */
	for (i = 0; i < n; i++) {
		const struct ambapp_device_info *adev;

		struct info_sys_entry *entry;


		if (devs[i].type != AMBAPP_VISIT_APBSLAVE || used[i])
			continue;

		adev = info_sys_device(devs[i].vendor, devs[i].device);
		entry = &entries[e];

		entry->i     = i;
		entry->mst   = n;
		entry->slv   = n;
		entry->merge = n;
		entry->apb   = i;
		info_sys_make_name(devs, n, rend, rendered, i, adev, &entry->num, entry->name,
				   sizeof(entry->name));

		rend[i] = 1;
		rendered++;
		e++;
	}

	/* synthesized records */
	for (i = 0; i < n; i++) {
		const struct ambapp_device_info *adev;

		struct info_sys_entry *entry;


		if (devs[i].type != INFO_SYS_SYNTH_TYPE)
			continue;

		adev = info_sys_device(devs[i].vendor, devs[i].device);
		entry = &entries[e];

		entry->i     = i;
		entry->mst   = n;
		entry->slv   = n;
		entry->merge = n;
		entry->apb   = n;
		info_sys_make_name(devs, n, rend, rendered, i, adev, &entry->num, entry->name,
				   sizeof(entry->name));

		rend[i] = 1;
		rendered++;
		e++;
	}

	return e;
}


/**
 * @brief report whether the clock gate of a printed entry is closed
 * @param devs the collected plug and play records
 * @param n number of collected records
 * @param entry the printed entry
 * @return true when the entry is followed by Device is clockgated
 */

bool info_sys_entry_disabled(const struct ambapp_dev *devs, uint32_t n, const struct info_sys_entry *entry)
{
	const struct ambapp_dev *dev;
	const struct ambapp_dev *unit;

	const struct info_sys_gate *gate;


	dev = &devs[entry->i];
	gate = info_sys_gate(dev->vendor, dev->device);
	if (!gate)
		return false;

	unit = info_sys_clkgate(devs, n);

	return !info_sys_gate_enabled(unit, gate, entry->num);
}


/**
 * @brief return the long device name printed for a plug and play record
 * @param vendor vendor identification
 * @param device device identification
 * @return the report name, the identification string fallback or UNKNOWN
 */

const char *info_sys_device_name(uint8_t vendor, uint16_t device)
{
	const char *name;

	const struct ambapp_device_info *adev;


	adev = info_sys_device(vendor, device);
	if (adev)
		return adev->name;

	name = ambapp_id_str(vendor, device);
	if (!name)
		name = "UNKNOWN";

	return name;
}


/**
 * @brief collect the plug and play devices in info sys render order
 * @param devs array receiving the records
 * @param max number of entries that fit into devs
 * @return the number of records collected
 *
 * The collected records are sorted into the order the per-device report
 * prints them: the record type groups (AHB masters, then AHB slaves,
 * then APB slaves) and within each group the bus ordinal, preserving
 * the scan order inside a bus.
 */

uint32_t info_sys_collect(struct ambapp_dev *devs, uint32_t max)
{
	uint32_t n;


	n = info_sys_scan(devs, max);

	if (target_get_connected_cpu_type() == GR740)
		n = info_sys_add_sdctrl(devs, n, max);

	info_sys_sort(devs, n);

	return n;
}


/**
 * @brief return the plug and play root the device scan is started from
 * @return the root address of the bus hierarchy
 *
 * The GR740 scan is rooted at the debug link bus AMBA I/O area so that
 * the buses are visited debug bus first; every other target starts at
 * the ordinary plug and play area.
 */

uint32_t info_sys_scan_root(void)
{
	if (target_get_connected_cpu_type() == GR740)
		return INFO_SYS_GR740_DBUS;

	return AHB_PNP & ~AMBA_CONF_AREA;
}


/**
 * @brief print the one-line kernel-style enumeration of the PnP devices
 */

void ambapp_list(void)
{
	uint32_t i;
	uint32_t n;

	const char *name;
	const char *vendor;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	n = info_sys_scan(devs, AMBAPP_IDENT_MAX);

	for (i = 0; i < n; i++) {
		vendor = ambapp_vendor_str(devs[i].vendor);
		name   = ambapp_id_str(devs[i].vendor, devs[i].device);

		if (!vendor)
			vendor = "UNKNOWN";

		if (!name)
			name = "UNKNOWN";

		printf("ambapp: %s %s base 0x%08x irq %u ver %u\n",
		       vendor, name, devs[i].base, devs[i].irq, devs[i].ver);
	}
}


/**
 * @brief print the per-device system device report
 * @param names instance names to print, or NULL for every device
 * @param count number of entries in names
 * @param list omit the per-device detail lines
 */

void info_sys(const char *const *names, uint32_t count, bool list)
{
	uint32_t e;
	uint32_t i;
	uint32_t k;
	uint32_t n;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];
	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);

	if (count == 0) {
		for (i = 0; i < e; i++)
			info_sys_print_entry(devs, n, &entries[i], list);

		return;
	}

	for (i = 0; i < count; i++) {
		for (k = 0; k < e; k++) {
			if (!strcmp(entries[k].name, names[i]))
				info_sys_print_entry(devs, n, &entries[k], list);
		}
	}
}
