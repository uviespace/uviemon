/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/ep.c
 *
 * @brief ep command
 *
 * The 'ep' verb of the console command line interface: show, set or
 * clear the entry point that the run command starts a core from. A cpu
 * without an override reports the default entry point recorded by the
 * load command.
 */

#include <errno.h>
#include <string.h>

#include <address_map.h>
#include <cli.h>
#include <target.h>


#define EP_ALIGN_MASK	0xfffffffcu


static uint32_t ep_cpu_count(void)
{
	return target_get_cpu_count();
}


static void ep_show(uint32_t cpu)
{
	uint32_t entry;


	if (target_get_entry_point(cpu, &entry) || target_get_ram_base(&entry))
		printf("  Cpu %d entry point: 0x%08x\n", cpu, entry);
	else
		printf("  Cpu %d No entry point is set\n", cpu);
}


void cli_ep(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int base;
	int count;

	uint32_t cpu;
	uint32_t index;
	uint32_t value;

	bool selector;
	bool options_end;


	base = 0;
	count = param_count;
	options_end = false;

	if (count > 0 && strcmp(params[0], "--") == 0) {
		options_end = true;
		base = 1;
		count--;
	}

	if (count > 2) {
		printf("  wrong # args: should be \"%s ?<options>? ?<address>?  ?cpu#?\"\n", command);

		return;
	}

	if (count == 0) {
		for (index = 0; index < ep_cpu_count(); index++)
			ep_show(index);

		return;
	}

	if (count == 1) {
		if (!options_end && strcmp(params[base], "disable") == 0) {
			cpu = target_get_active_cpu();
			target_clear_entry_point(cpu);
			ep_show(cpu);
			return;
		}

		if (parse_cpu_selector(params[base], &index)) {
			if (index >= ep_cpu_count()) {
				printf("  CPU index out of range!\n");

				return;
			}

			ep_show(index);
			return;
		}

		value = parse_parameter(params[base]);
		if (value == 0 && errno != 0) {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}

		cpu = target_get_active_cpu();
		target_set_entry_point(cpu, value & EP_ALIGN_MASK);
		ep_show(cpu);
		return;
	}

	selector = parse_cpu_selector(params[base + 1], &index);
	if (!selector) {
		printf("Parameter 2 must be a CPU index.\n");

		return;
	}

	if (index >= ep_cpu_count()) {
		printf("  CPU index out of range!\n");

		return;
	}

	cpu = index;

	if (!options_end && strcmp(params[base], "disable") == 0) {
		target_clear_entry_point(cpu);
		ep_show(cpu);
		return;
	}

	value = parse_parameter(params[base]);
	if (value == 0 && errno != 0) {
		printf("Parameter 1 must be a positive integer.\n");

		return;
	}

	target_set_entry_point(cpu, value & EP_ALIGN_MASK);
	ep_show(cpu);
}
