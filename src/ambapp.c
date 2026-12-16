/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    ambapp.c
 *
 * @brief AMBA plug and play identification
 *
 * Reads out the AMBA plug and play (PnP) configuration areas that the GRLIB
 * cores expose on the AHB and APB buses of the GR712RC and GR740 SoCs and
 * identifies the installed components together with their decoded base
 * addresses, interrupt lines and core versions. The record layout and the
 * walk behaviour follow the GRLIB plug and play specification; the record
 * and bit-field references are listed in ambapp.h.
 *
 * The device I/O layer underneath (ioread32) is uviemon's target memory
 * access, which routes every read through the debug interface.
 *
 * @author Armin Luntzer (armin.luntzer@univie.ac.at)
 * @date   September, 2026
 */

#include <errno.h>
#include <stddef.h>

#include <ambapp.h>
#include <target.h>


/* BAR decode helpers of the plug and play specification
 * (a) GRLIB IP Library user's manual v2026.2, section 5.3.1, page 75,
 *     figure 7: ADDR bits 31:12, MASK bits 15:4, TYPE bits 3:0
 * (b) GRLIB IP Library user's manual v2026.2, section 5.3.3 (page 78) and
 *     section 5.5.3 (page 83): start address and mask reconstruction
 */
#define AMBAPP_PNP_START(bar) (((bar) & 0xfff00000) & (((bar) & 0xfff0) << 16))

#define AMBAPP_PNP_BAR_TYPE(bar) ((bar) & 0xf)

#define AMBAPP_PNP_BAR_MASK(bar) (((bar) >> 4) & 0xfff)

#define AMBAPP_PNP_APB_START(bar, apbbase) ((apbbase) | ((((bar) & 0xfff00000) >> 12) & \
					   (((bar) & 0xfff0) << 4)))

#define AMBAPP_PNP_APB_MASK(bar) (~(AMBAPP_PNP_BAR_MASK(bar) << 8) & AMBA_APB_BANK_MASK)

#define AMBAPP_PNP_AHBIO_ADDR(addr, ioarea) ((uint32_t)(ioarea) | ((addr) >> 12))

/* callback type of the PnP walkers; index is the table index of the record
 * on its bus (master or slave table index, or APB slave index in its bridge)
 * and bus is the ordinal of the bus that owns the record
 */

typedef int (*ambapp_cb_t)(void *info, uint32_t vendor, uint32_t device,
			   uint32_t type, uint32_t index, uint32_t bus,
			   void *arg);


struct ambapp_scan_arg {
	struct ambapp_dev *devs;	/*!< device array to fill */
	uint32_t max;			/*!< array capacity */
	uint32_t cnt;			/*!< records collected */
};

struct ambapp_vendor_name {
	uint8_t id;		/*!< vendor identification */
	const char *name;	/*!< vendor name */
};

struct ambapp_device_name {
	uint16_t id;		/*!< device identification */
	const char *name;	/*!< device name */
};

/* descent stack frame of the AHB slave walker */

struct ambapp_pending {
	uint32_t ioarea;	/*!< saved I/O area base */
	uint32_t addr;		/*!< saved table read address */
	size_t i;		/*!< saved table index */
	int depth;		/*!< saved bridge depth */
	uint8_t bus;		/*!< saved bus ordinal */
};

/* walk state of the AHB and APB bridge descent */

struct ambapp_walk {
	uint32_t ioarea;	/*!< current I/O area base */
	uint32_t vendor;	/*!< vendor filter */
	uint32_t device;	/*!< device filter */
	uint32_t flags;		/*!< AMBAPP_VISIT_* record types */
	int depth;		/*!< current bridge depth */

	ambapp_cb_t fn;		/*!< dispatch callback */
	void *fn_arg;		/*!< callback argument */

	uint32_t addr;		/*!< current table read address */
	uint32_t v;		/*!< current record vendor */
	uint32_t d;		/*!< current record device */
	size_t i;		/*!< current table index */
	size_t sp;		/*!< pending stack pointer */

	uint8_t bus;		/*!< ordinal of the current bus */
	uint8_t nbuses;		/*!< buses assigned so far */

	struct ambapp_ahb_entry entry;	/*!< current plug and play record */
	struct ambapp_pending pending[AMBAPP_MAX_DEPTH]; /*!< descent stack */
};

/* vendor name table, terminated by a NULL name */

