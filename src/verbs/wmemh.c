/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/wmemh.c
 *
 * @brief wmemh command
 *
 * The 'wmemh' verb of the console command line interface: write 16-bit
 * half-words to device memory, each group merged into the 32-bit words
 * that hold it. The parameters and options are parsed as for the 'wmem'
 * command (verbs/wmem.c).
 */

#include <cli.h>
#include <leon_dsu.h>


void cli_wmemh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	size_t i;

	bool wprot;

	struct mem_options options;

	uint16_t data[MAX_PARAMETERS - 1];

	uint32_t values[MAX_PARAMETERS - 1];


	result = wmem_parse_options(command, params, &param_count, 2, true, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data... ?cpu#?", params, param_count, false, &addr);
	if (result != 0)
		return;

	if (wmem_parse_values(params, param_count, UINT16_MAX, values) != 0)
		return;

	if (!wmem_check_cpu(&options))
		return;

	for (i = 0; i < (size_t)param_count - 1; i++)
		data[i] = (uint16_t)values[i];

	if (options.asi >= 0)
		dsu_set_asi_reg(options.cpu, (uint32_t)options.asi);

	wmem_write_halves(addr, data, (uint32_t)(param_count - 1), &options);
}
