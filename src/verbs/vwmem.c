/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/vwmem.c
 *
 * @brief vwmem command
 *
 * The 'vwmem' verb of the console command line interface: write 32-bit
 * words to device memory through the MMU of the active processor. The
 * parameters and options are parsed as for the 'wmem' command
 * (verbs/wmem.c), without the -asi option; the address is translated
 * page by page.
 */

#include <cli.h>


void cli_vwmem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	bool wprot;

	struct mem_options options;

	uint32_t data[MAX_PARAMETERS - 1];


	result = wmem_parse_options(command, params, &param_count, 4, false, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data... ?cpu#?", params, param_count, false, &addr);
	if (result != 0)
		return;

	if (wmem_parse_values(params, param_count, UINT32_MAX, data) != 0)
		return;

	options.virtual = true;

	if (!wmem_check_cpu(&options))
		return;

	wmem_write_words(addr, data, (uint32_t)(param_count - 1), &options);
}
