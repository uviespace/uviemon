/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/iommu.c
 *
 * @brief iommu command
 *
 * The 'iommu' verb of the console command line interface: report and
 * control the GRIOMMU I/O memory management unit. The core is located
 * through the AMBA plug and play report of the target (the GR740 is the
 * only carrier) as an AHB slave; the register layout and the field
 * positions follow the GRIOMMU chapter of the GR740 user's manual.
 *
 * The access size fields (CSIZE, ISIZE) are decoded as 32 bits times
 * 2^field, and the APV cacheable mask as the leading bits of the 32-bit
 * address space. The APV builder, decoder and access setters and the
 * page table builder, lookup and modifier follow the GRIOMMU chapter of
 * the manual; the cache subcommands dispatch their arity reports but
 * have no body.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <target.h>


#define GRIOMMU_CAP0		0x00

#define GRIOMMU_CAP1		0x04

#define GRIOMMU_CAP2		0x08

#define GRIOMMU_CTRL		0x10

#define GRIOMMU_FLUSH		0x14

#define GRIOMMU_STATUS		0x18

#define GRIOMMU_AHBFAS		0x20

#define GRIOMMU_MSTCFG(n)	(0x40 + (n) * 4)

#define GRIOMMU_GRPCTRL(n)	(0x80 + (n) * 4)

#define GRIOMMU_ASMPCTRL(n)	(0x100 + (n) * 4)

#define GRIOMMU_DIAGCTRL	0xc0

#define GRIOMMU_DIAGD(n)	(0xc4 + (n) * 4)

#define GRIOMMU_DIAGT		0xe4

#define GRIOMMU_DERRI		0xe8

#define GRIOMMU_TERRI		0xec

#define GRIOMMU_MST_MAX		16

#define GRIOMMU_GRP_MAX		16

#define GRIOMMU_DIAG_WORDS	8

#define GRIOMMU_CAP0_APV	0x80000000

#define GRIOMMU_CAP0_CACHE	0x40000000

#define GRIOMMU_CAP0_GSA	0x20000000

#define GRIOMMU_CAP0_NARB	0x00f00000

#define GRIOMMU_CAP0_CS		0x00080000

#define GRIOMMU_CAP0_FT		0x00060000

#define GRIOMMU_CAP0_ST		0x00010000

#define GRIOMMU_CAP0_IOMMU	0x00008000

#define GRIOMMU_CAP0_TLB	0x00004000

#define GRIOMMU_CAP0_TGSA	0x00002000

#define GRIOMMU_CAP0_MB		0x00000100

#define GRIOMMU_CAP0_GRPS	0x000000f0

#define GRIOMMU_CAP0_MSTS	0x0000000f

#define GRIOMMU_CAP1_CADDR	0xfff00000

#define GRIOMMU_CAP1_CMASK	0x000f0000

#define GRIOMMU_CAP1_CTAGBITS	0x0000ff00

#define GRIOMMU_CAP1_CSIZE	0x000000e0

#define GRIOMMU_CAP1_CLINES	0x0000001f

#define GRIOMMU_CAP2_TMASK	0xff000000

#define GRIOMMU_CAP2_TTAGBITS	0x0000ff00

#define GRIOMMU_CAP2_ISIZE	0x000000e0

#define GRIOMMU_CAP2_TLBENT	0x0000001f

#define GRIOMMU_CTRL_PGSZ	0x001c0000

#define GRIOMMU_CTRL_LB		0x00020000

#define GRIOMMU_CTRL_ITR	0x0000f000

#define GRIOMMU_CTRL_SIV	0x00000400

#define GRIOMMU_CTRL_HPROT_BUFF	0x00000100

#define GRIOMMU_CTRL_HPROT_CACHE	0x00000200

#define GRIOMMU_CTRL_AU		0x00000080

#define GRIOMMU_CTRL_WP		0x00000040

#define GRIOMMU_CTRL_DM		0x00000020

#define GRIOMMU_CTRL_GS		0x00000010

#define GRIOMMU_CTRL_CE		0x00000008

#define GRIOMMU_CTRL_PM		0x00000006

#define GRIOMMU_CTRL_EN		0x00000001

#define GRIOMMU_FLUSH_F		0x00000001

#define GRIOMMU_DIAGCTRL_DA	0x80000000

#define GRIOMMU_DIAGCTRL_RW	0x40000000

#define GRIOMMU_DIAGCTRL_DP	0x00200000

#define GRIOMMU_DIAGCTRL_TP	0x00100000

#define GRIOMMU_DIAGCTRL_SETADDR	0x0007ffff

#define GRIOMMU_DIAGT_V		0x00000001

#define GRIOMMU_STATUS_PE	0x00000020

#define GRIOMMU_STATUS_DE	0x00000010

#define GRIOMMU_STATUS_FC	0x00000008

#define GRIOMMU_STATUS_FL	0x00000004

#define GRIOMMU_STATUS_AD	0x00000002

#define GRIOMMU_STATUS_TE	0x00000001

#define GRIOMMU_AHBFAS_FW	0x00000010

#define GRIOMMU_AHBFAS_MST	0x0000000f

#define GRIOMMU_GRPCTRL_BASE	0xfffffff0

#define GRIOMMU_GRPCTRL_P	0x00000002

#define GRIOMMU_GRPCTRL_AG	0x00000001

#define GRIOMMU_MSTCFG_BS	0x00000010

#define GRIOMMU_MSTCFG_GROUP	0x0000000f

#define GRIOMMU_ASMP_FC		0x00040000

#define GRIOMMU_ASMP_SC		0x00020000

#define GRIOMMU_ASMP_MC		0x00010000


typedef void (*iommu_handler)(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);

struct iommu_leaf {
	const char *name;
	uint32_t min;
	uint32_t max;
	const char *args;
	iommu_handler handler;
};


