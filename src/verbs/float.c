/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/float.c
 *
 * @brief float command
 *
 * The 'float' verb of the console command line interface: prints the
 * FPU registers of the active CPU as binary, single- and (for the even
 * registers) double-precision values.
 */

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


void cli_float(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t cpu;

	union double_value d;

	union float_value f;


	if (param_count != 0) {
		printf("  wrong # args: should be \"%s\"\n", command);

		return;
	}

	cpu = target_get_active_cpu();

	printf("        BINARY      SINGLE             DOUBLE\n");

	for (i = 0; i < 32; i++) {
		f = dsu_get_float_reg(cpu, i);

		printf("   f%02u  %08X%16e", i, f.u, (double)f.f);

		if ((i % 2) == 0) {
			d = dsu_get_double_reg(cpu, i / 2);
			printf("%20e", d.d);
		} else {
			printf("    ");
		}

		printf("\n");
	}

	printf("\n");
	printf("   fsr: %08x\n", dsu_get_reg_fsr(cpu));
}
