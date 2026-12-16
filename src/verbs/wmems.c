/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/wmems.c
 *
 * @brief wmems command
 *
 * The 'wmems' verb of the console command line interface: write a
 * NUL-terminated string to memory, merging the string bytes into the
 * 32-bit words that hold them so that the surrounding bytes keep their
 * value. Only the partial words at the two ends of the string are read
 * back, and the result is stored with a single block write.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <leon_dsu.h>


/**
 * @brief wmems command
 *
 * @param command: the command name as typed
 * @param param_count: number of parameters that follow the command
 * @param params: the parameters
 */

void cli_wmems(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	bool wprot;

	struct mem_options options;


	result = wmem_parse_options(command, params, &param_count, 1, true, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data ?cpu#?", params, param_count, true, &addr);
	if (result != 0)
		return;

	if (!wmem_check_cpu(&options))
		return;

	if (options.asi >= 0)
		dsu_set_asi_reg(options.cpu, (uint32_t)options.asi);

	wmem_write_string(addr, params[1], &options);
}
