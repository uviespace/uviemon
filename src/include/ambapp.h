/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    ambapp.h
 *
 * @brief AMBA plug and play identification interface
 *
 * The interface reads out the AMBA plug and play (PnP) configuration areas
 * that GRLIB cores expose on the AHB and APB buses of the GR712RC and GR740
 * system-on-chips, and identifies the installed components together with
 * their decoded base addresses, interrupt lines and core versions. The
 * record layout follows the GRLIB plug and play specification: the AHB
 * configuration area sits at the top of the AHB I/O area (ioarea) and
 * holds one 32-byte record per master and per slave, while every APB bridge
 * exposes its table of 8-byte records at the top 4 KiB of its 1 MiB address
 * space.
 *
 * Record layout references:
 *   GRLIB IP Library user's manual, version 2026.2:
 *     section 5.3.1 (page 75), figure 7: AHB configuration area and bit
 *       fields of the identification register and of the BARs
 *     section 5.3.3 (page 78): AHB address decoding
 *     section 5.5.1 (page 83), figure 10: APB configuration area
 *     section 5.5.3 (page 83): APB address decoding
 *   GRLIB IP Core user's manual, version 2026.2:
 *     section 16 (page 115): APBCTRL, up to 16 APB slaves per bridge
 *   GR712RC user's manual, version 2.17 (March 2025):
 *     section 1.3 (page 8): memory map with the plug&play areas
 *   GR740 Data Sheet and User's Manual, version 2.10 (February 2026):
 *     section 2.5 (page 25), sections 37.2.3 and 38.2.2 (pages 443 and 445)
 */

#ifndef AMBAPP_H
#define AMBAPP_H

#include <stdint.h>


/* plug and play table geometry
 * (a) GRLIB IP Library user's manual v2026.2, section 5.3.1, page 75:
 *     64 AHB master and 64 AHB slave slots of 32 bytes, four address banks
 *     and three user-defined words per record
 * (b) GRLIB IP Core user's manual v2026.2, section 16, page 115: an APB
 *     bridge supports up to 16 slaves, each holding an 8-byte record
 */
#define AMBA_AHB_NMASTERS	64				/*!< AHB master table entries */

#define AMBA_AHB_NSLAVES	64				/*!< AHB slave table entries */

#define AMBA_AHB_NBARS		4				/*!< address banks per AHB record */

#define AMBA_AHB_NUSER		3				/*!< user-defined words per AHB record */

#define AMBA_APB_NSLAVES	16				/*!< APB slave table entries */

/* configuration area offsets within an I/O area
 * (a) GRLIB IP Library user's manual v2026.2, section 5.3.1, page 75: the
 *     area occupies the top 4 KiB of the I/O area; the AHB master table
 *     starts at offset 0 and the slave table at offset 0x800
 * (b) GR712RC user's manual v2.17, section 1.3, page 8: AHB plug&play at
 *     0xFFFFF000, APB plug&play at 0x800FF000 and 0x801FF000
 */
#define AMBA_CONF_AREA			0x000ff000		/*!< configuration offset of a table area */

#define AMBA_AHB_MASTER_CONF_AREA	0x00000000		/*!< AHB master table offset within area */

#define AMBA_AHB_SLAVE_CONF_AREA	0x00000800		/*!< AHB slave table offset within the area */

/* AMBA BAR type field values, GRLIB IP Library user's manual v2026.2,
 * section 5.3.1, page 75, figure 7
 */
#define AMBA_TYPE_APBIO	0x1	/*!< APB I/O bank */

#define AMBA_TYPE_MEM	0x2	/*!< AHB memory bank */

#define AMBA_TYPE_AHBIO	0x3	/*!< AHB I/O bank */

/* address bank mask of an APB configuration area: the 20 least significant
 * address bits select the APB slave (GRLIB IP Library user's manual v2026.2,
 * section 5.5.1, page 83)
 */
#define AMBA_APB_BANK_MASK	0x000fffff

