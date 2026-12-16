/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/attach.c
 *
 * @brief attach command
 *
 * The 'attach' verb of the console command line interface: force every
 * CPU core into debug mode and report the state of each one, so a
 * program running without the monitor is stopped and taken over again.
 */

#include <stdbool.h>
#include <stdio.h>

#include <cli.h>
#include <disasm.h>
#include <leon_dsu.h>
#include <target.h>


static const char * const attach_tt_names[] = {
	[0x00] = "reset",
	[0x01] = "instruction access exception",
	[0x02] = "illegal instruction",
	[0x03] = "privileged instruction",
	[0x04] = "fp disabled",
	[0x05] = "window overflow",
	[0x06] = "window underflow",
	[0x07] = "mem address not aligned",
	[0x08] = "fp exception",
	[0x09] = "data access exception",
	[0x0a] = "tag overflow",
	[0x0b] = "watchpoint detected",
	[0x11] = "interrupt level 1",
	[0x12] = "interrupt level 2",
	[0x13] = "interrupt level 3",
	[0x14] = "interrupt level 4",
	[0x15] = "interrupt level 5",
	[0x16] = "interrupt level 6",
	[0x17] = "interrupt level 7",
	[0x18] = "interrupt level 8",
	[0x19] = "interrupt level 9",
	[0x1a] = "interrupt level 10",
	[0x1b] = "interrupt level 11",
	[0x1c] = "interrupt level 12",
	[0x1d] = "interrupt level 13",
	[0x1e] = "interrupt level 14",
	[0x1f] = "interrupt level 15",
	[0x20] = "r register access error",
	[0x21] = "instruction access error",
	[0x24] = "cp disabled",
	[0x25] = "unimplemented FLUSH",
	[0x28] = "cp exception",
	[0x29] = "data access error",
	[0x2a] = "division by zero",
	[0x2b] = "data store error",
	[0x2c] = "data access MMU miss",
	[0x3c] = "instruction access MMU miss",
};

static const char * const attach_fp_tt_names[] = {
	"fp exception",
	"fp exception: IEEE_754_exception",
	"fp exception: unfinished_FPop",
	"fp exception: unimplemented_FPop",
	"fp exception: sequence_error",
	"fp exception: hardware_error",
	"fp exception: invalid_fp_register",
};


static const char *attach_trap_desc(uint32_t tt, uint32_t fsr)
{
	uint32_t ftt;


	if (tt >= 0x80)
		return "trap instruction";

	if (tt >= 0x60)
		return "impl.-dependent exception";

	if (tt == 0x08) {
		ftt = (fsr >> 14) & 0x7;
		if (ftt < 7)
			return attach_fp_tt_names[ftt];
	}

	if (tt < 0x3d && attach_tt_names[tt] != NULL)
		return attach_tt_names[tt];

	return "";
}


static bool attach_is_iu_exception(uint32_t tt)
{
	switch (tt) {
	case 0x01:
	case 0x02:
	case 0x03:
	case 0x07:
	case 0x08:
	case 0x09:
	case 0x2a:
	case 0x2b:
		return true;
	}

	return false;
}


static void attach_show_cpu(uint32_t cpu)
{
	uint32_t pc;
	uint32_t tt;
	uint32_t fsr;
	uint32_t ctrl;
	uint32_t word;

	char text[DISASM_STRING_MAX];


	ctrl = dsu_get_dsu_ctrl(cpu);
	if (ctrl & DSU_CTRL_PW) {
		printf("  CPU%2u:  Power down mode\n", cpu);

		return;
	}

	tt = (dsu_get_reg_trap(cpu) >> 4) & 0xff;
	/* the FSR fault type refines the tt 0x08 fp exception name */
	fsr = dsu_get_reg_fsr(cpu);

	if (ctrl & DSU_CTRL_PE) {
		printf("  CPU%2u:  IU in error mode (tt = 0x%02X, %s)\n",
		       cpu, tt, attach_trap_desc(tt, fsr));
	} else if (tt == 0x0b || tt == 0x81) {
		printf("  CPU%2u:  Unknown watchpoint hit\n", cpu);
	} else if (attach_is_iu_exception(tt)) {
		printf("  CPU%2u:  IU exception (tt = 0x%02X, %s)\n",
		       cpu, tt, attach_trap_desc(tt, fsr));
	} else {
		printf("  CPU%2u:  Stopped (tt = 0x%02X, %s)\n",
		       cpu, tt, attach_trap_desc(tt, fsr));
	}

	pc = dsu_get_reg_pc(cpu);
	word = ioread32(pc);
	disasm_string(word, pc, text, sizeof(text));

	printf("          0x%08x: %08x  %s\n", pc, word, text);
}


void cli_attach(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t cpu;
	uint32_t cpu_count;


	(void)command;
	(void)params;

	if (param_count != 0) {
		printf("  wrong # args: should be \"attach\"\n");

		return;
	}

	cpu_count = target_get_cpu_count();

	for (cpu = 0; cpu < cpu_count; cpu++)
		iowrite32(DSU_BASE(cpu), 0x2f);

	iowrite32(DSU_BASE(0) + DSU_BREAK_STEP, 0xffff);

	for (cpu = 0; cpu < cpu_count; cpu++)
		attach_show_cpu(cpu);
}
