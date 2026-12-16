/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/go.c
 *
 * @brief go command
 *
 * The 'go' verb of the console command line interface: start execution
 * without any initialization. run in uviemon performs initialization;
 * go starts from an address or the current state without hardware
 * re-init. When an address is given, go is treated like run from that
 * address.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <target.h>


extern const char *const get_tt_error_desc(uint32_t error_code);
extern void run_sigint_install(void);
extern void run_sigint_remove(void);
extern uint8_t run_until_stopped(uint8_t cpu_id);


void cli_go(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint8_t tt;

	uint32_t cpu;
	uint32_t address;


	(void)command;

	if (param_count > 1) {
		printf("  wrong # args: should be \"go ?options? ?address? ?icount?\"\n");

		return;
	}

	if (param_count == 1) {
		address = parse_parameter(params[0]);
		if (address == 0 && errno != 0) {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}
	} else {
		address = 0;
	}

	cpu = target_get_active_cpu();

	run_sigint_install();

	if (param_count > 0)
		tt = target_run_from(cpu, address);
	else
		tt = target_run(cpu);

	run_sigint_remove();

	if (target_run_was_interrupted()) {
		printf(" => Run interrupted by user.\n");

		return;
	}

	printf("  CPU %u:  IU in error mode (tt = 0x%02X, %s)\n",
	       cpu, (uint8_t)tt, get_tt_error_desc(tt));
}