/* maximum recursion depth when walking through AHB bridges */
#define AMBAPP_MAX_DEPTH	4

/* visit type flags of ambapp_scan() */
#define AMBAPP_VISIT_AHBMASTER	0x0001	/*!< collect AHB master records */

#define AMBAPP_VISIT_AHBSLAVE	0x0002	/*!< collect AHB slave records */

#define AMBAPP_VISIT_APBSLAVE	0x0004	/*!< collect APB slave records */

/* maximum number of devices collected by one ambapp_scan() call */
#define AMBAPP_IDENT_MAX	128


/**
 * @brief 32-byte AHB plug and play record
 */

struct ambapp_ahb_entry {
	uint32_t id;			/*!< identification register */
	uint32_t user[AMBA_AHB_NUSER];	/*!< user-defined words */
	uint32_t bar[AMBA_AHB_NBARS];	/*!< address banks */
};


/**
 * @brief 8-byte APB plug and play record
 */

struct ambapp_apb_entry {
	uint32_t id;	/*!< identification register */
	uint32_t bar;	/*!< address bank */
};


/**
 * @brief decoded address bank of a plug and play record
 */

struct ambapp_bank {
	uint32_t start;	/*!< decoded start address */
	uint32_t mask;	/*!< decoded size mask (0 when disabled) */
	uint8_t type;	/*!< AMBA_TYPE_* bank type */
};


/**
 * @brief decoded information of an AHB plug and play record
 */

struct ambapp_ahb_info {
	uint8_t ver;				/*!< core version */
	uint8_t irq;				/*!< interrupt line */
	uint32_t user[AMBA_AHB_NUSER];		/*!< user-defined words */
	struct ambapp_bank bar[AMBA_AHB_NBARS];	/*!< decoded address banks */
};


/**
 * @brief decoded information of an APB plug and play record
 */

struct ambapp_apb_info {
	uint8_t ver;	/*!< core version */
	uint8_t irq;	/*!< interrupt line */
	uint32_t start;	/*!< decoded base address */
	uint32_t mask;	/*!< decoded size mask */
};


/**
 * @brief identified plug and play device
 *
 * AHB records carry the decoded address banks in bar[], with base holding
 * the start of the first nonzero bank; APB records carry the decoded base
 * in base and the size mask in mask, and leave bar[] zeroed. The index
 * field holds the table index of the record on its bus: the master or
 * slave table index (0-63) for AHB records, and the APB slave table index
 * (0-15) within its bridge for APB records. The bus field holds the
 * ordinal of the bus that owns the record: the scan root is bus 0 and
 * every AHB-to-AHB bridge descent assigns the next ordinal, so the records
 * can be sorted back into the order the buses were discovered. APB records
 * inherit the ordinal of the bus that carries their APB bridge.
 */

struct ambapp_dev {
	uint32_t base;				/*!< decoded base address */
	uint32_t irq;				/*!< interrupt line */
	uint8_t vendor;				/*!< vendor identification */
	uint8_t ver;				/*!< core version */
	uint16_t device;			/*!< device identification */
	uint8_t type;				/*!< AMBAPP_VISIT_* record type */
	uint8_t index;				/*!< table index of the record on its bus */
	uint8_t bus;				/*!< ordinal of the owning bus */
	struct ambapp_bank bar[AMBA_AHB_NBARS];	/*!< decoded AHB banks (AHB records) */
	uint32_t user[AMBA_AHB_NUSER];		/*!< user-defined words (AHB records) */
	uint32_t mask;				/*!< decoded APB size mask (APB records) */
};


/* identification register field layout, GRLIB IP Library user's manual
 * v2026.2, section 5.3.1, page 75, figure 7 (and page 83, figure 10, for
 * the APB record): vendor ID bits 31:24, device ID bits 23:12, IRQ bits
 * 11:10 and 4:0, version bits 9:5
 */


