/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/hist.c
 *
 * @brief hist command
 *
 * The 'hist' verb of the console command line interface: prints the
 * instruction and the AHB trace buffer entries of a core mixed together
 * and sorted by time.
 */

#include <errno.h>
#include <stdlib.h>

#include <address_map.h>
#include <cli.h>
#include <disasm.h>
#include <leon_dsu.h>
#include <target.h>


#define HIST_LENGTH_DEFAULT	10

#define HIST_LINE_MASK		(DSU_AHB_TRCE_BUF_LINES - 1)

struct hist_entry {
	uint32_t time;
	uint32_t line;
	bool ahb;
};


static uint32_t hist_decimal_digits(uint32_t value)
{
	uint32_t digits;


	digits = 1;

	while (value >= 10) {
		value /= 10;
		digits++;
	}

	return digits;
}


static uint32_t hist_time_width(const struct hist_entry *newest, const struct hist_entry *oldest)
{
	uint32_t width;
	uint32_t digits;


	width = 4;

	digits = hist_decimal_digits(newest->time);
	if (digits > width)
		width = digits;

	digits = hist_decimal_digits(oldest->time);
	if (digits > width)
		width = digits;

	return width;
}


static void hist_print_header(uint32_t time_width)
{
	printf("  %-*s  %-*s  %s      %s\n", time_width, "TIME", 8, "ADDRESS",
	       "INSTRUCTIONS/AHB SIGNALS", "RESULT/DATA");
}


static void hist_print_instr_trace(const struct instr_trace_buffer_line *buffer,
				   uint32_t line, uint32_t time_width)
{
	uint32_t i;
	uint32_t trapped;

	char operation[DISASM_STRING_MAX];


	disasm_string(buffer[line].field[3], buffer[line].field[2] & 0xFFFFFFFC,
		      operation, sizeof(operation));

	printf("  %*u  %08x  %-28s  [", time_width,
	       buffer[line].field[0] & 0x3FFFFFFF,
	       buffer[line].field[2] & 0xFFFFFFFC, operation);

	trapped = (buffer[line].field[2] & 0x2) != 0;
	if (trapped)
		printf("  TRAP  ");
	else
		printf("%08X", buffer[line].load_store_param);

	/* a multi-cycle continuation word belongs to this instruction
	 * unless it trapped, in which case it is an entry on its own
	 */
	for (i = line + 1; i < dsu_get_instr_trace_buf_lines(); i++) {
		if (trapped || (buffer[i].field[0] & 0x40000000) == 0)
			break;

		printf(" %08X", buffer[i].load_store_param);
	}

	printf("]\n");
}


static void hist_print_ahb_trace(const struct ahb_trace_buffer_line *line, uint32_t time_width)
{
	const char *rw;

	char data[48];


	if (line->hresp == 3) {
		snprintf(data, sizeof(data), "  SPLIT ");
	} else if (target_get_connected_cpu_type() == GR740) {
		snprintf(data, sizeof(data), "%08x %08x %08x %08x",
			 line->load_store_data_127_96,
			 line->load_store_data_95_64,
			 line->load_store_data_63_32,
			 line->load_store_data);
	} else {
		snprintf(data, sizeof(data), "%08x", line->load_store_data);
	}

	if (line->hwrite)
		rw = "write";
	else
		rw = "read";

	printf("  %*u  %08x  AHB %-5s  mst=%-2d size=%-2d     [%s]\n",
	       time_width, line->field[0] & 0x3FFFFFFF, line->load_store_addr,
	       rw, (int)line->hmaster, (int)line->hsize, data);
}


static uint32_t hist_merge(const struct hist_entry *instr,
			   uint32_t instr_count,
			   const struct hist_entry *ahb, uint32_t ahb_count,
			   uint32_t length, struct hist_entry *result)
{
	int32_t ai;
	int32_t ii;

	uint32_t count;
	uint32_t last_ahb;
	uint32_t epoch_ahb;
	uint32_t last_instr;
	uint32_t epoch_instr;

	bool take_instr;


	ii = (int32_t)instr_count - 1;
	ai = (int32_t)ahb_count - 1;

	if (ii > -1)
		last_instr = instr[ii].time;
	else
		last_instr = 0;

	if (ai > -1)
		last_ahb = ahb[ai].time;
	else
		last_ahb = 0;

	epoch_instr = 0;
	epoch_ahb   = 0;
	count = 0;

	/* seed the wrap counters from the newest entry of each buffer; both
	 * trace formats are read through the 30-bit mask, so the seed
	 * conditions against 0xc0000000 never fire
	 */
	if (instr_count > 0)
		epoch_instr = last_instr > 0xc0000000;

	if (ahb_count > 0) {
		epoch_instr = epoch_instr && last_ahb < 0x40000000;
		epoch_ahb   = last_ahb >= 0xc0000001 && last_instr <= 0x3fffffff;
	}

	/* merge backwards from the newest entry; a time that increases
	 * against the last picked entry is a wrap of the trace time tag
	 */
	while (count < length && (ii > -1 || ai > -1)) {
		if (ii > -1 && instr[ii].time > last_instr) {
			epoch_instr++;
			last_instr = instr[ii].time;
		}

		if (ai > -1 && ahb[ai].time > last_ahb) {
			epoch_ahb++;
			last_ahb = ahb[ai].time;
		}

		if (ii < 0)
			take_instr = false;
		else if (ai < 0)
			take_instr = true;
		else if (epoch_instr != epoch_ahb)
			take_instr = epoch_instr < epoch_ahb;
		else
			take_instr = instr[ii].time >= ahb[ai].time;

		if (take_instr) {
			result[count] = instr[ii];
			last_instr = instr[ii].time;
			ii--;
		} else {
			result[count] = ahb[ai];
			last_ahb = ahb[ai].time;
			ai--;
		}

		count++;
	}

	return count;
}