static const struct ambapp_vendor_name ambapp_vendors[] = {
	{AMBAPP_VENDOR_RESERVED,	"RESERVED"},
	{AMBAPP_VENDOR_GAISLER,		"GAISLER"},
	{AMBAPP_VENDOR_PENDER,		"PENDER"},
	{AMBAPP_VENDOR_ESA,		"ESA"},
	{AMBAPP_VENDOR_ASTRIUM,		"ASTRIUM"},
	{AMBAPP_VENDOR_OPENCHIP,	"OPENCHIP"},
	{AMBAPP_VENDOR_OPENCORES,	"OPENCORES"},
	{AMBAPP_VENDOR_CONTRIB,		"CONTRIB"},
	{AMBAPP_VENDOR_DLR,		"DLR"},
	{AMBAPP_VENDOR_EONIC,		"EONIC"},
	{AMBAPP_VENDOR_TELECOMPT,	"TELECOMPT"},
	{AMBAPP_VENDOR_DTU,		"DTU"},
	{AMBAPP_VENDOR_BSC,		"BSC"},
	{AMBAPP_VENDOR_RADIONOR,	"RADIONOR"},
	{AMBAPP_VENDOR_GLEICHMANN,	"GLEICHMANN"},
	{AMBAPP_VENDOR_MENTA,		"MENTA"},
	{AMBAPP_VENDOR_SUN,		"SUN"},
	{AMBAPP_VENDOR_MOVIDIA,		"MOVIDIA"},
	{AMBAPP_VENDOR_L3T,		"L3T"},
	{AMBAPP_VENDOR_ORBITA,		"ORBITA"},
	{AMBAPP_VENDOR_SYNOPSYS,	"SYNOPSYS"},
	{AMBAPP_VENDOR_NASA,		"NASA"},
	{AMBAPP_VENDOR_NIIET,		"NIIET"},
	{AMBAPP_VENDOR_JHUAPL_SRI,	"JHUAPL_SRI"},
	{AMBAPP_VENDOR_JHUAPL_SEE,	"JHUAPL_SEE"},
	{AMBAPP_VENDOR_JHUAPL_SER,	"JHUAPL_SER"},
	{AMBAPP_VENDOR_JHUAPL_SES,	"JHUAPL_SES"},
	{AMBAPP_VENDOR_SEMIBLOCKS,	"SEMIBLOCKS"},
	{AMBAPP_VENDOR_S3,		"S3"},
	{AMBAPP_VENDOR_TAS,		"TAS"},
	{AMBAPP_VENDOR_RECORE,		"RECORE"},
	{AMBAPP_VENDOR_AAC,		"AAC"},
	{AMBAPP_VENDOR_UC_BERKELEY,	"UC_BERKELEY"},
	{AMBAPP_VENDOR_ACTEL,		"ACTEL"},
	{AMBAPP_VENDOR_APPLECORE,	"APPLECORE"},
	{AMBAPP_VENDOR_C3E,		"C3E"},
	{AMBAPP_VENDOR_CBKPAN,		"CBKPAN"},
	{AMBAPP_VENDOR_CAL,		"CAL"},
	{AMBAPP_VENDOR_CETON,		"CETON"},
	{AMBAPP_VENDOR_SSTL,		"SSTL"},
	{AMBAPP_VENDOR_EMBEDDIT,	"EMBEDDIT"},
	{AMBAPP_VENDOR_NASA_GSFC,	"NASA_GSFC"},
	{AMBAPP_VENDOR_AZST,		"AZST"},
	{0,				NULL}
};

/* Gaisler device name table, terminated by a NULL name */