/* decode the vendor identification of a plug and play record
 * id: identification register value
 * returns the 8-bit vendor identification (bits 31:24 of the register)
 */

static inline uint8_t ambapp_pnp_vendor(uint32_t id)
{
	return (id >> 24) & 0xff;
}


/* decode the device identification of a plug and play record
 * id: identification register value
 * returns the 12-bit device identification (bits 23:12 of the register)
 */

static inline uint16_t ambapp_pnp_device(uint32_t id)
{
	return (id >> 12) & 0xfff;
}


/* decode the core version of a plug and play record
 * id: identification register value
 * returns the 5-bit core version (bits 9:5 of the register)
 */

static inline uint8_t ambapp_pnp_ver(uint32_t id)
{
	return (id >> 5) & 0x1f;
}


/* decode the interrupt line of a plug and play record
 * id: identification register value
 * returns the 7-bit interrupt line (bits 11:10 and 4:0 of the register)
 */

static inline uint8_t ambapp_pnp_irq(uint32_t id)
{
	return (((id >> 5) & 0x60) | (id & 0x1f));
}


/* AMBA plug and play vendor identifications (GRLIB IP Library user's manual
 * v2026.2, section 5.3.2, pages 76-77, table 66)
 */
#define AMBAPP_VENDOR_RESERVED		0x00

#define AMBAPP_VENDOR_GAISLER		0x01

#define AMBAPP_VENDOR_PENDER		0x02

#define AMBAPP_VENDOR_ESA		0x04

#define AMBAPP_VENDOR_ASTRIUM		0x06

#define AMBAPP_VENDOR_OPENCHIP		0x07

#define AMBAPP_VENDOR_OPENCORES		0x08

#define AMBAPP_VENDOR_CONTRIB		0x09

#define AMBAPP_VENDOR_DLR		0x0a

#define AMBAPP_VENDOR_EONIC		0x0b

#define AMBAPP_VENDOR_TELECOMPT		0x0c

#define AMBAPP_VENDOR_DTU		0x0d

#define AMBAPP_VENDOR_BSC		0x0e

#define AMBAPP_VENDOR_RADIONOR		0x0f

#define AMBAPP_VENDOR_GLEICHMANN	0x10

#define AMBAPP_VENDOR_MENTA		0x11

#define AMBAPP_VENDOR_SUN		0x13

#define AMBAPP_VENDOR_MOVIDIA		0x14

#define AMBAPP_VENDOR_L3T		0x15

#define AMBAPP_VENDOR_ORBITA		0x17

#define AMBAPP_VENDOR_SYNOPSYS		0x21

#define AMBAPP_VENDOR_NASA		0x22

#define AMBAPP_VENDOR_NIIET		0x23

#define AMBAPP_VENDOR_JHUAPL_SRI	0x24

#define AMBAPP_VENDOR_JHUAPL_SEE	0x25

#define AMBAPP_VENDOR_JHUAPL_SER	0x26

#define AMBAPP_VENDOR_JHUAPL_SES	0x27

#define AMBAPP_VENDOR_SEMIBLOCKS	0x28

#define AMBAPP_VENDOR_S3		0x31

#define AMBAPP_VENDOR_TAS		0xa5

#define AMBAPP_VENDOR_RECORE		0xa6

#define AMBAPP_VENDOR_AAC		0xaa

#define AMBAPP_VENDOR_UC_BERKELEY	0xab

#define AMBAPP_VENDOR_ACTEL		0xac

#define AMBAPP_VENDOR_APPLECORE		0xae

#define AMBAPP_VENDOR_C3E		0xc3

#define AMBAPP_VENDOR_CBKPAN		0xc8

#define AMBAPP_VENDOR_CAL		0xca

#define AMBAPP_VENDOR_CETON		0xcb

#define AMBAPP_VENDOR_SSTL		0xd6

#define AMBAPP_VENDOR_EMBEDDIT		0xea

#define AMBAPP_VENDOR_NASA_GSFC		0xfc

