/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/scrub.c
 *
 * @brief scrub command
 *
 * The 'scrub' verb of the console command line interface: report and
 * clear the status of the AHB memory scrubber. The core is located
 * through the AMBA plug and play report of the target; the GR740 and the
 * GR716 carry it, and the field positions follow the MEMSCRUB chapter of
 * the GRLIB IP core user's manual. The clear, initialize, pattern and
 * reset subcommands are not implemented, so target memory is left
 * unchanged.
 */

#include <stdio.h>
#include <string.h>

#include <ambapp.h>
#include <clkgate.h>
#include <cli.h>
#include <info_sys.h>
#include <target.h>


#define MEMSCRUB_AHBSTATUS	0x00

#define MEMSCRUB_AHBFAILING	0x04

#define MEMSCRUB_AHBERC		0x08

#define MEMSCRUB_STATUS		0x10

#define MEMSCRUB_CONFIG		0x14

#define MEMSCRUB_RANGEL		0x18

#define MEMSCRUB_ETHRES		0x24

#define MEMSCRUB_RANGEL2	0x2c

#define MEMSCRUB_NE		0x00000100

#define MEMSCRUB_CE		0x00000200

#define MEMSCRUB_HW		0x00000080

#define MEMSCRUB_HM		0x00000078

#define MEMSCRUB_HS		0x00000007

#define MEMSCRUB_UECNT		0x003fc000

#define MEMSCRUB_CECNT		0xffc00000

#define MEMSCRUB_UECTE		0x00000001

#define MEMSCRUB_CECTE		0x00000002

#define MEMSCRUB_UECNTT		0x003fc000

#define MEMSCRUB_CECNTT		0xffc00000

#define MEMSCRUB_ACTIVE		0x00000001

#define MEMSCRUB_DONE		0x00002000

#define MEMSCRUB_BLKCOUNT	0x003fc000

#define MEMSCRUB_RUNCOUNT	0xffc00000

#define MEMSCRUB_ES		0x00000002

#define MEMSCRUB_MODE		0x0000000c

#define MEMSCRUB_LOOP		0x00000010

#define MEMSCRUB_SERA		0x00000020

#define MEMSCRUB_EC		0x00000040

#define MEMSCRUB_DELAY		0x0000ff00

#define MEMSCRUB_BECTE		0x00000001

#define MEMSCRUB_RECTE		0x00000002

#define MEMSCRUB_BECT		0x003fc000

#define MEMSCRUB_RECT		0xffc00000


static bool scrub_find(struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t n;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_MEMSCRUB)
			continue;

		if (devs[i].bar[0].start == 0)
			continue;

		(*dev) = devs[i];

		return true;
	}

	return false;
}


static void scrub_limit(char *out, uint32_t value, bool enabled)
{
	if (enabled)
		snprintf(out, 16, "%d", value);
	else
		snprintf(out, 16, "off");
}


static const char *scrub_mode(uint32_t mode)
{
	static const char *mode_name[4] = {"scrub", "regen", "init", "!BAD!"};


	if (mode > 3)
		return "invalid mode";

	return mode_name[mode];
}


