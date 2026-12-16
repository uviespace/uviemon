/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/stack.c
 *
 * @brief stack command
 *
 * The 'stack' verb of the console command line interface: show or set
 * the initial stack pointer (%o6) that the run command loads before a
 * core is started. A core without an override reports the auto-detected
 * end of main memory.
 */

#include <errno.h>

#include <address_map.h>
#include <cli.h>
#include <target.h>


#define STACK_ALIGN_MASK	0xfffffff0u


static uint32_t stack_cpu_count(void)
{
	return target_get_cpu_count();
}


static void stack_show(uint32_t cpu)
{
	printf("   CPU %d stack pointer: 0x%08x\n", cpu, target_get_stack_pointer(cpu));
}


void cli_stack(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int values;

	uint32_t cpu;
	uint32_t index;
	uint32_t value;

	bool selector;


	if (param_count > 2) {
		printf("  wrong # args: should be \"%s ?address? ?cpu#?\"\n", command);

		return;
	}

	cpu = target_get_active_cpu();

	selector = false;

	if (param_count > 0)
		selector = parse_cpu_selector(params[param_count - 1], &index);

	if (selector) {
		if (index >= stack_cpu_count()) {
			printf("  CPU index out of range!\n");

			return;
		}

		selector = true;
		cpu = index;
	}

	if (selector)
		values = param_count - 1;
	else
		values = param_count;

	if (values > 1) {
		printf("Parameter 2 must be a CPU index.\n");

		return;
	}

	if (values == 0) {
		if (selector) {
			stack_show(cpu);

			return;
		}

		for (index = 0; index < stack_cpu_count(); index++)
			stack_show(index);

		return;
	}

	if ((value = parse_parameter(params[0])) == 0 && errno != 0) {
		printf("Parameter 1 must be a positive integer.\n");

		return;
	}

	target_set_stack_pointer(cpu, value & STACK_ALIGN_MASK);
	stack_show(cpu);
}