#define AMBAPP_VENDOR_AZST		0xfe


/* Gaisler AMBA plug and play device identifications (GRLIB IP Core user's
 * manual v2026.2, AMBA plug&play device identification table)
 */
#define AMBAPP_GAISLER_LEON2DSU		0x002

#define AMBAPP_GAISLER_LEON3		0x003

#define AMBAPP_GAISLER_LEON3DSU		0x004

#define AMBAPP_GAISLER_ETHAHB		0x005

#define AMBAPP_GAISLER_APBMST		0x006

#define AMBAPP_GAISLER_AHBUART		0x007

#define AMBAPP_GAISLER_SRCTRL		0x008

#define AMBAPP_GAISLER_SDCTRL		0x009

#define AMBAPP_GAISLER_SSRCTRL		0x00a

#define AMBAPP_GAISLER_I2C2AHB		0x00b

#define AMBAPP_GAISLER_APBUART		0x00c

#define AMBAPP_GAISLER_IRQMP		0x00d

#define AMBAPP_GAISLER_AHBRAM		0x00e

#define AMBAPP_GAISLER_AHBDPRAM		0x00f

#define AMBAPP_GAISLER_GRIOMMU2		0x010

#define AMBAPP_GAISLER_GPTIMER		0x011

#define AMBAPP_GAISLER_PCITRG		0x012

#define AMBAPP_GAISLER_PCISBRG		0x013

#define AMBAPP_GAISLER_PCIFBRG		0x014

#define AMBAPP_GAISLER_PCITRACE		0x015

#define AMBAPP_GAISLER_DMACTRL		0x016

#define AMBAPP_GAISLER_AHBTRACE		0x017

#define AMBAPP_GAISLER_DSUCTRL		0x018

#define AMBAPP_GAISLER_CANAHB		0x019

#define AMBAPP_GAISLER_GPIO		0x01a

#define AMBAPP_GAISLER_AHBROM		0x01b

#define AMBAPP_GAISLER_AHBJTAG		0x01c

#define AMBAPP_GAISLER_ETHMAC		0x01d

#define AMBAPP_GAISLER_SWNODE		0x01e

#define AMBAPP_GAISLER_SPW		0x01f

#define AMBAPP_GAISLER_AHB2AHB		0x020

#define AMBAPP_GAISLER_USBDC		0x021

#define AMBAPP_GAISLER_USB_DCL		0x022

#define AMBAPP_GAISLER_DDRMP		0x023

#define AMBAPP_GAISLER_ATACTRL		0x024

#define AMBAPP_GAISLER_DDRSP		0x025

#define AMBAPP_GAISLER_EHCI		0x026

#define AMBAPP_GAISLER_UHCI		0x027

#define AMBAPP_GAISLER_I2CMST		0x028

#define AMBAPP_GAISLER_SPW2		0x029

#define AMBAPP_GAISLER_AHBDMA		0x02a

#define AMBAPP_GAISLER_NUHOSP3		0x02b

#define AMBAPP_GAISLER_CLKGATE		0x02c

#define AMBAPP_GAISLER_SPICTRL		0x02d

#define AMBAPP_GAISLER_DDR2SP		0x02e

#define AMBAPP_GAISLER_SLINK		0x02f

#define AMBAPP_GAISLER_GRTM		0x030

#define AMBAPP_GAISLER_GRTC		0x031

#define AMBAPP_GAISLER_GRPW		0x032

#define AMBAPP_GAISLER_GRCTM		0x033

#define AMBAPP_GAISLER_GRHCAN		0x034

#define AMBAPP_GAISLER_GRFIFO		0x035

#define AMBAPP_GAISLER_GRADCDAC		0x036

#define AMBAPP_GAISLER_GRPULSE		0x037

#define AMBAPP_GAISLER_GRTIMER		0x038

#define AMBAPP_GAISLER_AHB2PP		0x039