static const struct ambapp_device_name ambapp_gaisler_devices[] = {
	{AMBAPP_GAISLER_LEON2DSU,	"LEON2DSU"},
	{AMBAPP_GAISLER_LEON3,		"LEON3"},
	{AMBAPP_GAISLER_LEON3DSU,	"LEON3DSU"},
	{AMBAPP_GAISLER_ETHAHB,		"ETHAHB"},
	{AMBAPP_GAISLER_APBMST,		"APBMST"},
	{AMBAPP_GAISLER_AHBUART,	"AHBUART"},
	{AMBAPP_GAISLER_SRCTRL,		"SRCTRL"},
	{AMBAPP_GAISLER_SDCTRL,		"SDCTRL"},
	{AMBAPP_GAISLER_SSRCTRL,	"SSRCTRL"},
	{AMBAPP_GAISLER_I2C2AHB,	"I2C2AHB"},
	{AMBAPP_GAISLER_APBUART,	"APBUART"},
	{AMBAPP_GAISLER_IRQMP,		"IRQMP"},
	{AMBAPP_GAISLER_AHBRAM,		"AHBRAM"},
	{AMBAPP_GAISLER_AHBDPRAM,	"AHBDPRAM"},
	{AMBAPP_GAISLER_GRIOMMU2,	"GRIOMMU2"},
	{AMBAPP_GAISLER_GPTIMER,	"GPTIMER"},
	{AMBAPP_GAISLER_PCITRG,		"PCITRG"},
	{AMBAPP_GAISLER_PCISBRG,	"PCISBRG"},
	{AMBAPP_GAISLER_PCIFBRG,	"PCIFBRG"},
	{AMBAPP_GAISLER_PCITRACE,	"PCITRACE"},
	{AMBAPP_GAISLER_DMACTRL,	"DMACTRL"},
	{AMBAPP_GAISLER_AHBTRACE,	"AHBTRACE"},
	{AMBAPP_GAISLER_DSUCTRL,	"DSUCTRL"},
	{AMBAPP_GAISLER_CANAHB,		"CANAHB"},
	{AMBAPP_GAISLER_GPIO,		"GPIO"},
	{AMBAPP_GAISLER_AHBROM,		"AHBROM"},
	{AMBAPP_GAISLER_AHBJTAG,	"AHBJTAG"},
	{AMBAPP_GAISLER_ETHMAC,		"ETHMAC"},
	{AMBAPP_GAISLER_SWNODE,		"SWNODE"},
	{AMBAPP_GAISLER_SPW,		"SPW"},
	{AMBAPP_GAISLER_AHB2AHB,	"AHB2AHB"},
	{AMBAPP_GAISLER_USBDC,		"USBDC"},
	{AMBAPP_GAISLER_USB_DCL,	"USB_DCL"},
	{AMBAPP_GAISLER_DDRMP,		"DDRMP"},
	{AMBAPP_GAISLER_ATACTRL,	"ATACTRL"},
	{AMBAPP_GAISLER_DDRSP,		"DDRSP"},
	{AMBAPP_GAISLER_EHCI,		"EHCI"},
	{AMBAPP_GAISLER_UHCI,		"UHCI"},
	{AMBAPP_GAISLER_I2CMST,		"I2CMST"},
	{AMBAPP_GAISLER_SPW2,		"SPW2"},
	{AMBAPP_GAISLER_AHBDMA,		"AHBDMA"},
	{AMBAPP_GAISLER_NUHOSP3,	"NUHOSP3"},
	{AMBAPP_GAISLER_CLKGATE,	"CLKGATE"},
	{AMBAPP_GAISLER_SPICTRL,	"SPICTRL"},
	{AMBAPP_GAISLER_DDR2SP,		"DDR2SP"},
	{AMBAPP_GAISLER_SLINK,		"SLINK"},
	{AMBAPP_GAISLER_GRTM,		"GRTM"},
	{AMBAPP_GAISLER_GRTC,		"GRTC"},
	{AMBAPP_GAISLER_GRPW,		"GRPW"},
	{AMBAPP_GAISLER_GRCTM,		"GRCTM"},
	{AMBAPP_GAISLER_GRHCAN,		"GRHCAN"},
	{AMBAPP_GAISLER_GRFIFO,		"GRFIFO"},
	{AMBAPP_GAISLER_GRADCDAC,	"GRADCDAC"},
	{AMBAPP_GAISLER_GRPULSE,	"GRPULSE"},
	{AMBAPP_GAISLER_GRTIMER,	"GRTIMER"},
	{AMBAPP_GAISLER_AHB2PP,		"AHB2PP"},
	{AMBAPP_GAISLER_GRVERSION,	"GRVERSION"},
	{AMBAPP_GAISLER_APB2PW,		"APB2PW"},
	{AMBAPP_GAISLER_PW2APB,		"PW2APB"},
	{AMBAPP_GAISLER_GRCAN,		"GRCAN"},
	{AMBAPP_GAISLER_I2CSLV,		"I2CSLV"},
	{AMBAPP_GAISLER_U16550,		"U16550"},
	{AMBAPP_GAISLER_AHBMST_EM,	"AHBMST_EM"},
	{AMBAPP_GAISLER_AHBSLV_EM,	"AHBSLV_EM"},
	{AMBAPP_GAISLER_GRTESTMOD,	"GRTESTMOD"},
	{AMBAPP_GAISLER_ASCS,		"ASCS"},
	{AMBAPP_GAISLER_IPMVBCTRL,	"IPMVBCTRL"},
	{AMBAPP_GAISLER_SPIMCTRL,	"SPIMCTRL"},
	{AMBAPP_GAISLER_L4STAT,		"L4STAT"},
	{AMBAPP_GAISLER_LEON4,		"LEON4"},
	{AMBAPP_GAISLER_LEON4DSU,	"LEON4DSU"},
	{AMBAPP_GAISLER_PWM,		"PWM"},
	{AMBAPP_GAISLER_L2CACHE,	"L2CACHE"},
	{AMBAPP_GAISLER_SDCTRL64,	"SDCTRL64"},
	{AMBAPP_GAISLER_GR1553B,	"GR1553B"},
	{AMBAPP_GAISLER_1553TST,	"1553TST"},
	{AMBAPP_GAISLER_GRIOMMU,	"GRIOMMU"},
	{AMBAPP_GAISLER_FTAHBRAM,	"FTAHBRAM"},
	{AMBAPP_GAISLER_FTSRCTRL,	"FTSRCTRL"},
	{AMBAPP_GAISLER_AHBSTAT,	"AHBSTAT"},
	{AMBAPP_GAISLER_LEON3FT,	"LEON3FT"},
	{AMBAPP_GAISLER_FTMCTRL,	"FTMCTRL"},
	{AMBAPP_GAISLER_FTSDCTRL,	"FTSDCTRL"},
	{AMBAPP_GAISLER_FTSRCTRL8,	"FTSRCTRL8"},
	{AMBAPP_GAISLER_MEMSCRUB,	"MEMSCRUB"},
	{AMBAPP_GAISLER_FTSDCTRL64,	"FTSDCTRL64"},
	{AMBAPP_GAISLER_NANDFCTRL,	"NANDFCTRL"},
	{AMBAPP_GAISLER_N2DLLCTRL,	"N2DLLCTRL"},
	{AMBAPP_GAISLER_N2PLLCTRL,	"N2PLLCTRL"},
	{AMBAPP_GAISLER_SPI2AHB,	"SPI2AHB"},
	{AMBAPP_GAISLER_DDRSDMUX,	"DDRSDMUX"},
	{AMBAPP_GAISLER_AHBFROM,	"AHBFROM"},
	{AMBAPP_GAISLER_PCIEXP,		"PCIEXP"},
	{AMBAPP_GAISLER_APBPS2,		"APBPS2"},
	{AMBAPP_GAISLER_VGACTRL,	"VGACTRL"},
	{AMBAPP_GAISLER_LOGAN,		"LOGAN"},
	{AMBAPP_GAISLER_SVGACTRL,	"SVGACTRL"},
	{AMBAPP_GAISLER_T1AHB,		"T1AHB"},
	{AMBAPP_GAISLER_MP7WRAP,	"MP7WRAP"},
	{AMBAPP_GAISLER_GRSYSMON,	"GRSYSMON"},
	{AMBAPP_GAISLER_GRACECTRL,	"GRACECTRL"},
	{AMBAPP_GAISLER_ATAHBSLV,	"ATAHBSLV"},
	{AMBAPP_GAISLER_ATAHBMST,	"ATAHBMST"},
	{AMBAPP_GAISLER_ATAPBSLV,	"ATAPBSLV"},
	{AMBAPP_GAISLER_MIGDDR2,	"MIGDDR2"},
	{AMBAPP_GAISLER_LCDCTRL,	"LCDCTRL"},
	{AMBAPP_GAISLER_SWITCHOVER,	"SWITCHOVER"},
	{AMBAPP_GAISLER_FIFOUART,	"FIFOUART"},
	{AMBAPP_GAISLER_MUXCTRL,	"MUXCTRL"},
	{AMBAPP_GAISLER_B1553BC,	"B1553BC"},
	{AMBAPP_GAISLER_B1553RT,	"B1553RT"},
	{AMBAPP_GAISLER_B1553BRM,	"B1553BRM"},
	{AMBAPP_GAISLER_AES,		"AES"},
	{AMBAPP_GAISLER_ECC,		"ECC"},
	{AMBAPP_GAISLER_PCIF,		"PCIF"},
	{AMBAPP_GAISLER_CLKMOD,		"CLKMOD"},
	{AMBAPP_GAISLER_HAPSTRAK,	"HAPSTRAK"},
	{AMBAPP_GAISLER_TEST_1X2,	"TEST_1X2"},
	{AMBAPP_GAISLER_WILD2AHB,	"WILD2AHB"},
	{AMBAPP_GAISLER_BIO1,		"BIO1"},
	{AMBAPP_GAISLER_AESDMA,		"AESDMA"},
	{AMBAPP_GAISLER_GRPCI2,		"GRPCI2"},
	{AMBAPP_GAISLER_GRPCI2_DMA,	"GRPCI2_DMA"},
	{AMBAPP_GAISLER_GRPCI2_TB,	"GRPCI2_TB"},
	{AMBAPP_GAISLER_MMA,		"MMA"},
	{AMBAPP_GAISLER_SATCAN,		"SATCAN"},
	{AMBAPP_GAISLER_CANMUX,		"CANMUX"},
	{AMBAPP_GAISLER_GRTMRX,		"GRTMRX"},
	{AMBAPP_GAISLER_GRTCTX,		"GRTCTX"},
	{AMBAPP_GAISLER_GRTMDESC,	"GRTMDESC"},
	{AMBAPP_GAISLER_GRTMVC,		"GRTMVC"},
	{AMBAPP_GAISLER_GEFFE,		"GEFFE"},
	{AMBAPP_GAISLER_GPREG,		"GPREG"},
	{AMBAPP_GAISLER_GRTMPAHB,	"GRTMPAHB"},
	{AMBAPP_GAISLER_SPWCUC,		"SPWCUC"},
	{AMBAPP_GAISLER_SPW2_DMA,	"SPW2_DMA"},
	{AMBAPP_GAISLER_SPWROUTER,	"SPWROUTER"},
	{AMBAPP_GAISLER_EDCLMST,	"EDCLMST"},
	{AMBAPP_GAISLER_GRPWTX,		"GRPWTX"},
	{AMBAPP_GAISLER_GRPWRX,		"GRPWRX"},
	{AMBAPP_GAISLER_GPREGBANK,	"GPREGBANK"},
	{AMBAPP_GAISLER_MIG_7SERIES,	"MIG_7SERIES"},
	{AMBAPP_GAISLER_GRSPW2_SIST,	"GRSPW2_SIST"},
	{AMBAPP_GAISLER_SGMII,		"SGMII"},
	{AMBAPP_GAISLER_RGMII,		"RGMII"},
	{AMBAPP_GAISLER_IRQGEN,		"IRQGEN"},
	{AMBAPP_GAISLER_GRDMAC,		"GRDMAC"},
	{AMBAPP_GAISLER_AHB2AVLA,	"AHB2AVLA"},
	{AMBAPP_GAISLER_SPWTDP,		"SPWTDP"},
	{AMBAPP_GAISLER_L3STAT,		"L3STAT"},
	{AMBAPP_GAISLER_GR740THS,	"GR740THS"},
	{AMBAPP_GAISLER_GRRM,		"GRRM"},
	{AMBAPP_GAISLER_CMAP,		"CMAP"},
	{AMBAPP_GAISLER_CPGEN,		"CPGEN"},
	{AMBAPP_GAISLER_AMBAPROT,	"AMBAPROT"},
	{AMBAPP_GAISLER_IGLOO2_BRIDGE,	"IGLOO2_BRIDGE"},
	{AMBAPP_GAISLER_AHB2AXI,	"AHB2AXI"},
	{AMBAPP_GAISLER_AXI2AHB,	"AXI2AHB"},
	{AMBAPP_GAISLER_FDIR_RSTCTRL,	"FDIR_RSTCTRL"},
	{AMBAPP_GAISLER_APB3MST,	"APB3MST"},
	{AMBAPP_GAISLER_LRAM,		"LRAM"},
	{AMBAPP_GAISLER_BOOTSEQ,	"BOOTSEQ"},
	{AMBAPP_GAISLER_TCCOP,		"TCCOP"},
	{AMBAPP_GAISLER_SPIMASTER,	"SPIMASTER"},
	{AMBAPP_GAISLER_SPISLAVE,	"SPISLAVE"},
	{AMBAPP_GAISLER_GRSRIO,		"GRSRIO"},
	{AMBAPP_GAISLER_AHBLM2AHB,	"AHBLM2AHB"},
	{AMBAPP_GAISLER_AHBS2NOC,	"AHBS2NOC"},
	{AMBAPP_GAISLER_TCAU,		"TCAU"},
	{AMBAPP_GAISLER_GRTMDYNVCID,	"GRTMDYNVCID"},
	{AMBAPP_GAISLER_RNOCIRQPROP,	"RNOCIRQPROP"},
	{AMBAPP_GAISLER_FTADDR,		"FTADDR"},
	{AMBAPP_GAISLER_ATG,		"ATG"},
	{AMBAPP_GAISLER_DFITRACE,	"DFITRACE"},
	{AMBAPP_GAISLER_SELFTEST,	"SELFTEST"},
	{AMBAPP_GAISLER_DFIERRINJ,	"DFIERRINJ"},
	{AMBAPP_GAISLER_DFICHECK,	"DFICHECK"},
	{AMBAPP_GAISLER_GRCANFD,	"GRCANFD"},
	{AMBAPP_GAISLER_NIM,		"NIM"},
	{AMBAPP_GAISLER_GRSHYLOC,	"GRSHYLOC"},
	{AMBAPP_GAISLER_GRTACHOM,	"GRTACHOM"},
	{AMBAPP_GAISLER_L5STAT,		"L5STAT"},
	{AMBAPP_GAISLER_LEON5,		"LEON5"},
	{AMBAPP_GAISLER_LEON5DSU,	"LEON5DSU"},
	{AMBAPP_GAISLER_SPFI,		"SPFI"},
	{AMBAPP_GAISLER_RV64GC,		"RV64GC"},
	{AMBAPP_GAISLER_RVDM,		"RVDM"},
	{AMBAPP_GAISLER_FTMCTRL2,	"FTMCTRL2"},
	{AMBAPP_GAISLER_GRDMAC2,	"GRDMAC2"},
	{AMBAPP_GAISLER_GRSCRUB,	"GRSCRUB"},
	{AMBAPP_GAISLER_GRPLIC,		"GRPLIC"},
	{AMBAPP_GAISLER_CLINT,		"CLINT"},
	{AMBAPP_GAISLER_SOCBRIDGE,	"SOCBRIDGE"},
	{0,				NULL}
};


