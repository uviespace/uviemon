/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/vwmemb.c
 *
 * @brief vwmemb command
 *
 * The 'vwmemb' verb of the console command line interface: write 8-bit
 * bytes to device memory through the MMU of the active processor. The
 * parameters and options are parsed as for the 'wmemb' command
 * (verbs/wmemb.c), without the -asi option; the address is translated
 * page by page.
 */

#include <cli.h>


void cli_vwmemb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	size_t i;

	bool wprot;

	struct mem_options options;

	uint8_t data[MAX_PARAMETERS - 1];

	uint32_t values[MAX_PARAMETERS - 1];


	result = wmem_parse_options(command, params, &param_count, 1, false, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data... ?cpu#?", params, param_count, false, &addr);
	if (result != 0)
		return;

	if (wmem_parse_values(params, param_count, UINT8_MAX, values) != 0)
		return;

	options.virtual = true;

	if (!wmem_check_cpu(&options))
		return;

	for (i = 0; i < (size_t)param_count - 1; i++)
		data[i] = (uint8_t)values[i];

	wmem_write_bytes(addr, data, (uint32_t)(param_count - 1), &options);
}