#define AMBAPP_GAISLER_GRVERSION	0x03a

#define AMBAPP_GAISLER_APB2PW		0x03b

#define AMBAPP_GAISLER_PW2APB		0x03c

#define AMBAPP_GAISLER_GRCAN		0x03d

#define AMBAPP_GAISLER_I2CSLV		0x03e

#define AMBAPP_GAISLER_U16550		0x03f

#define AMBAPP_GAISLER_AHBMST_EM	0x040

#define AMBAPP_GAISLER_AHBSLV_EM	0x041

#define AMBAPP_GAISLER_GRTESTMOD	0x042

#define AMBAPP_GAISLER_ASCS		0x043

#define AMBAPP_GAISLER_IPMVBCTRL	0x044

#define AMBAPP_GAISLER_SPIMCTRL		0x045

#define AMBAPP_GAISLER_L4STAT		0x047

#define AMBAPP_GAISLER_LEON4		0x048

#define AMBAPP_GAISLER_LEON4DSU		0x049

#define AMBAPP_GAISLER_PWM		0x04a

#define AMBAPP_GAISLER_L2CACHE		0x04b

#define AMBAPP_GAISLER_SDCTRL64		0x04c

#define AMBAPP_GAISLER_GR1553B		0x04d

#define AMBAPP_GAISLER_1553TST		0x04e

#define AMBAPP_GAISLER_GRIOMMU		0x04f

#define AMBAPP_GAISLER_FTAHBRAM		0x050

#define AMBAPP_GAISLER_FTSRCTRL		0x051

#define AMBAPP_GAISLER_AHBSTAT		0x052

#define AMBAPP_GAISLER_LEON3FT		0x053

#define AMBAPP_GAISLER_FTMCTRL		0x054

#define AMBAPP_GAISLER_FTSDCTRL		0x055

#define AMBAPP_GAISLER_FTSRCTRL8	0x056

#define AMBAPP_GAISLER_MEMSCRUB		0x057

#define AMBAPP_GAISLER_FTSDCTRL64	0x058

#define AMBAPP_GAISLER_NANDFCTRL	0x059

#define AMBAPP_GAISLER_N2DLLCTRL	0x05a

#define AMBAPP_GAISLER_N2PLLCTRL	0x05b

#define AMBAPP_GAISLER_SPI2AHB		0x05c

#define AMBAPP_GAISLER_DDRSDMUX		0x05d

#define AMBAPP_GAISLER_AHBFROM		0x05e

#define AMBAPP_GAISLER_PCIEXP		0x05f

#define AMBAPP_GAISLER_APBPS2		0x060

#define AMBAPP_GAISLER_VGACTRL		0x061

#define AMBAPP_GAISLER_LOGAN		0x062

#define AMBAPP_GAISLER_SVGACTRL		0x063

#define AMBAPP_GAISLER_T1AHB		0x064

#define AMBAPP_GAISLER_MP7WRAP		0x065

#define AMBAPP_GAISLER_GRSYSMON		0x066

#define AMBAPP_GAISLER_GRACECTRL	0x067

#define AMBAPP_GAISLER_ATAHBSLV		0x068

#define AMBAPP_GAISLER_ATAHBMST		0x069

#define AMBAPP_GAISLER_ATAPBSLV		0x06a

#define AMBAPP_GAISLER_MIGDDR2		0x06b

#define AMBAPP_GAISLER_LCDCTRL		0x06c

#define AMBAPP_GAISLER_SWITCHOVER	0x06d

#define AMBAPP_GAISLER_FIFOUART		0x06e

#define AMBAPP_GAISLER_MUXCTRL		0x06f

#define AMBAPP_GAISLER_B1553BC		0x070

#define AMBAPP_GAISLER_B1553RT		0x071

#define AMBAPP_GAISLER_B1553BRM		0x072

#define AMBAPP_GAISLER_AES		0x073

#define AMBAPP_GAISLER_ECC		0x074

