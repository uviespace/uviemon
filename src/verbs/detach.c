/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/detach.c
 *
 * @brief detach command
 *
 * The 'detach' verb of the console command line interface: resume
 * execution with uviemon detached from the processor.
 */

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


void cli_detach(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t cpu;
	uint32_t cpu_count;


	(void)command;
	(void)param_count;
	(void)params;

	cpu_count = target_get_cpu_count();

	for (cpu = 0; cpu < cpu_count; cpu++) {
		dsu_set_cpu_wake_up(cpu);
		dsu_clear_cpu_halt_mode(cpu);
		dsu_clear_cpu_break_on_iu_watchpoint(cpu);
		dsu_clear_cpu_break_on_breakpoint(cpu);
		dsu_clear_cpu_break_on_trap(cpu);
		dsu_clear_cpu_break_on_error_trap(cpu);
		dsu_set_noforce_debug_mode(cpu);
	}

	dsu_clear_force_debug_on_watchpoint(0);
}
