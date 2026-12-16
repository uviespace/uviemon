/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/sdcfg1.c
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <address_map.h>
#include <cli.h>
#include <target.h>


void cli_sdcfg1(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	(void)command;

	if (param_count > 1) {
		printf("  wrong # args: should be \"sdcfg1 ?value?\"\n");

		return;
	}

	/* GR712RC has no sdcfg1 MMCTRL register exposed as a device command */
	if (target_get_connected_cpu_type() != GR740) {
		printf("  Device not found!\n");

		return;
	}

	if (param_count == 1) {
		uint32_t value;

		char *end;


		value = (uint32_t)strtoul(params[0], &end, 0);

		if ((*end) != '\0') {
			printf("  expected integer but got \"%s\"\n", params[0]);

			return;
		}

		/* GR740 MMCTRL SDCFG1 is at 0xffe00000 + 0 */
		iowrite32(0xffe00000, value);

		return;
	}

	/* read current value */
	printf("  sdcfg1: 0x%08x\n", ioread32(0xffe00000));
}
