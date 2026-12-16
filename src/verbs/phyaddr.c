/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/phyaddr.c
 *
 * @brief phyaddr command
 *
 * The 'phyaddr' verb of the console command line interface: set the
 * default PHY address of an Ethernet MAC. The MAC is located through the
 * AMBA plug and play report; a core whose clock gate is closed is skipped,
 * so the GR712RC, whose only MAC is gated off, reports the missing core.
 */

#include <errno.h>
#include <stdio.h>

#include <ambapp.h>
#include <cli.h>
#include <clkgate.h>
#include <info_sys.h>
#include <target.h>


#define PHYADDR_MDIO	0x10


static bool phyaddr_find(uint32_t want, bool has_want, uint32_t *base)
{
	uint32_t i;
	uint32_t count;
	uint32_t instance;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	instance = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_ETHMAC)
			continue;

		if (!clkgate_core_enabled("GRETH", instance)) {
			instance++;
			continue;
		}

		if (!has_want || want == instance) {
			(*base) = devs[i].bar[0].start;

			return true;
		}

		instance++;
	}

	return false;
}


/**
 * @brief phyaddr command
 *
 * @param command the command name, always "phyaddr"
 * @param param_count the number of parameters
 * @param params the parameter list, the PHY address and the optional
 * Ethernet MAC index
 *
 * The first parameter is parsed as the PHY address, the optional second
 * selects the MAC among the plug and play records. The address is written
 * to the PHY address field of the MDIO register, the trailing zero leaves
 * the bus idle.
 */

void cli_phyaddr(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t base;
	uint32_t want;
	uint32_t address;

	bool has_want;


	(void)command;

	if (param_count < 1 || param_count > 2) {
		printf("  wrong # args: should be \"phyaddr adress ?greth#?\"\n");

		return;
	}

	errno = 0;

	address = parse_parameter(params[0]);

	if (errno != 0) {
		printf("  expected integer but got \"%s\"\n", params[0]);

		return;
	}

	has_want = false;
	want = 0;

	if (param_count == 2) {
		has_want = true;
		want = parse_parameter(params[1]);
	}

	if (!phyaddr_find(want, has_want, &base)) {
		printf("  No GRETH core found\n");

		return;
	}

	iowrite32(base + PHYADDR_MDIO, address << 11);
}
