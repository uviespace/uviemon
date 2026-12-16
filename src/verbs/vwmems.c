/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/vwmems.c
 *
 * @brief vwmems command
 *
 * The 'vwmems' verb of the console command line interface: write a
 * NUL-terminated string to memory through the MMU of the active
 * processor. The string is merged into the words that hold it and
 * stored with a single block write, as wmems does.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>


void cli_vwmems(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	bool wprot;

	struct mem_options options;


	result = wmem_parse_options(command, params, &param_count, 1, false, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data ?cpu#?", params, param_count, true, &addr);
	if (result != 0)
		return;

	options.virtual = true;

	if (!wmem_check_cpu(&options))
		return;

	wmem_write_string(addr, params[1], &options);
}