static void ambapp_read_ahb_entry(uint32_t addr, struct ambapp_ahb_entry *entry)
{
	size_t i;


	entry->id = ioread32(addr);

	for (i = 0; i < AMBA_AHB_NUSER; i++)
		entry->user[i] = ioread32(addr + 4 + i * 4);

	/* the four banks must be read one word at a time: the GR740 L2 cache
	 * bridge serves an incrementing burst from one 32-bit port and returns
	 * the first word of the 16-byte line for every beat
	 */
	for (i = 0; i < AMBA_AHB_NBARS; i++)
		entry->bar[i] = ioread32(addr + 16 + i * 4);
}


static int ambapp_is_bridge(uint32_t vendor, uint32_t device)
{
	if (vendor != AMBAPP_VENDOR_GAISLER)
		return 0;

	switch (device) {
	case AMBAPP_GAISLER_AHB2AHB:
	case AMBAPP_GAISLER_L2CACHE:
	case AMBAPP_GAISLER_GRIOMMU:
		return 1;
	default:
		return 0;
	}
}


static int ambapp_scan_add(void *info, uint32_t vendor, uint32_t device,
			   uint32_t type, uint32_t index, uint32_t bus,
			   void *arg)
{
	uint8_t irq;
	uint8_t ver;

	uint32_t base;

	size_t i;

	struct ambapp_ahb_info *ahi;

	struct ambapp_apb_info *api;

	struct ambapp_dev *dev;

	struct ambapp_scan_arg *a;


	irq = 0;
	ver = 0;
	base = 0;

	a = arg;
	if (a->cnt >= a->max)
		return 1;

	dev = &a->devs[a->cnt];

	if (type == AMBAPP_VISIT_APBSLAVE) {
		api = (struct ambapp_apb_info *)info;

		base      = api->start;
		irq       = api->irq;
		ver       = api->ver;
		dev->mask = api->mask;
	} else {
		ahi = (struct ambapp_ahb_info *)info;

		irq = ahi->irq;
		ver = ahi->ver;

		for (i = 0; i < AMBA_AHB_NUSER; i++)
			dev->user[i] = ahi->user[i];

		for (i = 0; i < AMBA_AHB_NBARS; i++) {
			dev->bar[i] = ahi->bar[i];

			if (!base)
				base = ahi->bar[i].start;
		}
	}

	dev->base   = base;
	dev->irq    = irq;
	dev->vendor = vendor;
	dev->ver    = ver;
	dev->device = device;
	dev->type   = type;
	dev->index  = index;
	dev->bus    = bus;

	a->cnt++;

	return 0;
}


