/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/cpu.c
 *
 * @brief cpu command
 *
 * The 'cpu' verb of the console command line interface: prints the
 * CPU status or enables/disables/activates a specific CPU core.
 */

#include <string.h>

#include <cli.h>
#include <target.h>


void cli_cpu(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int status;

	int32_t index;

	uint32_t i;
	uint32_t cpu;
	uint32_t cpu_count;

	const char *state;
	const char *active;


	(void)command;

	cpu_count = target_get_cpu_count();

	if (param_count == 0) {
		for (i = 0; i < cpu_count; i++) {
			if (target_get_cpu_enabled(i))
				state = "enabled";
			else
				state = "disabled";

			if (target_get_active_cpu() == i)
				active = "  active";
			else
				active = "";

			printf("   cpu %d: %s%s\n", i, state, active);
		}

		return;
	}

	/* cpu count has no output of its own, so it prints nothing */
	if (strcmp(params[0], "count") == 0)
		return;

	if (strcmp(params[0], "active") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"cpu cpuid\"\n");

			return;
		}
	} else if (strcmp(params[0], "enable") == 0 || strcmp(params[0], "disable") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"cpu %s cpuid\"\n", params[0]);

			return;
		}
	} else {
		printf("  wrong # args: should be \"cpu %s ?subcmd? ?args...?\"\n", params[0]);

		return;
	}

	if (param_count == 2) {
		status = parse_integer32(params[1], &index);
		if (status == -1) {
			printf("  expected integer but got \"%s\"\n", params[1]);

			return;
		}

		if (status == -2) {
			printf("  integer value too large to represent\n");

			return;
		}

		if (status == -3) {
			printf("  integer value too large to represent as non-long integer\n");

			return;
		}

		if (index < 0 || index >= (int32_t)cpu_count) {
			printf("  CPU %d is not available\n", index);

			return;
		}

		cpu = (uint32_t)index;
	} else {
		cpu = target_get_active_cpu();
	}

	if (strcmp(params[0], "enable") == 0)
		target_set_cpu_enabled(cpu, true);
	else if (strcmp(params[0], "disable") == 0)
		target_set_cpu_enabled(cpu, false);
	else
		target_set_active_cpu(cpu);
}
