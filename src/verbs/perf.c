/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/perf.c
 *
 * @brief perf command
 *
 * The 'perf' verb of the console command line interface: enable or disable
 * the performance counters of the LEON4 debug support unit. The counters
 * are a repeated set of registers inside the DSU register window; the
 * enable bit is bit 31 of the control register at offset 0x70
 * (GR740-UM-DS v2.10 ch. 33.7). A debug support unit without the counters
 * reports the feature as not supported.
 */

#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <target.h>


#define PERF_CTRL		0x70

#define PERF_TIMETAG		0x08

#define PERF_CTRL_ENABLE	0xffffffff


static bool perf_supported(void)
{
	uint32_t i;
	uint32_t count;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_LEON4DSU)
			return true;
	}

	return false;
}


static void perf_enable(void)
{
	uint32_t cpu;
	uint32_t cpus;


	cpus = target_get_cpu_count();

	for (cpu = 0; cpu < cpus; cpu++) {
		iowrite32(DSU_BASE(cpu) + PERF_CTRL, PERF_CTRL_ENABLE);
		(void)ioread32(DSU_BASE(cpu) + PERF_TIMETAG);
	}
}


/**
 * @brief perf command
 *
 * @param command the command name, always "perf"
 * @param param_count the number of parameters
 * @param params the parameter list, the optional enable or disable
 *
 * Without an argument the performance counters are left untouched, the
 * argument 'enable' starts them and 'disable' stops them. A target whose
 * debug support unit has no performance counters reports the feature as
 * not supported, except for the 'disable' argument which stays silent.
 */

void cli_perf(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	bool valid;
	bool enable;
	bool supported;


	(void)command;

	if (param_count > 1) {
		valid = false;
	} else if (param_count == 1) {
		valid = false;

		if (strcmp(params[0], "enable") == 0)
			valid = true;
		else if (strcmp(params[0], "disable") == 0)
			valid = true;
	} else {
		valid = true;
	}

	if (!valid) {
		printf("  wrong # args: should be \"perf\"\n");

		return;
	}

	supported = perf_supported();
	if (!supported) {
		if (param_count == 1 && strcmp(params[0], "disable") == 0)
			return;

		printf("  Not supported by hardware!\n");

		return;
	}

	if (param_count == 0)
		return;

	enable = strcmp(params[0], "enable") == 0;
	if (enable) {
		perf_enable();
		printf("  Performance enabled\n");
	} else {
		printf("  Performance disabled\n");
	}
}