static int ambapp_matches(uint32_t vendor, uint32_t device, uint32_t v, uint32_t d)
{
	return (v | d) && (!vendor || v == vendor) && (!device || d == device);
}


static int ambapp_visit_apb_slave(struct ambapp_walk *w, uint32_t apbbase, uint32_t addr, uint32_t index)
{
	uint32_t d;
	uint32_t v;

	struct ambapp_apb_entry entry;

	struct ambapp_apb_info info;


	entry.id  = ioread32(addr);
	entry.bar = ioread32(addr + 4);

	v = ambapp_pnp_vendor(entry.id);
	d = ambapp_pnp_device(entry.id);
	if (!ambapp_matches(w->vendor, w->device, v, d))
		return 0;

	ambapp_get_apbinfo(apbbase, &entry, &info);

	return w->fn(&info, v, d, AMBAPP_VISIT_APBSLAVE, index, w->bus, w->fn_arg);
}


static int ambapp_visit_apbctrl(struct ambapp_walk *w, uint32_t apbbase)
{
	uint32_t ret;
	uint32_t addr;

	size_t i;


	ret = 0;

	addr = apbbase | AMBA_CONF_AREA;

	for (i = 0; i < AMBA_APB_NSLAVES; i++) {
		ret = ambapp_visit_apb_slave(w, apbbase, addr, i);
		if (ret)
			goto exit;

		addr += sizeof(struct ambapp_apb_entry);
	}

exit:
	return ret;
}


