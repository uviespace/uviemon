/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/inst.c
 *
 * @brief inst command
 *
 * The 'inst' verb of the console command line interface: prints the
 * last instructions executed on a CPU core, disassembling the opcodes
 * with the built-in SPARC V8 disassembler.
 */

#include <errno.h>
#include <stdlib.h>

#include <cli.h>
#include <disasm.h>
#include <leon_dsu.h>
#include <target.h>


static uint32_t decimal_digits(uint32_t value)
{
	uint32_t digits;


	digits = 1;

	while (value >= 10) {
		value /= 10;
		digits++;
	}

	return digits;
}


static uint32_t trace_time_width(struct instr_trace_buffer_line *buffer,
				 uint32_t first_line, uint32_t buf_lines)
{
	uint32_t width;
	uint32_t digits;


	width = 4;

	digits = decimal_digits(buffer[first_line].field[0] & 0x3fffffff);
	if (digits > width)
		width = digits;

	digits = decimal_digits(buffer[buf_lines - 1].field[0] & 0x3fffffff);
	if (digits > width)
		width = digits;

	return width;
}


static void print_instr_trace(uint32_t cpu, uint32_t instr_count)
{
	int i;

	uint32_t i_cntr;
	uint32_t trapped;
	uint32_t buf_lines;
	uint32_t first_line;
	uint32_t time_width;

	size_t j;

	struct instr_trace_buffer_line *buffer;

	char operation[DISASM_STRING_MAX];


	if (!(dsu_get_dsu_ctrl(cpu) & DSU_CTRL_TE)) {
		if (instr_count == 0)
			printf("  Instruction trace is disabled\n");
		else
			printf("  Not enabled\n");

		return;
	}

	if (instr_count == 0)
		return;

	buf_lines = dsu_get_instr_trace_buf_lines();

	buffer = malloc(sizeof(struct instr_trace_buffer_line) * buf_lines);
	if (!buffer)
		return;

	dsu_get_instr_trace_buffer(cpu, buffer, buf_lines, 0);

	/* find the start of the instr_count:th instruction counted from the
	 * newest entry; a multi-cycle continuation line does not start an
	 * instruction
	 */
	i_cntr = 0;
	i = buf_lines - 1;
	while (i > -1) {
		if ((buffer[i].field[0] & 0x40000000) == 0) {
			i_cntr++;
			if (i_cntr == instr_count)
				break;
		}
		i--;
	}

	if (i < 0)
		first_line = 0;
	else
		first_line = (uint32_t)i;

	time_width = trace_time_width(buffer, first_line, buf_lines);

	printf("  %-*s  %-8s  %-28s  %-10s  %s\n",
	       time_width, "TIME", "ADDRESS", "INSTRUCTION", "RESULT", "SYMBOL");

	trapped = 0;
	for (j = first_line; j < buf_lines; j++) {
		/* a multi-cycle continuation word belongs to the current
		 * instruction unless that instruction trapped, in which
		 * case it is a complete entry on its own
		 */
		if (j != first_line && !trapped && (buffer[j].field[0] & 0x40000000) != 0) {
			printf(" %08x", buffer[j].load_store_param);
			continue;
		}

		if (j != first_line)
			printf("]  -\n");

		/* first is the time tag with first 2 bits set to zero
		 * second is program counter with last two bits set to zero
		 */
		disasm_string(buffer[j].field[3], buffer[j].field[2] & 0xFFFFFFFC,
			      operation, sizeof(operation));
		printf("  %*u  %08x  %-28s  ", time_width, buffer[j].field[0] & 0x3FFFFFFF,
		       buffer[j].field[2] & 0xFFFFFFFC, operation);
		printf("[");

		/* check for instruction trap bit 2 is set */
		trapped = (buffer[j].field[2] & 0x2) != 0;
		if (trapped)
			printf("  TRAP  ");
		else
			printf("%08x", buffer[j].load_store_param);
	}

	printf("]  -\n");

	free(buffer);
}


/**
 * @brief inst command
 *
 * @param command the command name, always "inst"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * The command prints the entries of the instruction trace buffer of the
 * selected core, disassembled with the built-in decoder. An optional
 * length selects how many instructions are printed, default 10, and an
 * optional cpu selector the core the trace is read from.
 */

void cli_inst(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	long parsed;

	uint32_t cpu;
	uint32_t buf_lines;
	uint32_t instr_count;

	char *end_ptr;


	end_ptr = NULL;
	instr_count = 10;

	buf_lines = dsu_get_instr_trace_buf_lines();
	cpu = target_get_active_cpu();

	if (param_count > 2) {
		printf("  wrong # args: should be \"inst ?length? ?cpu#?\"\n");

		return;
	}

	if (param_count == 1 && parse_cpu_selector(params[0], &cpu)) {
		print_instr_trace(cpu, instr_count);

		return;
	}

	if (param_count >= 1) {
		errno = 0;
		parsed = strtol(params[0], &end_ptr, 10);
		if (errno != 0 || (*end_ptr) != '\0' || parsed < 0) {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}

		instr_count = (uint32_t)parsed;
		if (instr_count > buf_lines)
			instr_count = buf_lines;
	}

	if (param_count == 2 && !parse_cpu_selector(params[1], &cpu)) {
		printf("Parameter 2 must be a CPU index.\n");

		return;
	}

	print_instr_trace(cpu, instr_count);
}