static void scrub_print(uint32_t base)
{
	uint32_t ahberc;
	uint32_t config;
	uint32_t ethres;
	uint32_t status;
	uint32_t ahbstatus;
	uint32_t ahbfailing;

	const char *error_name;
	const char *status_name;

	char ce_lim[16];
	char ue_lim[16];
	char sbc_lim[16];
	char sec_lim[16];

	uint32_t range[4];


	ahbstatus  = ioread32(base + MEMSCRUB_AHBSTATUS);
	ahbfailing = ioread32(base + MEMSCRUB_AHBFAILING);
	ahberc     = ioread32(base + MEMSCRUB_AHBERC);
	status     = ioread32(base + MEMSCRUB_STATUS);
	config     = ioread32(base + MEMSCRUB_CONFIG);
	ethres     = ioread32(base + MEMSCRUB_ETHRES);
	ioread32_buffer(base + MEMSCRUB_RANGEL,  range,     2);
	ioread32_buffer(base + MEMSCRUB_RANGEL2, range + 2, 2);

	scrub_limit(ue_lim,  (ahberc & MEMSCRUB_UECNTT) >> 14, (ahberc & MEMSCRUB_UECTE) != 0);
	scrub_limit(ce_lim,  (ahberc & MEMSCRUB_CECNTT) >> 22, (ahberc & MEMSCRUB_CECTE) != 0);
	scrub_limit(sec_lim, (ethres & MEMSCRUB_RECT) >> 22,   (ethres & MEMSCRUB_RECTE) != 0);
	scrub_limit(sbc_lim, (ethres & MEMSCRUB_BECT) >> 14,   (ethres & MEMSCRUB_BECTE) != 0);

	printf("  AHB status register: ");

	if ((ahbstatus & MEMSCRUB_NE) == 0) {
		printf("Not triggered\n");
	} else {
		if (ahbstatus & MEMSCRUB_CE)
			error_name = "CE";
		else
			error_name = "ERROR";

		printf("%s at addr %08x (mst %d hsize %d hwrite %d)\n",
		       error_name, ahbfailing,
		       (int)((ahbstatus & MEMSCRUB_HM) >> 3),
		       (int)((ahbstatus & MEMSCRUB_HS) >> 0),
		       (int)((ahbstatus & MEMSCRUB_HW) >> 7));
	}

	printf("  Scrubber status:     ");

	if ((status & (MEMSCRUB_ACTIVE | MEMSCRUB_DONE)) == 0) {
		printf("Idle\n");
	} else if ((config & MEMSCRUB_SERA) == 0) {
		if (status & MEMSCRUB_ACTIVE)
			status_name = "Active";
		else
			status_name = "Done";

		printf("%s %s %08x-%08x\n", status_name, scrub_mode((config & MEMSCRUB_MODE) >> 2),
		       range[0], range[1]);
	} else {
		if (status & MEMSCRUB_ACTIVE)
			status_name = "Active";
		else
			status_name = "Done";

		printf("%s %s %08x-%08x,%08x-%08x\n", status_name,
		       scrub_mode((config & MEMSCRUB_MODE) >> 2),
		       range[0], range[1], range[2], range[3]);
	}

	printf("  \n");
	printf("  Error count/limits:  UE:%d/%s, CE:%d/%s, SEC:%d/%s, SBC:%d/%s\n",
	       (int)((ahbstatus & MEMSCRUB_UECNT) >> 14), ue_lim,
	       (int)((ahbstatus & MEMSCRUB_CECNT) >> 22), ce_lim,
	       (int)((status & MEMSCRUB_RUNCOUNT) >> 22), sec_lim,
	       (int)((status & MEMSCRUB_BLKCOUNT) >> 14), sbc_lim);
	printf("  Scrubber config:     Loop:%d, Extstart:%d, Extclear:%d, Delay: %d\n",
	       (int)((config & MEMSCRUB_LOOP) >> 4),
	       (int)((config & MEMSCRUB_ES) >> 1),
	       (int)((config & MEMSCRUB_EC) >> 6),
	       (int)((config & MEMSCRUB_DELAY) >> 8));
}


static void scrub_ack(uint32_t base)
{
	iowrite32(base + MEMSCRUB_AHBSTATUS, 0);
	iowrite32(base + MEMSCRUB_STATUS,    0);

	scrub_print(base);
}


/**
 * @brief scrub command
 *
 * @param command: the command name as typed
 * @param param_count: number of parameters that follow the command
 * @param params: the parameters
 */

void cli_scrub(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	struct ambapp_dev dev;


	(void)command;

	if (!scrub_find(&dev)) {
		printf("  Device not found!\n");

		return;
	}

	if (!clkgate_core_enabled("MEMSCRUB", 0)) {
		printf("  Device not found!\n");

		return;
	}

	if (param_count == 0) {
		scrub_print(dev.base);

		return;
	}

	if (strcmp(params[0], "status") == 0) {
		scrub_print(dev.base);

		return;
	}

	if (strcmp(params[0], "ack") == 0) {
		scrub_ack(dev.base);

		return;
	}
}