#define AMBAPP_GAISLER_PCIF		0x075

#define AMBAPP_GAISLER_CLKMOD		0x076

#define AMBAPP_GAISLER_HAPSTRAK	0x077

#define AMBAPP_GAISLER_TEST_1X2		0x078

#define AMBAPP_GAISLER_WILD2AHB		0x079

#define AMBAPP_GAISLER_BIO1		0x07a

#define AMBAPP_GAISLER_AESDMA		0x07b

#define AMBAPP_GAISLER_GRPCI2		0x07c

#define AMBAPP_GAISLER_GRPCI2_DMA	0x07d

#define AMBAPP_GAISLER_GRPCI2_TB	0x07e

#define AMBAPP_GAISLER_MMA		0x07f

#define AMBAPP_GAISLER_SATCAN		0x080

#define AMBAPP_GAISLER_CANMUX		0x081

#define AMBAPP_GAISLER_GRTMRX		0x082

#define AMBAPP_GAISLER_GRTCTX		0x083

#define AMBAPP_GAISLER_GRTMDESC	0x084

#define AMBAPP_GAISLER_GRTMVC		0x085

#define AMBAPP_GAISLER_GEFFE		0x086

#define AMBAPP_GAISLER_GPREG		0x087

#define AMBAPP_GAISLER_GRTMPAHB	0x088

#define AMBAPP_GAISLER_SPWCUC		0x089

#define AMBAPP_GAISLER_SPW2_DMA		0x08a

#define AMBAPP_GAISLER_SPWROUTER	0x08b

#define AMBAPP_GAISLER_EDCLMST		0x08c

#define AMBAPP_GAISLER_GRPWTX		0x08d

#define AMBAPP_GAISLER_GRPWRX		0x08e

#define AMBAPP_GAISLER_GPREGBANK	0x08f

#define AMBAPP_GAISLER_MIG_7SERIES	0x090

#define AMBAPP_GAISLER_GRSPW2_SIST	0x091

#define AMBAPP_GAISLER_SGMII		0x092

#define AMBAPP_GAISLER_RGMII		0x093

#define AMBAPP_GAISLER_IRQGEN		0x094

#define AMBAPP_GAISLER_GRDMAC		0x095

#define AMBAPP_GAISLER_AHB2AVLA		0x096

#define AMBAPP_GAISLER_SPWTDP		0x097

#define AMBAPP_GAISLER_L3STAT		0x098

#define AMBAPP_GAISLER_GR740THS		0x099

#define AMBAPP_GAISLER_GRRM		0x09a

#define AMBAPP_GAISLER_CMAP		0x09b

#define AMBAPP_GAISLER_CPGEN		0x09c

#define AMBAPP_GAISLER_AMBAPROT		0x09d

#define AMBAPP_GAISLER_IGLOO2_BRIDGE	0x09e

#define AMBAPP_GAISLER_AHB2AXI		0x09f

#define AMBAPP_GAISLER_AXI2AHB		0x0a0

#define AMBAPP_GAISLER_FDIR_RSTCTRL	0x0a1

#define AMBAPP_GAISLER_APB3MST		0x0a2

#define AMBAPP_GAISLER_LRAM		0x0a3

#define AMBAPP_GAISLER_BOOTSEQ		0x0a4

#define AMBAPP_GAISLER_TCCOP		0x0a5

#define AMBAPP_GAISLER_SPIMASTER	0x0a6

#define AMBAPP_GAISLER_SPISLAVE		0x0a7

#define AMBAPP_GAISLER_GRSRIO		0x0a8

#define AMBAPP_GAISLER_AHBLM2AHB	0x0a9

#define AMBAPP_GAISLER_AHBS2NOC		0x0aa

#define AMBAPP_GAISLER_TCAU		0x0ab

#define AMBAPP_GAISLER_GRTMDYNVCID	0x0ac

#define AMBAPP_GAISLER_RNOCIRQPROP	0x0ad

