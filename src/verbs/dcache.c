/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/dcache.c
 *
 * @brief dcache command
 *
 * The 'dcache' verb of the console command line interface: show the
 * data cache of a CPU with its way form, or enable, disable and flush
 * it. The display and control path is shared with the instruction
 * cache in verbs/cctrl.c.
 */

#include <string.h>

#include <cli.h>
#include <target.h>


void cli_dcache(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	if (param_count == 0) {
		cache_show(CACHE_DATA, target_get_active_cpu());
		return;
	}

	if (strcmp(params[0], "way") == 0) {
		cache_way(command, param_count, params, CACHE_DATA);
		return;
	}

	cache_control(command, param_count, params, CACHE_DATA);
}
