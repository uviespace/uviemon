/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/leon.c
 *
 * @brief leon command
 *
 * The 'leon' verb of the console command line interface: prints the
 * LEON specific registers of the active CPU core.
 */

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


/* print one labelled LEON register
 *
 * label: the register name
 * value: the register contents
 */

static void leon_print(const char *label, uint32_t value)
{
	printf("  %-33s: %08x\n", label, value);
}


/**
 * @brief leon command
 *
 * @param command the command name, always "leon"
 * @param param_count the number of parameters, which must be zero
 * @param params the parameter list
 *
 * The command prints the active CPU core and its LEON specific
 * registers: the cache control, test and configuration registers, read
 * through ASI 2, and the ASR16 and ASR17 registers, the ASR16 fault
 * tolerant register only when the core reports a non-zero value.
 */

void cli_leon(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t ft;
	uint32_t cpu;


	if (param_count != 0) {
		printf("  wrong # args: should be \"%s\"\n", command);

		return;
	}

	cpu = target_get_active_cpu();

	dsu_set_asi_reg(cpu, 0x02);

	printf("  %-33s: %u\n", "Active CPU", cpu);
	leon_print("Cache control register",      dsu_asi_read(cpu, 0x00));
	leon_print("Cache test register",         dsu_asi_read(cpu, 0x04));
	leon_print("Inst. cache config register", dsu_asi_read(cpu, 0x08));
	leon_print("Data cache config register",  dsu_asi_read(cpu, 0x0c));

	ft = dsu_get_reg_asr16(cpu);
	if (ft)
		leon_print("Processor FT register  (%%asr16)", ft);

	leon_print("Processor config reg. (%%asr17)", dsu_get_reg_asr17(cpu));
}
