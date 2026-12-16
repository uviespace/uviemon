/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/bt.c
 *
 * @brief bt command
 *
 * The 'bt' verb of the console command line interface: print the stack
 * backtrace of the active core. The current frame is reconstructed from
 * the program counter and the stack pointer read through the debug
 * support unit; the frame walk through the saved register windows is not
 * performed, only frame #0 is printed.
 */

#include <stdio.h>

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


#define BT_ASI			0x19

#define BT_ASI_STRIDE		0x100

#define BT_ASI_READS		5

#define BT_DSU_SPECIAL		0x400000

#define BT_DSU_SPECIAL_LINES	8

#define BT_WINDOW_REGS		8


void cli_bt(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t i;
	uint32_t pc;
	uint32_t sp;
	uint32_t cpu;
	uint32_t cwp;
	uint32_t psr;

	uint32_t buffer[BT_DSU_SPECIAL_LINES];


	(void)command;
	(void)params;

	if (param_count != 0) {
		printf("  wrong # args: should be \"bt ?cpu#?\"\n");

		return;
	}

	cpu = target_get_active_cpu();

	pc  = dsu_get_reg_pc(cpu);
	psr = dsu_get_reg_psr(cpu);

	cwp = psr & (NWINDOWS - 1);

	sp = dsu_get_reg_sp(cpu, cwp);

	(void)ioread32_buffer(DSU_BASE(cpu) + BT_DSU_SPECIAL, buffer, BT_DSU_SPECIAL_LINES);

	dsu_set_asi_reg(cpu, BT_ASI);

	for (i = 0; i < BT_ASI_READS; i++)
		(void)dsu_asi_read(cpu, i * BT_ASI_STRIDE);

	(void)dsu_get_reg_sp(cpu, cwp);
	(void)dsu_get_dsu_ctrl(cpu);

	(void)ioread32_buffer(DSU_REG_LOCAL(cpu, cwp), buffer, BT_WINDOW_REGS);
	(void)ioread32_buffer(DSU_REG_IN(cpu, cwp), buffer, BT_WINDOW_REGS);

	(void)dsu_get_reg_psr(cpu);

	printf("\n");
	printf("       %%pc          %%sp \n");
	printf("  #0   0x%08x   0x%08x\n", pc, sp);
}