static void iommu_cache_addr(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_cache_errinj(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_cache_flush(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_cache_show(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_cache_write(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_apv_allow(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_apv_build(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_apv_decode(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_apv_deny(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_pt_build(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_pt_lookup(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);
static void iommu_pt_modify(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH]);


static const struct iommu_leaf iommu_apv_leaves[] = {
	{"allow",  3, 3, "iommu allow base start stop ?iommu#?",
	 iommu_apv_allow},
	{"build",  2, 2, "iommu apv build base prot", iommu_apv_build},
	{"decode", 1, 1, "iommu apv decode base", iommu_apv_decode},
	{"deny",   3, 3, "iommu apv deny base start stop", iommu_apv_deny},
	{NULL,      0, 0, NULL, NULL}
};

static const struct iommu_leaf iommu_cache_leaves[] = {
	{"addr",   2, 2, "iommu cache addr address grp", iommu_cache_addr},
	{"errinj", 2, 3, "iommu cache errinj addr dt ?byte?",
	 iommu_cache_errinj},
	{"flush",  0, 0, "iommu cache flush", iommu_cache_flush},
	{"show",   1, 2, "iommu cache show line ?count?", iommu_cache_show},
	{"write",  3, UINT32_MAX, "iommu cache write addr data0 ... dataN tag",
	 iommu_cache_write},
	{NULL,      0, 0, NULL, NULL}
};

static const struct iommu_leaf iommu_pagetable_leaves[] = {
	{"build",  3, 3, "iommu pagetable build base writable valid",
	 iommu_pt_build},
	{"lookup", 2, 2, "iommu pagetable lookup base ioaddr",
	 iommu_pt_lookup},
	{"modify", 5, 5, "iommu pagetable modify base ioaddr phyaddr "
	 "writable valid", iommu_pt_modify},
	{NULL,      0, 0, NULL, NULL}
};

static const char * const iommu_apv_subs[] = {
	"allow", "build", "decode", "deny"
};

static const char * const iommu_cache_subs[] = {
	"addr", "errinj", "flush", "show", "write"
};

static const char * const iommu_pagetable_subs[] = {
	"build", "lookup", "modify"
};


static bool iommu_parse_name(const char *name, uint32_t *index)
{
	unsigned long num;

	char *end;

	const char *p;


	if (strncmp(name, "iommu", 5) != 0)
		return false;

	p = name + 5;
	if ((*p) == '\0')
		return false;

	num = strtoul(p, &end, 10);

	if ((*end) != '\0')
		return false;

	(*index) = (uint32_t)num;

	return true;
}


static void iommu_take_selector(int *argc, char (*argv)[MAX_PARAM_LENGTH], uint32_t *index)
{
	if ((*argc) <= 0)
		return;

	if (!iommu_parse_name(argv[(*argc) - 1], index))
		return;

	(*argc)--;
}


static bool iommu_find(uint32_t wanted, struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t seen;
	uint32_t count;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	seen = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_GRIOMMU)
			continue;

		if (devs[i].type != AMBAPP_VISIT_AHBSLAVE)
			continue;

		if (devs[i].bar[0].start == 0)
			continue;

		if (seen == wanted) {
			(*dev) = devs[i];

			return true;
		}

		seen++;
	}

	return false;
}


static bool iommu_require(uint32_t index, struct ambapp_dev *dev)
{
	if (iommu_find(index, dev))
		return true;

	printf("  Device not found!\n");

	return false;
}


static const char *iommu_avail(uint32_t bit)
{
	if (bit)
		return "Available";

	return "Not available";
}


static const char *iommu_set(uint32_t bit)
{
	if (bit)
		return "set";

	return "NOT set";
}


static const char *iommu_yes(uint32_t bit)
{
	if (bit)
		return "Yes";

	return "No";
}


static uint32_t iommu_acsz(uint32_t field)
{
	return 32u << field;
}


static uint32_t iommu_cmask(uint32_t field)
{
	if (field == 0 || field > 31)
		return 0;

	return ~((1u << (32 - field)) - 1);
}


static void iommu_info(uint32_t base)
{
	uint32_t cap0;
	uint32_t cap1;
	uint32_t cap2;
	uint32_t caddr;
	uint32_t cmask;
	uint32_t masters;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	cap1 = ioread32(base + GRIOMMU_CAP1);
	cap2 = ioread32(base + GRIOMMU_CAP2);

	caddr = (cap1 & GRIOMMU_CAP1_CADDR) >> 20;
	cmask = iommu_cmask((cap1 & GRIOMMU_CAP1_CMASK) >> 16);

	printf("  Current GRIOMMU configuration:\n");
	printf("  \n");
	printf("  Access Protection Vector (APV): %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_APV));
	printf("  Access size used for APV memory accesses: %u bits\n",
	       iommu_acsz((cap1 & GRIOMMU_CAP1_CSIZE) >> 5));
	printf("  APV cache: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_CACHE));
	printf("  APV group-set-addressing: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_GSA));
	printf("  APV Cachable address / mask: 0x%08x / 0x%08x\n", caddr, cmask);
	printf("  APV cached area: 0x%08x - 0x%08x\n", caddr & cmask, (caddr | ~cmask) + 1);
	printf("  APV cache line size: %u bytes\n",
	       iommu_acsz((cap1 & GRIOMMU_CAP1_CSIZE) >> 5) / 8);
	printf("  Number of bits in APV cache tag: %u\n", (cap1 & GRIOMMU_CAP1_CTAGBITS) >> 8);
	printf("  Number of APV cache lines: %u\n", 1u << (cap1 & GRIOMMU_CAP1_CLINES));
	printf("  Fault-tolerance: %s\n", iommu_yes(cap0 & GRIOMMU_CAP0_FT));
	printf("  \n");
	printf("  Core statistics: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_ST));
	printf("  \n");
	printf("  IOMMU functionality: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_IOMMU));
	printf("  Access size used for IOMMU memory accesses: %u bits\n",
	       iommu_acsz((cap2 & GRIOMMU_CAP2_ISIZE) >> 5));
	printf("  IOMMU Translation mask: 0x%08x\n", ((cap2 & GRIOMMU_CAP2_TMASK) >> 24) << 24);
	printf("  IOMMU TLB: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_TLB));
	printf("  TLB group-set-addressing: %s\n", iommu_avail(cap0 & GRIOMMU_CAP0_TGSA));
	printf("  TLB entry size: %u bytes\n", iommu_acsz((cap2 & GRIOMMU_CAP2_ISIZE) >> 5) / 8);
	printf("  Number of bits in TLB tag: %u\n", (cap2 & GRIOMMU_CAP2_TTAGBITS) >> 8);
	printf("  Number of TLB entries: %u\n", 1u << (cap2 & GRIOMMU_CAP2_TLBENT));
	printf("  Fault-tolerance: %s\n", iommu_yes(cap0 & GRIOMMU_CAP0_FT));
	printf("  \n");
	printf("  Page size: Dynamic between 4 - 512 KiB\n");
	printf("  Number of ASMP register blocks: %u\n", (cap0 & GRIOMMU_CAP0_NARB) >> 20);

	if (cap0 & GRIOMMU_CAP0_MB)
		masters = 2;
	else
		masters = 1;

	printf("  Number of AHB master interfaces: %u\n", masters);
	printf("  Number of supported groups: %u\n", ((cap0 & GRIOMMU_CAP0_GRPS) >> 4) + 1);
	printf("  Number of supported masters: %u\n", (cap0 & GRIOMMU_CAP0_MSTS) + 1);
}


static void iommu_group_one(uint32_t base, uint32_t grp, const char *pfx)
{
	uint32_t reg;


	reg = ioread32(base + GRIOMMU_GRPCTRL(grp));

	printf("%sGroup %02u, Base: 0x%08x, Passthrough:  %s, Active:  %s\n",
	       pfx, grp, reg & GRIOMMU_GRPCTRL_BASE,
	       iommu_yes(reg & GRIOMMU_GRPCTRL_P),
	       iommu_yes(reg & GRIOMMU_GRPCTRL_AG));
}


static void iommu_group_all(uint32_t base)
{
	uint32_t i;
	uint32_t cap0;
	uint32_t count;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	count = ((cap0 & GRIOMMU_CAP0_GRPS) >> 4) + 1;

	for (i = 0; i < count; i++)
		iommu_group_one(base, i, "  ");
}


static void iommu_mstmap_one(uint32_t base, uint32_t mst)
{
	uint32_t reg;


	reg = ioread32(base + GRIOMMU_MSTCFG(mst));

	printf("  Master %02u is mapped to group %02u\n", mst, reg & GRIOMMU_MSTCFG_GROUP);
}


static void iommu_mstmap_all(uint32_t base)
{
	uint32_t i;
	uint32_t cap0;
	uint32_t count;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	count = (cap0 & GRIOMMU_CAP0_MSTS) + 1;

	for (i = 0; i < count; i++)
		iommu_mstmap_one(base, i);
}


static void iommu_mstbmap_one(uint32_t base, uint32_t mst)
{
	uint32_t reg;


	reg = ioread32(base + GRIOMMU_MSTCFG(mst));

	printf("  Master %02u is mapped to AHB interface %02u\n",
	       mst, (reg & GRIOMMU_MSTCFG_BS) >> 4);
}


static void iommu_mstbmap_all(uint32_t base)
{
	uint32_t i;
	uint32_t cap0;
	uint32_t count;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	count = (cap0 & GRIOMMU_CAP0_MSTS) + 1;

	for (i = 0; i < count; i++)
		iommu_mstbmap_one(base, i);
}


static void iommu_status(uint32_t base)
{
	uint32_t i;
	uint32_t cap0;
	uint32_t ctrl;
	uint32_t narb;
	uint32_t ngrp;
	uint32_t nmst;
	uint32_t faddr;
	uint32_t range;
	uint32_t status;

	const char *buff;
	const char *text;
	const char *cache;

	uint32_t bus[GRIOMMU_MST_MAX];
	uint32_t grp[GRIOMMU_MST_MAX];

	static const char * const pgsz[] = {
		"4 KiB", "8 KiB", "16 KiB", "32 KiB",
		"64 KiB", "128 KiB", "256 KiB", "512 KiB"
	};


	cap0 = ioread32(base + GRIOMMU_CAP0);
	nmst = (cap0 & GRIOMMU_CAP0_MSTS) + 1;
	ngrp = ((cap0 & GRIOMMU_CAP0_GRPS) >> 4) + 1;
	narb = (cap0 & GRIOMMU_CAP0_NARB) >> 20;

	ctrl   = ioread32(base + GRIOMMU_CTRL);
	status = ioread32(base + GRIOMMU_STATUS);
	ioread32(base + GRIOMMU_STATUS);

	if (status & (GRIOMMU_STATUS_AD | GRIOMMU_STATUS_TE))
		faddr = ioread32(base + GRIOMMU_AHBFAS);
	else
		faddr = 0;

	for (i = 0; i < nmst; i++)
		grp[i] = ioread32(base + GRIOMMU_MSTCFG(i));

	for (i = 0; i < nmst; i++)
		bus[i] = ioread32(base + GRIOMMU_MSTCFG(i));

	printf("  \n");
	printf("   Control register (0x%08x):\n", ctrl);
	printf("      Page size: %s\n", pgsz[(ctrl & GRIOMMU_CTRL_PGSZ) >> 18]);

	if (ctrl & GRIOMMU_CTRL_LB)
		text = "Second AHB I/F";
	else
		text = "First AHB I/F";

	printf("      Lookup bus: %s\n", text);
	printf("      IO bus SPLIT responses: Not enabled, core inserts waitstates\n");

	if (ctrl & GRIOMMU_CTRL_ITR)
		range = 16u << ((ctrl & GRIOMMU_CTRL_ITR) >> 12);
	else
		range = 0u;

	printf("      IOMMU Translation Range: %u MiB\n", range);
	printf("      Save Invalid IOPTE: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_SIV));

	if (ctrl & GRIOMMU_CTRL_HPROT_CACHE)
		cache = "yes";
	else
		cache = "no";

	if (ctrl & GRIOMMU_CTRL_HPROT_BUFF)
		buff = "yes";
	else
		buff = "no";

	printf("      HPROT setting: cacheable: %s, bufferable: %s\n", cache, buff);
	printf("      Automatic Update: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_AU));
	printf("      Write Protect only: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_WP));
	printf("      Diagnostic Mode: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_DM));
	printf("      Group-Set addressing: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_GS));
	printf("      Cache Enable: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_CE));

	if (ctrl & GRIOMMU_CTRL_PM)
		text = "IOMMU";
	else
		text = "APV";

	printf("      Protection Mode: %s\n", text);
	printf("      Enabled: %s\n", iommu_set(ctrl & GRIOMMU_CTRL_EN));
	printf("  \n");
	printf("  Status register (0x%08x):\n", status);
	printf("      Parity Error: %s\n", iommu_set(status & GRIOMMU_STATUS_PE));
	printf("      Diagnostic Mode enabled: %s\n", iommu_set(status & GRIOMMU_STATUS_DE));
	printf("      Flush Completed: %s\n", iommu_set(status & GRIOMMU_STATUS_FC));
	printf("      Flush in progress: %s\n", iommu_set(status & GRIOMMU_STATUS_FL));
	printf("      Access Denied : %s\n", iommu_set(status & GRIOMMU_STATUS_AD));
	printf("      Translation Error: %s\n", iommu_set(status & GRIOMMU_STATUS_TE));
	printf("\n");
	printf("  \n");
	printf("  Failing access register (0x%08x):\n", faddr);
	printf("      Failing address (bits 31:5 valid): 0x%08x\n", faddr & ~0x1f);

	if (faddr & GRIOMMU_AHBFAS_FW)
		text = "write";
	else
		text = "read";

	printf("      Failing access was %s operation\n", text);
	printf("      Failing access originated from master: %u\n", faddr & GRIOMMU_AHBFAS_MST);
	printf("  \n");
	printf("  Core has support for %u masters, current master->group assignment:\n", nmst);

	for (i = 0; i < nmst; i++) {
		printf("      Master %02u is mapped to group %02u\n",
		       i, grp[i] & GRIOMMU_MSTCFG_GROUP);
	}

	printf("  \n");

	if (cap0 & GRIOMMU_CAP0_MB) {
		printf("  Core has support for multiple AHB master interfaces, "
		       "current master->bus assignment:\n");

		for (i = 0; i < nmst; i++) {
			printf("      Master %02u is mapped to AHB master "
			       "interface %u\n", i,
			       (bus[i] & GRIOMMU_MSTCFG_BS) >> 4);
		}

		printf("  \n");
	}

	printf("  Core has support for %u groups, current configuration:\n", ngrp);

	for (i = 0; i < ngrp; i++)
		iommu_group_one(base, i, "      ");

	printf("  \n");

	for (i = 0; i < narb; i++) {
		uint32_t g;
		uint32_t asmp;
		uint32_t wgrp;


		asmp = ioread32(base + GRIOMMU_ASMPCTRL(i));
		wgrp = asmp & 0xffff;

		printf("  ASMP Register block %u access control:\n", i + 1);

		if (asmp & GRIOMMU_ASMP_FC)
			text = "Access granted";
		else
			text = "Access denied";

		printf("      Flush register:  %s\n", text);

		if (asmp & GRIOMMU_ASMP_SC)
			text = "Access granted";
		else
			text = "Access denied";

		printf("      Status register: %s\n", text);

		if (asmp & GRIOMMU_ASMP_MC)
			text = "Access granted";
		else
			text = "Access denied";

		printf("      Mask register: %s\n", text);
		printf("      Writable group control registers:\n");

		for (g = 0; g < GRIOMMU_GRP_MAX; g++) {
			if (wgrp & (1u << g))
				printf("      Group %u\n", g);
		}

		printf("\n");
	}
}


static uint32_t iommu_pgsz(uint32_t ctrl)
{
	return (ctrl & GRIOMMU_CTRL_PGSZ) >> 18;
}


static uint32_t iommu_itr(uint32_t ctrl)
{
	return (ctrl & GRIOMMU_CTRL_ITR) >> 12;
}


static uint32_t iommu_apv_bytes(uint32_t pgsz)
{
	return 1u << (17 - pgsz);
}


static uint32_t iommu_apv_pages(uint32_t pgsz)
{
	return 1u << (20 - pgsz);
}


static void iommu_apv_flush(uint32_t base, uint32_t ctrl)
{
	if (ctrl & GRIOMMU_CTRL_CE)
		iowrite32(base + GRIOMMU_FLUSH, GRIOMMU_FLUSH_F);
}


static void iommu_apv_build(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t addr;
	uint32_t cap0;
	uint32_t ctrl;
	uint32_t pgsz;
	uint32_t prot;
	uint32_t words;

	uint32_t *data;


	(void)argc;

	cap0 = ioread32(base + GRIOMMU_CAP0);
	if (!(cap0 & GRIOMMU_CAP0_APV)) {
		printf("  Core does not support APV!\n");

		return;
	}

	addr = parse_parameter(argv[0]);
	prot = parse_parameter(argv[1]);

	ctrl = ioread32(base + GRIOMMU_CTRL);
	pgsz = iommu_pgsz(ctrl);
	words = iommu_apv_bytes(pgsz) / 4;

	data = malloc(words * 4);
	if (!data) {
		printf("  Memory allocation failure\n");

		return;
	}

	for (i = 0; i < words; i++) {
		if (prot)
			data[i] = 0xffffffff;
		else
			data[i] = 0;
	}

	iowrite32_buffer(addr, data, (uint16_t)words);
	free(data);

	iommu_apv_flush(base, ctrl);

	printf("  Wrote APV with all bits set to %u to start address 0x%08x.\n", prot, addr);
}


static void iommu_apv_decode(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t bit;
	uint32_t run;
	uint32_t addr;
	uint32_t cap0;
	uint32_t ctrl;
	uint32_t page;
	uint32_t pgsz;
	uint32_t pages;
	uint32_t shift;
	uint32_t value;

	const char *state;

	uint32_t *data;


	(void)argc;

	cap0 = ioread32(base + GRIOMMU_CAP0);
	if (!(cap0 & GRIOMMU_CAP0_APV)) {
		printf("  Core does not support APV!\n");

		return;
	}

	addr = parse_parameter(argv[0]);

	ctrl = ioread32(base + GRIOMMU_CTRL);
	pgsz = iommu_pgsz(ctrl);
	pages = iommu_apv_pages(pgsz);
	shift = 12 + pgsz;

	data = malloc(pages / 8);
	if (!data) {
		printf("  Memory allocation failure\n");

		return;
	}

	ioread32_buffer(addr, data, (uint16_t)(pages / 32));

	printf("  Decode of APV @ 0x%08x:\n", addr);

	run = 0;
	value = (data[0] >> 31) & 1;

	for (page = 1; page < pages; page++) {
		bit = (data[page / 32] >> (31 - (page % 32))) & 1;
		if (bit == value)
			continue;

		if (value)
			state = "denied";
		else
			state = "allowed";

		printf("      0x%08x - 0x%08x: %s\n", run << shift, (page << shift) - 1, state);

		run = page;
		value = bit;
	}

	if (value)
		state = "denied";
	else
		state = "allowed";

	printf("      0x%08x - 0x%08x: %s\n",
	       run << shift, ((pages - 1) << shift) | ((1u << shift) - 1),
	       state);

	free(data);
}


static void iommu_apv_update(uint32_t base, uint32_t addr, uint32_t start, uint32_t stop, bool deny)
{
	uint32_t i;
	uint32_t cap0;
	uint32_t ctrl;
	uint32_t last;
	uint32_t page;
	uint32_t pgsz;
	uint32_t first;
	uint32_t shift;
	uint32_t words;

	const char *action;

	uint32_t *data;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	if (!(cap0 & GRIOMMU_CAP0_APV)) {
		printf("  Core does not support APV!\n");

		return;
	}

	if (start > stop) {
		printf("  Illegal range: 0x%08x to 0x%08x\n", start, stop);

		return;
	}

	ctrl = ioread32(base + GRIOMMU_CTRL);
	pgsz = iommu_pgsz(ctrl);
	shift = 12 + pgsz;
	first = (start >> shift) / 32;
	last = (stop >> shift) / 32;
	words = last - first + 1;

	data = malloc(words * 4);
	if (!data) {
		printf("  Memory allocation failure\n");

		return;
	}

	ioread32_buffer(addr + first * 4, data, (uint16_t)words);

	for (page = start >> shift; page <= (stop >> shift); page++) {
		i = (page / 32) - first;

		if (deny)
			data[i] |= 1u << (31 - (page % 32));
		else
			data[i] &= ~(1u << (31 - (page % 32)));
	}

	iowrite32_buffer(addr + first * 4, data, (uint16_t)words);
	free(data);

	iommu_apv_flush(base, ctrl);

	if (deny)
		action = "deny";
	else
		action = "allow";

	printf("  Modified vector at 0x%08x to %s accesses to the range "
	       "0x%08x - 0x%08x (page %u to %u)\n", addr, action, start,
	       stop, start >> shift, stop >> shift);
}


static void iommu_apv_allow(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t addr;
	uint32_t stop;
	uint32_t start;


	(void)argc;

	addr  = parse_parameter(argv[0]);
	start = parse_parameter(argv[1]);
	stop  = parse_parameter(argv[2]);

	iommu_apv_update(base, addr, start, stop, false);
}


static void iommu_apv_deny(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t addr;
	uint32_t stop;
	uint32_t start;


	(void)argc;

	addr  = parse_parameter(argv[0]);
	start = parse_parameter(argv[1]);
	stop  = parse_parameter(argv[2]);

	iommu_apv_update(base, addr, start, stop, true);
}


static int iommu_pt_start(uint32_t base, uint32_t *itr, uint32_t *pgsz)
{
	uint32_t cap0;
	uint32_t ctrl;


	cap0 = ioread32(base + GRIOMMU_CAP0);
	if (!(cap0 & GRIOMMU_CAP0_IOMMU)) {
		printf("  Core does not support IOMMU protection\n");

		return -1;
	}

	ctrl = ioread32(base + GRIOMMU_CTRL);

	(*itr)  = iommu_itr(ctrl);
	(*pgsz) = iommu_pgsz(ctrl);

	printf("  Using ITR = 0x%x read from control register\n", (*itr));
	printf("  \n");

	return 0;
}


static bool iommu_pt_match(uint32_t base, uint32_t ioaddr, uint32_t itr)
{
	uint32_t mask;


	mask = GRIOMMU_CAP2_TMASK << itr;
	if ((ioaddr & mask) != (ioread32(base + GRIOMMU_CAP2) & mask)) {
		printf("  IO address does not match TMASK\n");

		return false;
	}

	return true;
}


static uint32_t iommu_pt_index(uint32_t ioaddr, uint32_t itr, uint32_t pgsz)
{
	return (ioaddr >> (12 + pgsz)) & ((1u << (12 + itr - pgsz)) - 1);
}


static void iommu_pt_show(uint32_t ioaddr, uint32_t pte, uint32_t pgsz)
{
	uint32_t phys;
	uint32_t ppage;
	uint32_t shift;

	const char *valid;
	const char *access;


	ppage = (pte >> 8) & 0xffffff;
	shift = 12 + pgsz;
	phys = ((ppage & ~((1u << pgsz) - 1)) << 12) | (ioaddr & ((1u << shift) - 1));

	printf("  IOPTE for IO address 0x%08x:\n", ioaddr);
	printf("    PPAGE: 0x%06x\n", ppage);
	printf("    C:     %u\n", (pte >> 7) & 1);
	printf("    W:     %u\n", (pte >> 2) & 1);
	printf("    V:     %u\n", (pte >> 1) & 1);

	if (pte & 0x2)
		valid = "Valid";
	else
		valid = "Invalid";

	if (pte & 0x4)
		access = "writeable";
	else
		access = "write protected";

	printf("   %s, %s, IOPTE mapping 0x%08x to 0x%08x\n", valid, access, ioaddr, phys);
}


static void iommu_pt_write(uint32_t addr, uint32_t *data, uint32_t words)
{
	uint32_t chunk;


	while (words > 0) {
		if (words > 0xffff)
			chunk = 0xffff;
		else
			chunk = words;

		iowrite32_buffer(addr, data, (uint16_t)chunk);

		addr  += chunk * 4;
		data  += chunk;
		words -= chunk;
	}
}


static void iommu_pt_build(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t pte;
	uint32_t addr;
	uint32_t itr;
	uint32_t pgsz;
	uint32_t valid;
	uint32_t entries;
	uint32_t writable;

	const char *text;

	uint32_t *data;


	(void)argc;

	if (iommu_pt_start(base, &itr, &pgsz) < 0)
		return;

	addr = parse_parameter(argv[0]);

	if (parse_parameter(argv[1]))
		writable = 0x4;
	else
		writable = 0;

	if (parse_parameter(argv[2]))
		valid = 0x2;
	else
		valid = 0;

	pte = writable | valid;
	entries = (4096u << itr) >> pgsz;

	data = malloc(entries * 4);
	if (!data) {
		printf("  Out of memory (mem allocation failed)\n");

		return;
	}

	for (i = 0; i < entries; i++)
		data[i] = ((i << pgsz) << 8) | pte;

	iommu_pt_write(addr, data, entries);
	free(data);

	if (valid)
		text = "valid";
	else
		text = "invalid";

	printf("  Wrote %u KiB page table with %s IOPTEs to address 0x%08x\n",
	       (entries * 4) >> 10, text, addr);
}


static void iommu_pt_lookup(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t itr;
	uint32_t pte;
	uint32_t addr;
	uint32_t pgsz;
	uint32_t index;
	uint32_t ioaddr;


	(void)argc;

	if (iommu_pt_start(base, &itr, &pgsz) < 0)
		return;

	addr   = parse_parameter(argv[0]);
	ioaddr = parse_parameter(argv[1]);
	if (!iommu_pt_match(base, ioaddr, itr))
		return;

	index = iommu_pt_index(ioaddr, itr, pgsz);
	pte = ioread32(addr + index * 4);

	printf("  Read IOPTE from address 0x%08x\n", addr + index * 4);
	printf("  \n");

	iommu_pt_show(ioaddr, pte, pgsz);
}


static void iommu_pt_modify(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t itr;
	uint32_t pte;
	uint32_t addr;
	uint32_t pgsz;
	uint32_t index;
	uint32_t valid;
	uint32_t vflag;
	uint32_t wflag;
	uint32_t ioaddr;
	uint32_t phyaddr;
	uint32_t writable;


	(void)argc;

	if (iommu_pt_start(base, &itr, &pgsz) < 0)
		return;

	addr     = parse_parameter(argv[0]);
	ioaddr   = parse_parameter(argv[1]);
	phyaddr  = parse_parameter(argv[2]);
	writable = parse_parameter(argv[3]);
	valid    = parse_parameter(argv[4]);

	if (!iommu_pt_match(base, ioaddr, itr))
		return;

	index = iommu_pt_index(ioaddr, itr, pgsz);

	if (writable)
		wflag = 0x4;
	else
		wflag = 0;

	if (valid)
		vflag = 0x2;
	else
		vflag = 0;

	pte = (((phyaddr >> 12) & ~((1u << pgsz) - 1)) << 8) | wflag | vflag;

	iowrite32(addr + index * 4, pte);

	iommu_pt_show(ioaddr, pte, pgsz);
}


static uint32_t iommu_csize(uint32_t cap1)
{
	return (cap1 & GRIOMMU_CAP1_CSIZE) >> 5;
}


static uint32_t iommu_lines(uint32_t cap1)
{
	return 1u << (cap1 & GRIOMMU_CAP1_CLINES);
}


static uint32_t iommu_words(uint32_t cap1)
{
	uint32_t words;


	words = 1u << iommu_csize(cap1);
	if (words > GRIOMMU_DIAG_WORDS)
		words = GRIOMMU_DIAG_WORDS;

	return words;
}


static uint32_t iommu_tagmask(uint32_t cap1)
{
	uint32_t bits;


	bits = (cap1 & GRIOMMU_CAP1_CTAGBITS) >> 8;
	if (bits >= 32)
		return 0xffffffff;

	return (1u << bits) - 1;
}


static bool iommu_cache_diag(uint32_t base, uint32_t setaddr, bool read)
{
	int timeout;

	uint32_t ctrl;


	ctrl = ioread32(base + GRIOMMU_DIAGCTRL);
	ctrl &= GRIOMMU_DIAGCTRL_DP | GRIOMMU_DIAGCTRL_TP;
	ctrl |= setaddr & GRIOMMU_DIAGCTRL_SETADDR;

	if (read)
		ctrl |= GRIOMMU_DIAGCTRL_RW;

	ctrl |= GRIOMMU_DIAGCTRL_DA;
	iowrite32(base + GRIOMMU_DIAGCTRL, ctrl);

	timeout = 1000;
	do {
		ctrl = ioread32(base + GRIOMMU_DIAGCTRL);

		if (timeout-- <= 0)
			return false;
	} while (ctrl & GRIOMMU_DIAGCTRL_DA);

	return true;
}


static bool iommu_diag_enter(uint32_t base)
{
	uint32_t ctrl;


	ctrl = ioread32(base + GRIOMMU_CTRL);
	if (ctrl & GRIOMMU_CTRL_DM)
		return false;

	iowrite32(base + GRIOMMU_CTRL, ctrl | GRIOMMU_CTRL_DM);

	return true;
}


static void iommu_diag_leave(uint32_t base)
{
	uint32_t ctrl;


	ctrl = ioread32(base + GRIOMMU_CTRL);
	iowrite32(base + GRIOMMU_CTRL, ctrl & ~GRIOMMU_CTRL_DM);
}


static void iommu_cache_addr(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t bit;
	uint32_t end;
	uint32_t grp;
	uint32_t set;
	uint32_t tag;
	uint32_t addr;
	uint32_t cap0;
	uint32_t cap1;
	uint32_t ctrl;
	uint32_t mask;
	uint32_t pgsz;
	uint32_t word;
	uint32_t caddr;
	uint32_t cmask;
	uint32_t lines;
	uint32_t shift;
	uint32_t start;
	uint32_t value;
	uint32_t expected;

	bool entered;

	const char *state;


	(void)argc;

	cap0 = ioread32(base + GRIOMMU_CAP0);
	if (!(cap0 & GRIOMMU_CAP0_CACHE)) {
		printf("  Core does not support APV cache!\n");

		return;
	}

	addr = parse_parameter(argv[0]);
	grp  = parse_parameter(argv[1]);

	cap1 = ioread32(base + GRIOMMU_CAP1);
	ctrl = ioread32(base + GRIOMMU_CTRL);

	printf("  Looking in cache for address 0x%08x cached for group %u\n", addr, grp);

	if (ctrl & GRIOMMU_CTRL_GS) {
		printf("  Group-set addressing is enabled. The cache addr "
		       "command cannot be used in this mode.\n");

		return;
	}

	caddr = (cap1 & GRIOMMU_CAP1_CADDR) >> 20;
	cmask = iommu_cmask((cap1 & GRIOMMU_CAP1_CMASK) >> 16);
	start = caddr & cmask;
	end   = (caddr | ~cmask) + 1;
	if (addr < start || addr >= end) {
		printf("  Specified address is not within cached address range\n");

		return;
	}

	pgsz = iommu_pgsz(ctrl);
	shift = 12 + pgsz;
	lines = iommu_lines(cap1);
	set = (addr >> (19 + pgsz)) & (lines - 1);
	expected = (grp << 8) | (((addr >> (24 + pgsz)) & 0x7f) << 1) | 1;

	printf("  Page address: 0x%08x, set address: 0x%08x, expected tag: "
	       "0x%05x\n", addr & ~((1u << shift) - 1), set, expected);
	printf("  Performing diagnostic access...\n");
	printf("  \n");

	entered = iommu_diag_enter(base);

	if (!iommu_cache_diag(base, set, true)) {
		if (entered)
			iommu_diag_leave(base);

		return;
	}

	tag = ioread32(base + GRIOMMU_DIAGT);
	if (!(tag & GRIOMMU_DIAGT_V)) {
		printf("  Tag valid bit is not set.\n");
		printf("  Cache does not contain valid data for address 0x%08x\n", addr);

		if (entered)
			iommu_diag_leave(base);

		return;
	}

	mask = iommu_tagmask(cap1);
	if ((tag & mask) != expected) {
		printf("  Tag mismatch (0x%05x)\n", tag);
		printf("  Cache does not contain valid data for address 0x%08x\n", addr);

		if (entered)
			iommu_diag_leave(base);

		return;
	}

	bit = (addr >> shift) & 0x7f;
	word = bit / 32;
	value = (ioread32(base + GRIOMMU_DIAGD(word)) >> (bit % 32)) & 1;

	if (entered)
		iommu_diag_leave(base);

	printf("  Protection bit is bit %u in cache line (counting from LSb index 0)\n", bit);
	printf("  Protection bit is in cache line word %u, bit %u (diag. cache "
	       "data register %u)\n", word, bit % 32, word);

	if (value)
		state = "protected";
	else
		state = "not protected";

	printf("  Protection bit for address 0x%08x is %u (page is %s)\n", addr, value, state);
}


static void iommu_cache_errinj(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t reg;
	uint32_t addr;
	uint32_t byte;
	uint32_t cap1;
	uint32_t bytes;
	uint32_t csize;
	uint32_t tagbits;

	bool tag;
	bool entered;

	const char *ram;
	const char *kind;


	cap1 = ioread32(base + GRIOMMU_CAP1);
	csize = iommu_csize(cap1);
	tagbits = (cap1 & GRIOMMU_CAP1_CTAGBITS) >> 8;

	addr = parse_parameter(argv[0]);

	if (strcmp(argv[1], "data") == 0) {
		tag   = false;
		bytes = iommu_acsz(csize) / 8;
		if (bytes > GRIOMMU_DIAG_WORDS * 4)
			bytes = GRIOMMU_DIAG_WORDS * 4;
	} else if (strcmp(argv[1], "tag") == 0) {
		tag   = true;
		bytes = (tagbits + 7) / 8;
	} else {
		printf("  bad data or tag \"%s\": must be tag or data\n", argv[1]);

		return;
	}

	if (argc > 2)
		byte = parse_parameter(argv[2]);
	else
		byte = 0;

	if (byte >= bytes) {
		if (tag)
			kind = "tag";
		else
			kind = "data";

		if (tag)
			ram = "tag";
		else
			ram = "data";

		printf("  Cannot inject error on %s byte %u, %s RAM has %u "
		       "bytes (indexing starts at 0)\n",
		       kind, byte, ram, bytes);

		return;
	}

	entered = iommu_diag_enter(base);

	iommu_cache_diag(base, addr, true);

	if (tag)
		reg = GRIOMMU_TERRI;
	else
		reg = GRIOMMU_DERRI;

	iowrite32(base + reg, 1u << byte);

	iommu_cache_diag(base, addr, false);

	iowrite32(base + reg, 0);

	if (entered)
		iommu_diag_leave(base);

	if (tag)
		kind = "tag";
	else
		kind = "data";

	printf("  Injected parity error on byte %u in %s RAM\n", byte, kind);
	printf("  \n");
}


static void iommu_cache_flush(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	int timeout;

	uint32_t ctrl;
	uint32_t flush;


	(void)argc;
	(void)argv;

	ctrl = ioread32(base + GRIOMMU_CTRL);
	if (ctrl & GRIOMMU_CTRL_DM) {
		printf("  Core is in Diagnostic Mode, flush aborted\n");

		return;
	}

	printf("  Flushing core cache\n");
	iowrite32(base + GRIOMMU_FLUSH, GRIOMMU_FLUSH_F);

	timeout = 1000;
	do {
		flush = ioread32(base + GRIOMMU_FLUSH);

		if (timeout-- <= 0)
			return;
	} while (flush & GRIOMMU_FLUSH_F);

	iowrite32(base + GRIOMMU_STATUS, GRIOMMU_STATUS_FC | GRIOMMU_STATUS_FL);
}


static void iommu_cache_show(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t j;
	uint32_t tag;
	uint32_t cap1;
	uint32_t diag;
	uint32_t line;
	uint32_t count;
	uint32_t lines;
	uint32_t words;

	bool warn;
	bool entered;

	const char *dp;
	const char *tp;
	const char *valid;

	uint32_t data[GRIOMMU_DIAG_WORDS];


	cap1 = ioread32(base + GRIOMMU_CAP1);
	words = iommu_words(cap1);
	lines = iommu_lines(cap1);

	line = parse_parameter(argv[0]);

	if (argc > 1)
		count = parse_parameter(argv[1]);
	else
		count = 1;

	warn = false;

	entered = iommu_diag_enter(base);

	for (i = line; i < lines && count > 0; i++, count--) {
		if (!iommu_cache_diag(base, i, true))
			break;

		tag = ioread32(base + GRIOMMU_DIAGT);
		for (j = 0; j < words; j++)
			data[j] = ioread32(base + GRIOMMU_DIAGD(j));
		diag = ioread32(base + GRIOMMU_DIAGCTRL);

		printf("  %08x    ", i);
		for (j = words; j > 0; j--)
			printf("%08x ", data[j - 1]);

		if (tag & GRIOMMU_DIAGT_V)
			valid = "V";
		else
			valid = "I";

		if (diag & GRIOMMU_DIAGCTRL_DP)
			dp = "err";
		else
			dp = "ok";

		if (diag & GRIOMMU_DIAGCTRL_TP)
			tp = "err";
		else
			tp = "ok";

		printf("  %08x\t(%s)\t(dp/tp : %s/%s) \n", tag, valid, dp, tp);

		if (diag & (GRIOMMU_DIAGCTRL_DP | GRIOMMU_DIAGCTRL_TP))
			warn = true;
	}

	if (entered)
		iommu_diag_leave(base);

	if (warn)
		printf("  WARNING: Parity errors detected!\n");
}


static void iommu_cache_write(uint32_t base, uint32_t argc, char (*argv)[MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t tag;
	uint32_t addr;
	uint32_t cap1;
	uint32_t words;

	bool entered;


	cap1 = ioread32(base + GRIOMMU_CAP1);
	words = iommu_words(cap1);
	if (argc != words + 2) {
		printf("  wrong # args: should be \"iommu cache write addr "
		       "data0 ... dataN tag\"\n");

		return;
	}

	addr = parse_parameter(argv[0]);

	entered = iommu_diag_enter(base);

	for (i = 0; i < words; i++)
		iowrite32(base + GRIOMMU_DIAGD(words - 1 - i), parse_parameter(argv[1 + i]));

	tag = parse_parameter(argv[argc - 1]);
	iowrite32(base + GRIOMMU_DIAGT, tag);

	iommu_cache_diag(base, addr, false);

	if (entered)
		iommu_diag_leave(base);

	printf("  Wrote to set address: 0x%05x\n", addr & GRIOMMU_DIAGCTRL_SETADDR);
	printf("  Data: 0x");
	for (i = 0; i < words; i++)
		printf("%08x", parse_parameter(argv[1 + i]));
	printf("\n");
	printf("  Tag:  0x%08x\n", tag);
}


static void iommu_bad_subcmd(const char *sub, const char * const *list, uint32_t count)
{
	uint32_t i;


	printf("  bad subcommand \"%s\": must be ", sub);

	for (i = 0; i < count; i++) {
		if (i == count - 1)
			printf("or %s\n", list[i]);
		else
			printf("%s, ", list[i]);
	}
}


static void iommu_nested(const char *header, const struct iommu_leaf *leaves,
			 const char * const *subs, uint32_t sub_count, int param_count,
			 char (*params)[MAX_PARAM_LENGTH])
{
	int argc;

	uint32_t i;
	uint32_t index;

	struct ambapp_dev dev;

	const struct iommu_leaf *leaf;


	if (param_count == 0) {
		printf("  wrong # args: should be \"%s\"\n", header);

		return;
	}

	leaf = NULL;

	for (i = 0; leaves[i].name; i++) {
		if (strcmp(leaves[i].name, params[0]) == 0) {
			leaf = &leaves[i];

			break;
		}
	}

	if (!leaf) {
		iommu_bad_subcmd(params[0], subs, sub_count);

		return;
	}

	argc = param_count - 1;
	index = 0;

	iommu_take_selector(&argc, params + 1, &index);

	if (leaf->args) {
		if (argc < (int)leaf->min || (uint32_t)argc > leaf->max) {
			printf("  wrong # args: should be \"%s\"\n", leaf->args);

			return;
		}
	}

	if (!iommu_require(index, &dev))
		return;

	if (leaf->handler)
		leaf->handler(dev.base, (uint32_t)argc, params + 1);
}


/**
 * @brief iommu command
 *
 * @param command: the command name as typed
 * @param param_count: number of parameters that follow the command
 * @param params: the parameters
 */

void cli_iommu(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int argc;

	uint32_t index;

	struct ambapp_dev dev;


	(void)command;

	index = 0;

	if (param_count == 0) {
		printf("  wrong # args: should be \"iommu "
		       "apv|cache|disable|enable|group|info|mstmap|mstbmap|"
		       "pagetable|status ?arguments ..?\"\n");

		return;
	}

	if (strcmp(params[0], "info") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc != 0) {
			printf("  wrong # args: should be \"iommu info\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		iommu_info(dev.base);

		return;
	}

	if (strcmp(params[0], "status") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc != 0) {
			printf("  wrong # args: should be \"iommu status\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		iommu_status(dev.base);

		return;
	}

	if (strcmp(params[0], "group") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc != 0 && argc != 1 && argc != 4) {
			printf("  wrong # args: should be \"iommu group ?grp? "
			       "?base passthrough active?\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		if (argc == 0) {
			iommu_group_all(dev.base);

			return;
		}

		if (argc == 1) {
			iommu_group_one(dev.base, parse_parameter(params[1]), "  ");

			return;
		}

		{
			uint32_t bit;
			uint32_t reg;


			reg = parse_parameter(params[2]) & GRIOMMU_GRPCTRL_BASE;

			if (parse_parameter(params[3]))
				bit = GRIOMMU_GRPCTRL_P;
			else
				bit = 0;

			reg |= bit;

			if (parse_parameter(params[4]))
				bit = GRIOMMU_GRPCTRL_AG;
			else
				bit = 0;

			reg |= bit;

			iowrite32(dev.base + GRIOMMU_GRPCTRL(parse_parameter(params[1])), reg);
		}

		return;
	}

	if (strcmp(params[0], "mstmap") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc < 0 || argc > 2) {
			printf("  wrong # args: should be \"iommu mstmap ?mst? ?grp?\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		if (argc == 0) {
			iommu_mstmap_all(dev.base);

			return;
		}

		if (argc == 1) {
			iommu_mstmap_one(dev.base, parse_parameter(params[1]));

			return;
		}

		{
			uint32_t mst;
			uint32_t reg;


			mst = parse_parameter(params[1]);
			reg = parse_parameter(params[2]);

			iowrite32(dev.base + GRIOMMU_MSTCFG(mst),
				  (reg & GRIOMMU_MSTCFG_GROUP) |
				  (ioread32(dev.base + GRIOMMU_MSTCFG(mst)) &
				   GRIOMMU_MSTCFG_BS));
		}

		return;
	}

	if (strcmp(params[0], "mstbmap") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc < 0 || argc > 2) {
			printf("  wrong # args: should be \"iommu mstbmap ?mst? ?bus?\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		if (argc == 0) {
			iommu_mstbmap_all(dev.base);

			return;
		}

		if (argc == 1) {
			iommu_mstbmap_one(dev.base, parse_parameter(params[1]));

			return;
		}

		{
			uint32_t mst;
			uint32_t reg;


			mst = parse_parameter(params[1]);
			reg = parse_parameter(params[2]);

			iowrite32(dev.base + GRIOMMU_MSTCFG(mst),
				  ((reg << 4) & GRIOMMU_MSTCFG_BS) |
				  (ioread32(dev.base + GRIOMMU_MSTCFG(mst)) &
				   GRIOMMU_MSTCFG_GROUP));
		}

		return;
	}

	if (strcmp(params[0], "enable") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc != 0) {
			printf("  wrong # args: should be \"iommu enable\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		iowrite32(dev.base + GRIOMMU_CTRL,
			  ioread32(dev.base + GRIOMMU_CTRL) | GRIOMMU_CTRL_EN);

		printf("  IOMMU enabled\n");

		return;
	}

	if (strcmp(params[0], "disable") == 0) {
		argc = param_count - 1;
		iommu_take_selector(&argc, params + 1, &index);

		if (argc != 0) {
			printf("  wrong # args: should be \"iommu disable\"\n");

			return;
		}

		if (!iommu_require(index, &dev))
			return;

		iowrite32(dev.base + GRIOMMU_CTRL,
			  ioread32(dev.base + GRIOMMU_CTRL) & ~GRIOMMU_CTRL_EN);

		printf("  IOMMU disabled\n");

		return;
	}

	if (strcmp(params[0], "apv") == 0) {
		iommu_nested("iommu apv allow|build|decode|deny "
			     "?arguments ..?", iommu_apv_leaves, iommu_apv_subs,
			     sizeof(iommu_apv_subs) / sizeof(iommu_apv_subs[0]),
			     param_count - 1, params + 1);

		return;
	}

	if (strcmp(params[0], "cache") == 0) {
		iommu_nested("iommu cache addr|errinj|flush|show|write "
			     "?arguments ..?", iommu_cache_leaves,
			     iommu_cache_subs,
			     sizeof(iommu_cache_subs) / sizeof(iommu_cache_subs[0]),
			     param_count - 1, params + 1);

		return;
	}

	if (strcmp(params[0], "pagetable") == 0) {
		iommu_nested("iommu pagetable build|lookup|modify "
			     "?arguments ..?", iommu_pagetable_leaves,
			     iommu_pagetable_subs,
			     sizeof(iommu_pagetable_subs) / sizeof(iommu_pagetable_subs[0]),
			     param_count - 1, params + 1);

		return;
	}

	{
		static const char * const subs[] = {
			"apv", "cache", "disable", "enable", "group", "info",
			"mstmap", "mstbmap", "pagetable", "status"
		};


		iommu_bad_subcmd(params[0], subs, 10);
	}
}