static int ambapp_visit_ahb_master(struct ambapp_walk *w, uint32_t addr, uint32_t index)
{
	uint32_t d;
	uint32_t v;

	struct ambapp_ahb_entry entry;

	struct ambapp_ahb_info info;


	ambapp_read_ahb_entry(addr, &entry);

	v = ambapp_pnp_vendor(entry.id);
	d = ambapp_pnp_device(entry.id);
	if (!ambapp_matches(w->vendor, w->device, v, d))
		return 0;

	ambapp_get_ahbinfo(w->ioarea, &entry, &info);

	return w->fn(&info, v, d, AMBAPP_VISIT_AHBMASTER, index, w->bus, w->fn_arg);
}


static int ambapp_visit_ahbmasters(struct ambapp_walk *w)
{
	uint32_t ret;
	uint32_t addr;

	size_t i;


	ret = 0;

	/* visit AHB masters on this bus */
	addr = w->ioarea | AMBA_CONF_AREA | AMBA_AHB_MASTER_CONF_AREA;

	for (i = 0; i < AMBA_AHB_NMASTERS; i++) {
		ret = ambapp_visit_ahb_master(w, addr, i);
		if (ret)
			goto exit;

		addr += sizeof(struct ambapp_ahb_entry);
	}

exit:
	return ret;
}


