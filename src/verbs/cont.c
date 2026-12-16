/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/cont.c
 *
 * @brief cont command
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


extern const char *const get_tt_error_desc(uint32_t error_code);
extern void run_sigint_install(void);
extern void run_sigint_remove(void);


void cli_cont(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint8_t tt;

	uint32_t cpu;
	uint32_t cpu_count;


	(void)command;

	if (param_count > 0) {
		printf("  wrong # args: should be \"%s\"\n", command);

		return;
	}

	cpu_count = target_get_cpu_count();
	cpu = target_get_active_cpu();

	run_sigint_install();
	tt = target_run(cpu);
	run_sigint_remove();

	if (target_run_was_interrupted()) {
		printf(" => Run interrupted by user.\n");

		return;
	}

	for (cpu = 0; cpu < cpu_count; cpu++) {
		if (cpu == target_get_active_cpu()) {
			printf("  CPU %u:  IU in error mode (tt = 0x%02X, %s)\n",
			       cpu, tt, get_tt_error_desc(tt));
		} else {
			printf("  CPU %u:  Power down mode\n", cpu);
		}
	}
}
