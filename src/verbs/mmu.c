/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mmu.c
 *
 * @brief mmu command
 *
 * The 'mmu' verb of the console command line interface: print or set
 * the SPARC reference MMU registers of a core, translate a virtual
 * address, print the walk and list the mapped pages.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <leon_dsu.h>
#include <mmu_walk.h>
#include <target.h>


static uint32_t mmu_cpu_count(void)
{
	return target_get_cpu_count();
}


static void mmu_print(uint32_t cpu)
{
	uint32_t ctx;
	uint32_t ctab;
	uint32_t ctrl;
	uint32_t fault_addr;
	uint32_t fault_status;


	dsu_set_asi_reg(cpu, MMU_ASI);

	ctrl         = dsu_asi_read(cpu, MMU_CTRL_OFFSET);
	ctx          = dsu_asi_read(cpu, MMU_CTX_OFFSET);
	ctab         = dsu_asi_read(cpu, MMU_CTAB_PTR_OFFSET);
	fault_status = dsu_asi_read(cpu, MMU_FAULT_STATUS_OFFSET);
	fault_addr   = dsu_asi_read(cpu, MMU_FAULT_ADDR_OFFSET);

	printf("  ctrl: %08x  ctx: %08x  ctp: %08x  fsr: %08x  "
	       "far: %08x  \n", ctrl, ctx, ctab, fault_status, fault_addr);
}


/**
 * @brief mmu command
 *
 * @param command the command name, always "mmu"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * Without a subcommand the SRMMU registers of the active core, or of
 * the core named by a cpu selector, are printed. The subcommands
 * 'mctrl', 'ctxptr' and 'ctx' store the register named by the first
 * parameter on the active core or on the core named by the optional cpu
 * selector, and print the resulting register set. The 'va', 'walk' and
 * 'table' subcommands translate an address or list the mapped pages.
 */

void cli_mmu(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t cpu;
	uint32_t index;
	uint32_t value;
	uint32_t offset;

	uint64_t number;


	(void)command;

	cpu = target_get_active_cpu();

	if (param_count == 0) {
		mmu_print(cpu);

		return;
	}

	if (param_count == 1 && parse_cpu_selector(params[0], &index)) {
		if (index >= mmu_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}

		mmu_print(index);

		return;
	}

	if (strcmp(params[0], "mctrl") == 0) {
		offset = MMU_CTRL_OFFSET;
	} else if (strcmp(params[0], "ctxptr") == 0) {
		offset = MMU_CTAB_PTR_OFFSET;
	} else if (strcmp(params[0], "ctx") == 0) {
		offset = MMU_CTX_OFFSET;
	} else if (strcmp(params[0], "va") == 0) {
		mmu_translate_command("mmu va", param_count - 1, &params[1], false);

		return;
	} else if (strcmp(params[0], "walk") == 0) {
		mmu_translate_command("mmu walk", param_count - 1, &params[1], true);

		return;
	} else if (strcmp(params[0], "table") == 0) {
		mmu_table_command("mmu table", param_count - 1, &params[1]);

		return;
	} else {
		printf("  wrong # args: should be \"mmu ?subcommand? value ?cpu#?\"\n");

		return;
	}

	if (param_count < 2) {
		printf("  wrong # args: should be \"mmu %s value ?cpu#?\"\n", params[0]);

		return;
	}

	result = parse_integer(params[1], &number);
	if (result == -1) {
		printf("  expected integer but got \"%s\"\n", params[1]);

		return;
	}

	if (result < 0) {
		printf("  integer value too large to represent\n");

		return;
	}

	if (param_count >= 3) {
		result = parse_cpu_selector(params[param_count - 1], &index);
		if (result && index >= mmu_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}

		if (result)
			cpu = index;
	}

	value = (uint32_t)number;

	dsu_set_asi_reg(cpu, MMU_ASI);
	dsu_asi_write(cpu, offset, value);

	mmu_print(cpu);
}