static int ambapp_visit_ahb_slave(struct ambapp_walk *w)
{
	struct ambapp_ahb_info info;


	if (!(w->flags & AMBAPP_VISIT_AHBSLAVE))
		return 0;

	if (!ambapp_matches(w->vendor, w->device, w->v, w->d))
		return 0;

	ambapp_get_ahbinfo(w->ioarea, &w->entry, &info);

	return w->fn(&info, w->v, w->d, AMBAPP_VISIT_AHBSLAVE, w->i, w->bus, w->fn_arg);
}


static int ambapp_walk_rewind(struct ambapp_walk *w)
{
	if (w->sp == 0)
		return 1;

	w->sp--;

	w->ioarea = w->pending[w->sp].ioarea;
	w->addr   = w->pending[w->sp].addr;
	w->i      = w->pending[w->sp].i;
	w->depth  = w->pending[w->sp].depth;
	w->bus    = w->pending[w->sp].bus;

	return 0;
}


static int ambapp_walk_ahb_bridge(struct ambapp_walk *w)
{
	uint32_t ret;


	w->pending[w->sp].ioarea = w->ioarea;
	w->pending[w->sp].addr   = w->addr;
	w->pending[w->sp].i      = w->i;
	w->pending[w->sp].depth  = w->depth;
	w->pending[w->sp].bus    = w->bus;

	w->sp++;
	w->depth++;

	w->ioarea = w->entry.user[1];
	w->bus = w->nbuses++;

	if (w->flags & AMBAPP_VISIT_AHBMASTER) {
		ret = ambapp_visit_ahbmasters(w);
		if (ret)
			return ret;
	}

	w->i    = 0;
	w->addr = w->ioarea | AMBA_CONF_AREA | AMBA_AHB_SLAVE_CONF_AREA;

	return 0;
}


static int ambapp_walk_apb_bridge(struct ambapp_walk *w)
{
	uint32_t apbbase;


	if (!(w->flags & AMBAPP_VISIT_APBSLAVE))
		return 0;

	if (w->v != AMBAPP_VENDOR_GAISLER)
		return 0;

	if (w->d != AMBAPP_GAISLER_APBMST)
		return 0;

	apbbase = AMBAPP_PNP_START(w->entry.bar[0]);

	return ambapp_visit_apbctrl(w, apbbase);
}


static int ambapp_walk_step(struct ambapp_walk *w)
{
	uint32_t ret;


	ambapp_read_ahb_entry(w->addr, &w->entry);

	w->v = ambapp_pnp_vendor(w->entry.id);
	w->d = ambapp_pnp_device(w->entry.id);

	ret = ambapp_visit_ahb_slave(w);
	if (ret)
		return ret;

	w->addr += sizeof(struct ambapp_ahb_entry);
	w->i++;

	if (w->depth >= AMBAPP_MAX_DEPTH)
		return 0;

	if (ambapp_is_bridge(w->v, w->d) && w->entry.user[1])
		return ambapp_walk_ahb_bridge(w);

	return ambapp_walk_apb_bridge(w);
}


static int ambapp_visit_ahbslaves(struct ambapp_walk *w)
{
	uint32_t ret;


	ret = 0;

	/* visit AHB slaves on this bus */
	w->i    = 0;
	w->sp   = 0;
	w->addr = w->ioarea | AMBA_CONF_AREA | AMBA_AHB_SLAVE_CONF_AREA;

	while (1) {
		if (w->i >= AMBA_AHB_NSLAVES) {
			if (ambapp_walk_rewind(w))
				break;

			continue;
		}

		ret = ambapp_walk_step(w);
		if (ret)
			goto exit;
	}

exit:
	return ret;
}


static int ambapp_visit_ahbctrl(struct ambapp_walk *w)
{
	int ret;


	ret = 0;

	if (w->flags & AMBAPP_VISIT_AHBMASTER) {
		ret = ambapp_visit_ahbmasters(w);
		if (ret)
			goto exit;
	}

	ret = ambapp_visit_ahbslaves(w);

exit:
	return ret;
}


/**
 * @brief decode the address banks of an AHB plug and play record
 *
 * @param ioarea: base address of the AHB I/O area holding the record
 * @param entry:  the plug and play record
 * @param info:   decoded information output
 *
 * @return 0 on success, -EINVAL on a NULL argument
 */