#define AMBAPP_GAISLER_FTADDR		0x0ae

#define AMBAPP_GAISLER_ATG		0x0b0

#define AMBAPP_GAISLER_DFITRACE		0x0b1

#define AMBAPP_GAISLER_SELFTEST		0x0b2

#define AMBAPP_GAISLER_DFIERRINJ	0x0b3

#define AMBAPP_GAISLER_DFICHECK		0x0b4

#define AMBAPP_GAISLER_GRCANFD		0x0b5

#define AMBAPP_GAISLER_NIM		0x0b6

#define AMBAPP_GAISLER_GRSHYLOC		0x0b7

#define AMBAPP_GAISLER_GRTACHOM		0x0b8

#define AMBAPP_GAISLER_L5STAT		0x0b9

#define AMBAPP_GAISLER_LEON5		0x0ba

#define AMBAPP_GAISLER_LEON5DSU		0x0bb

#define AMBAPP_GAISLER_SPFI		0x0bc

#define AMBAPP_GAISLER_RV64GC		0x0bd

#define AMBAPP_GAISLER_RVDM		0x0be

#define AMBAPP_GAISLER_FTMCTRL2		0x0bf

#define AMBAPP_GAISLER_GRDMAC2		0x0c0

#define AMBAPP_GAISLER_GRSCRUB		0x0c1

#define AMBAPP_GAISLER_GRPLIC		0x0c2

#define AMBAPP_GAISLER_CLINT		0x0c3

#define AMBAPP_GAISLER_SOCBRIDGE	0x0c4


/**
 * @brief decode the address banks of an AHB plug and play record
 * @param ioarea: base address of the AHB I/O area holding the record
 * @param entry: the plug and play record
 * @param info: decoded information output
 * @return 0 on success, -EINVAL on a NULL argument
 */

int ambapp_get_ahbinfo(uint32_t ioarea, const struct ambapp_ahb_entry *entry, struct ambapp_ahb_info *info);


/**
 * @brief decode the address bank of an APB plug and play record
 * @param apbbase: base address of the owning APB bridge
 * @param entry: the plug and play record
 * @param info: decoded information output
 * @return 0 on success, -EINVAL on a NULL argument
 */

int ambapp_get_apbinfo(uint32_t apbbase, const struct ambapp_apb_entry *entry, struct ambapp_apb_info *info);


/**
 * @brief scan the AMBA plug and play configuration of the target SoC
 * @param ioarea: base address of the AHB I/O area holding the PnP tables
 * @param vendor: vendor filter, 0 matches any vendor
 * @param device: device filter, 0 matches any device
 * @param flags: AMBAPP_VISIT_* record types to collect
 * @param devs: array receiving the matching records, in table order
 * @param max: number of entries that fit into devs
 * @return the number of records collected; max is returned when the scan
 *         was truncated because the array filled up
 *
 * The scan walks the master and slave tables of the AHB I/O area and
 * recurses through AHB-to-AHB bridges (up to AMBAPP_MAX_DEPTH levels) and
 * through the APB bridges, collecting every record that matches the vendor
 * and device filters and the requested record types. Zeroed records are
 * skipped; a bridge leaves the walk when no APB-slave records are
 * requested.
 */

int ambapp_scan(uint32_t ioarea, uint8_t vendor, uint16_t device,
		uint32_t flags, struct ambapp_dev *devs, uint32_t max);


/**
 * @brief resolve the name of a plug and play vendor
 * @param vendor: vendor identification
 * @return the vendor name, or NULL for an unknown vendor
 */

const char *ambapp_vendor_str(uint8_t vendor);


/**
 * @brief resolve the name of a Gaisler plug and play device
 * @param vendor: vendor identification
 * @param device: device identification
 * @return the device name, or NULL for an unknown or non-Gaisler device
 */

const char *ambapp_id_str(uint8_t vendor, uint16_t device);


#endif /* AMBAPP_H */