static void hist_print_trace(uint32_t cpu, uint32_t length)
{
	int i;

	uint32_t idx;
	uint32_t line;
	uint32_t first;
	uint32_t i_cntr;
	uint32_t ahb_count;
	uint32_t time_width;
	uint32_t entries_max;
	uint32_t instr_count;
	uint32_t instr_lines;

	size_t j;
	size_t total;

	bool trapped;
	bool ahb_enabled;
	bool instr_enabled;

	struct ahb_trace_buffer_line *ahb;

	struct hist_entry *entry;
	struct hist_entry *result;
	struct hist_entry *entries;

	struct instr_trace_buffer_line *instr;


	if (length == 0)
		return;

	instr_enabled = (dsu_get_dsu_ctrl(cpu) & DSU_CTRL_TE) != 0;
	ahb_enabled   = (dsu_get_ahb_trace_ctrl(cpu) & DSU_AHB_TRACE_CTRL_EN) != 0;
	if (!instr_enabled && !ahb_enabled) {
		printf("  Not enabled\n");

		return;
	}

	instr_lines = dsu_get_instr_trace_buf_lines();
	entries_max = instr_lines + DSU_AHB_TRCE_BUF_LINES;

	if (ahb_enabled)
		ahb_count = length;
	else
		ahb_count = 0;

	if (ahb_count > DSU_AHB_TRCE_BUF_LINES)
		ahb_count = DSU_AHB_TRCE_BUF_LINES;

	instr   = malloc(sizeof(struct instr_trace_buffer_line) * instr_lines);
	ahb     = malloc(sizeof(struct ahb_trace_buffer_line) * DSU_AHB_TRCE_BUF_LINES);
	entries = malloc(sizeof(struct hist_entry) * entries_max);
	result  = malloc(sizeof(struct hist_entry) * entries_max);
	if (!instr || !ahb || !entries || !result) {
		free(instr);
		free(ahb);
		free(entries);
		free(result);

		return;
	}

	dsu_get_instr_trace_buffer(cpu, instr, instr_lines, 0);

	idx = dsu_get_ahb_trace_idx(cpu);
	first = ((idx >> 4) - ahb_count) & HIST_LINE_MASK;

	for (line = 0; line < ahb_count; line++)
		dsu_get_ahb_trace_line(cpu, (first + line) & HIST_LINE_MASK, &ahb[line]);

	/* find the start of the length:th instruction counted from the
	 * newest entry; a multi-cycle continuation line does not start an
	 * instruction
	 */
	i_cntr = 0;
	i = instr_lines - 1;
	while (i > -1) {
		if ((instr[i].field[0] & 0x40000000) == 0) {
			i_cntr++;
			if (i_cntr == length)
				break;
		}

		i--;
	}

	if (i < 0)
		i = 0;

	total = 0;
	trapped = false;

	if (instr_enabled) {
		for (j = (size_t)i; j < instr_lines; j++) {
			if (j != (size_t)i && !trapped && (instr[j].field[0] & 0x40000000) != 0)
				continue;

			entries[total].time = instr[j].field[0] & 0x3FFFFFFF;
			entries[total].line = (uint32_t)j;
			entries[total].ahb  = false;
			total++;

			trapped = (instr[j].field[2] & 0x2) != 0;
		}
	}

	instr_count = (uint32_t)total;

	for (line = 0; line < ahb_count; line++) {
		entries[total].time = ahb[line].field[0] & 0x3FFFFFFF;
		entries[total].line = line;
		entries[total].ahb  = true;
		total++;
	}

	total = hist_merge(entries, instr_count, entries + instr_count, ahb_count, length, result);
	if (total == 0) {
		printf("  Tracing disabled\n");

		free(instr);
		free(ahb);
		free(entries);
		free(result);

		return;
	}

	time_width = hist_time_width(&result[0], &result[total - 1]);
	hist_print_header(time_width);

	while (total > 0) {
		total--;
		entry = &result[total];
		if (entry->ahb)
			hist_print_ahb_trace(&ahb[entry->line], time_width);
		else
			hist_print_instr_trace(instr, entry->line, time_width);
	}

	free(instr);
	free(ahb);
	free(entries);
	free(result);
}


/**
 * @brief hist command
 *
 * @param command the command name, always "hist"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * The command prints the instruction and the AHB trace buffer entries of
 * the selected core mixed together and sorted by time. An optional length
 * selects how many entries are printed, default 10, and an optional cpu
 * selector the core the traces are read from.
 */

void cli_hist(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	long parsed;

	uint32_t cpu;
	uint32_t length;
	uint32_t entries_max;

	char *end_ptr;


	end_ptr = NULL;

	length = HIST_LENGTH_DEFAULT;
	entries_max = dsu_get_instr_trace_buf_lines() + DSU_AHB_TRCE_BUF_LINES;
	cpu = target_get_active_cpu();

	if (param_count > 2) {
		printf("  wrong # args: should be \"hist ?length? ?cpu#?\"\n");

		return;
	}

	if (param_count == 1 && parse_cpu_selector(params[0], &cpu)) {
		hist_print_trace(cpu, length);
		return;
	}

	if (param_count >= 1) {
		errno = 0;
		parsed = strtol(params[0], &end_ptr, 10);
		if (errno != 0 || (*end_ptr) != '\0' || parsed < 0) {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}

		length = (uint32_t)parsed;
		if (length > entries_max)
			length = entries_max;
	}

	if (param_count == 2 && !parse_cpu_selector(params[1], &cpu)) {
		printf("Parameter 2 must be a CPU index.\n");

		return;
	}

	hist_print_trace(cpu, length);
}
