/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/tmode.c
 *
 * @brief tmode command
 *
 * The 'tmode' verb of the console command line interface: print and
 * select the tracing mode. The instruction trace enable bit of each CPU
 * is read and set through its DSU control register and the AHB transfer
 * tracing through the AHB trace buffer control register (GR712RC-UM
 * v2.17 ch. 9.6.1), the delay counter of the latter postpones the
 * debug-mode freeze after an AHB watchpoint.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <address_map.h>
#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


#define TMODE_AHB_DELAY_MASK	0xFFFF

#define TMODE_AHB_DELAY_SHIFT	16

/* the AHB trace delay is held in the tracing state of the console and is
 * not read back from the trace buffer, so a fresh console prints 0
 */

static uint32_t tmode_delay;


static uint32_t tmode_cpu_count(void)
{
	return target_get_cpu_count();
}


static void tmode_print(void)
{
	uint32_t cpu;
	uint32_t ctrl;
	uint32_t count;

	const char *state;


	count = tmode_cpu_count();

	for (cpu = 0; cpu < count; cpu++) {
		if (dsu_get_dsu_ctrl(cpu) & DSU_CTRL_TE)
			state = "enabled";
		else
			state = "disabled";

		printf("  CPU%d Instruction trace   : %s\n", cpu, state);
	}

	ctrl = dsu_get_ahb_trace_ctrl(0);
	if (ctrl & DSU_AHB_TRACE_CTRL_EN)
		state = "enabled";
	else
		state = "disabled";

	printf("  AHB trace                : %s\n", state);
	printf("  AHB trace delay          : %d\n", tmode_delay);
}


static void tmode_set_ahb_enable(bool enable)
{
	uint32_t cpu;
	uint32_t ctrl;
	uint32_t count;


	count = tmode_cpu_count();

	for (cpu = 0; cpu < count; cpu++) {
		ctrl = dsu_get_ahb_trace_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_TRACE_CTRL_EN;
		else
			ctrl &= ~DSU_AHB_TRACE_CTRL_EN;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);
	}
}


static void tmode_set_ahb_break(uint32_t delay)
{
	uint32_t cpu;
	uint32_t ctrl;
	uint32_t count;


	count = tmode_cpu_count();

	for (cpu = 0; cpu < count; cpu++) {
		ctrl = dsu_get_ahb_trace_ctrl(cpu);
		ctrl &= DSU_AHB_TRACE_CTRL_EN;
		ctrl |= (delay << TMODE_AHB_DELAY_SHIFT) & DSU_AHB_TRACE_CTRL_DCNT;

		if (delay != 0)
			ctrl |= DSU_AHB_TRACE_CTRL_BR;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);
	}
}


void cli_tmode(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t cpu;
	uint32_t count;
	uint32_t delay;

	bool enable;


	count = tmode_cpu_count();

	if (param_count == 0) {
		tmode_print();

		return;
	}

	if (strcmp(params[0], "none") == 0) {
		if (param_count > 1) {
			printf("  wrong # args: should be \"%s \"\n", command);

			return;
		}

		for (cpu = 0; cpu < count; cpu++)
			dsu_clear_cpu_trace(cpu);

		tmode_set_ahb_enable(false);
	} else if (strcmp(params[0], "both") == 0) {
		if (param_count > 1) {
			printf("  wrong # args: should be \"%s both \"\n", command);

			return;
		}

		for (cpu = 0; cpu < count; cpu++)
			dsu_set_cpu_trace(cpu);

		tmode_set_ahb_enable(true);
	} else if (strcmp(params[0], "ahb") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s ahb ?enable?\"\n", command);

			return;
		}

		if (param_count == 2) {
			if (parse_boolean(params[1], &enable) < 0) {
				printf("Parameter 2 must be a boolean.\n");

				return;
			}

			tmode_set_ahb_enable(enable);
		}
	} else if (strcmp(params[0], "proc") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s proc ?enable?\"\n", command);

			return;
		}

		if (param_count == 2) {
			if (parse_boolean(params[1], &enable) < 0) {
				printf("Parameter 2 must be a boolean.\n");

				return;
			}

			for (cpu = 0; cpu < count; cpu++) {
				if (enable)
					dsu_set_cpu_trace(cpu);
				else
					dsu_clear_cpu_trace(cpu);
			}
		}
	} else if (strcmp(params[0], "break") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s break ?delay?\"\n", command);

			return;
		}

		delay = 0;

		if (param_count == 2) {
			delay = parse_parameter(params[1]);
			if (delay == 0 && errno != 0) {
				printf("Parameter 2 must be a positive integer.\n");

				return;
			}

			delay &= TMODE_AHB_DELAY_MASK;
		}

		tmode_delay = delay;
		tmode_set_ahb_break(delay);
	}

	tmode_print();
}