int ambapp_get_ahbinfo(uint32_t ioarea, const struct ambapp_ahb_entry *entry, struct ambapp_ahb_info *info)
{
	uint32_t bar;
	uint32_t addr;
	uint32_t mask;

	size_t i;


	if (!entry || !info)
		return -EINVAL;

	info->ver = ambapp_pnp_ver(entry->id);
	info->irq = ambapp_pnp_irq(entry->id);

	for (i = 0; i < AMBA_AHB_NUSER; i++)
		info->user[i] = entry->user[i];

	for (i = 0; i < AMBA_AHB_NBARS; i++) {
		bar = entry->bar[i];
		if (!bar) {
			addr = 0;
			mask = 0;
		} else {
			addr = AMBAPP_PNP_START(bar);

			if (AMBAPP_PNP_BAR_TYPE(bar) == AMBA_TYPE_AHBIO) {
				addr = AMBAPP_PNP_AHBIO_ADDR(addr, ioarea);
				mask = (AMBAPP_PNP_BAR_MASK(~bar) << 8) | 0xff;
			} else {
				mask = ~(AMBAPP_PNP_BAR_MASK(bar) << 20);
				/* all-ones mask disables the bank */
				if (mask == 0xffffffff)
					mask = 0;
			}
		}

		info->bar[i].start = addr;
		info->bar[i].mask  = mask;
		info->bar[i].type  = AMBAPP_PNP_BAR_TYPE(bar);
	}

	return 0;
}


/**
 * @brief decode the address bank of an APB plug and play record
 *
 * @param apbbase: base address of the owning APB bridge
 * @param entry:   the plug and play record
 * @param info:    decoded information output
 *
 * @return 0 on success, -EINVAL on a NULL argument
 */

int ambapp_get_apbinfo(uint32_t apbbase, const struct ambapp_apb_entry *entry, struct ambapp_apb_info *info)
{
	if (!entry || !info)
		return -EINVAL;

	info->ver   = ambapp_pnp_ver(entry->id);
	info->irq   = ambapp_pnp_irq(entry->id);
	info->start = AMBAPP_PNP_APB_START(entry->bar, apbbase);
	info->mask  = AMBAPP_PNP_APB_MASK(entry->bar);

	return 0;
}


/**
 * @brief scan the AMBA plug and play configuration of the target SoC
 *
 * @param ioarea: base address of the AHB I/O area holding the PnP tables
 * @param vendor: vendor filter, 0 matches any vendor
 * @param device: device filter, 0 matches any device
 * @param flags:  AMBAPP_VISIT_* record types to collect
 * @param devs:   array receiving the matching records, in table order
 * @param max:    number of entries that fit into devs
 *
 * @return the number of records collected; max is returned when the scan
 *         was truncated because the array filled up
 *
 * The scan walks the master and slave tables of the AHB I/O area and
 * recurses through the AHB-to-AHB bridges and the APB bridges, collecting
 * every record that matches the vendor and device filters and the requested
 * record types. Zeroed records are skipped; a bridge leaves the walk when no
 * APB-slave records are requested.
 */

int ambapp_scan(uint32_t ioarea, uint8_t vendor, uint16_t device,
		uint32_t flags, struct ambapp_dev *devs, uint32_t max)
{
	int ret;

	struct ambapp_scan_arg arg;

	struct ambapp_walk w;


	if (!devs)
		return 0;

	arg.devs = devs;
	arg.max  = max;
	arg.cnt  = 0;

	w.ioarea = ioarea;
	w.vendor = vendor;
	w.device = device;
	w.flags  = flags;
	w.depth  = 0;
	w.fn     = ambapp_scan_add;
	w.fn_arg = &arg;
	w.bus    = 0;
	w.nbuses = 1;

	ret = ambapp_visit_ahbctrl(&w);
	if (ret)
		return max;

	return arg.cnt;
}


/**
 * @brief resolve the name of a plug and play vendor
 *
 * @param vendor: vendor identification
 *
 * @return the vendor name, or NULL for an unknown vendor
 */

const char *ambapp_vendor_str(uint8_t vendor)
{
	const struct ambapp_vendor_name *ven;


	ven = &ambapp_vendors[0];

	while (ven->name) {
		if (ven->id == vendor)
			return ven->name;

		ven++;
	}

	return NULL;
}


/**
 * @brief resolve the name of a Gaisler plug and play device
 *
 * @param vendor: vendor identification
 * @param device: device identification
 *
 * @return the device name, or NULL for an unknown or non-Gaisler device
 */

const char *ambapp_id_str(uint8_t vendor, uint16_t device)
{
	const struct ambapp_device_name *dev;


	dev = &ambapp_gaisler_devices[0];

	if (vendor != AMBAPP_VENDOR_GAISLER)
		return NULL;

	while (dev->name) {
		if (dev->id == device)
			return dev->name;

		dev++;
	}

	return NULL;
}
