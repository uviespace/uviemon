/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/ahb.c
 *
 * @brief ahb command
 *
 * The 'ahb' verb of the console command line interface: print the AHB
 * transfer entries of the trace buffer of the active core and control
 * AHB transfer tracing through the DSU AHB trace control register
 * (GR712RC-UM v2.17 ch. 9.3).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <address_map.h>
#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


#define AHB_DELAY_SHIFT		16

#define AHB_LINE_MASK		(DSU_AHB_TRCE_BUF_LINES - 1)


static uint32_t ahb_decimal_digits(uint32_t value)
{
	uint32_t digits;


	digits = 1;

	while (value >= 10) {
		value /= 10;
		digits++;
	}

	return digits;
}


static void ahb_print_header(uint32_t time_width)
{
	if (target_get_connected_cpu_type() == GR740) {
		printf("  %-*s %s %s %s %s %s %s %s %s %s\n",
		       time_width, "TIME   ", "ADDRESS ",
		       "D[127:96] D[95:64] D[63:32] D[31:0] ",
		       "TYPE ", "TRANS", "SIZE", "BURST", "MST", "LOCK",
		       "RESP");
	} else {
		printf("  %-*s %s %s %s %s %s %s %s %s %s\n",
		       time_width, "TIME   ", "ADDRESS ", "D[31:0] ",
		       "TYPE ", "TRANS", "SIZE", "BURST", "MST", "LOCK",
		       "RESP");
	}
}


/* print the length trace lines that precede the line the trace index
 * register points at, that is the newest line of the buffer. The index
 * register holds the line number in bits 11:4 and the line is 16 bytes
 * wide on the GR712RC and 32 bytes wide on the GR740. The time column
 * is right aligned to the widest time tag among the printed lines, with
 * a minimum of four digits.
 */

static void ahb_print_trace(uint32_t cpu, uint32_t length)
{
	uint32_t i;
	uint32_t first;
	uint32_t digits;
	uint32_t time_width;

	const char *rw;

	struct ahb_trace_buffer_line *lines;


	first = (dsu_get_ahb_trace_idx(cpu) >> 4) & AHB_LINE_MASK;
	first -= length;

	lines = malloc(sizeof(*lines) * length);
	if (!lines)
		return;

	for (i = 0; i < length; i++)
		dsu_get_ahb_trace_line(cpu, (first + i) & AHB_LINE_MASK, &lines[i]);

	time_width = 4;

	digits = ahb_decimal_digits(lines[0].field[0]);
	if (digits > time_width)
		time_width = digits;

	digits = ahb_decimal_digits(lines[length - 1].field[0]);
	if (digits > time_width)
		time_width = digits;

	ahb_print_header(time_width);

	for (i = 0; i < length; i++) {
		printf("  %*u %08x ", time_width, lines[i].field[0], lines[i].load_store_addr);

		if (target_get_connected_cpu_type() == GR740) {
			printf(" %08x %08x %08x %08x",
			       lines[i].load_store_data_127_96,
			       lines[i].load_store_data_95_64,
			       lines[i].load_store_data_63_32,
			       lines[i].load_store_data);
		} else {
			printf("%08x", lines[i].load_store_data);
		}

		if (lines[i].hwrite)
			rw = "write";
		else
			rw = "read";

		printf(" %-5s   %d    %d     %d   %2d   %d    %d\n",
		       rw,
		       (int)lines[i].htrans, (int)lines[i].hsize,
		       (int)lines[i].hburst, (int)lines[i].hmaster,
		       (int)lines[i].hmastlock, (int)lines[i].hresp);
	}

	free(lines);
}


/* the DSU of the GR712RC has no trace buffer filters and no force or
 * timer bits, they are reported unsupported; the DSU of the GR740
 * implements them and the report reads their state back from the DSU
 * registers (GR712RC-UM v2.17 ch. 9.3)
 */

static void ahb_print_status(uint32_t cpu)
{
	uint32_t ctrl;
	uint32_t filter;
	uint32_t fmasks;
	uint32_t bp2_addr;
	uint32_t bp2_mask;

	const char *state;


	ctrl = dsu_get_ahb_trace_ctrl(cpu);

	if (target_get_connected_cpu_type() != GR740) {
		printf("  Implementation does not support AHB trace buffer filters!\n");
		printf("\n");

		if (ctrl & DSU_AHB_TRACE_CTRL_BR)
			state = "enabled";
		else
			state = "disabled";

		printf("  %-32s %s\n", "AHB Break", state);
		printf("  %-32s %s\n", "AHB Force", "disabled");
		printf("  %-32s %u\n", "AHB Delay", (ctrl & DSU_AHB_TRACE_CTRL_DCNT) >> AHB_DELAY_SHIFT);
		printf("  %-32s %s\n", "AHB Timer (while in debug mode)", "disabled");
		printf("  %-32s \n", "AHB trace exclude:");
		printf("  %-32s %s\n", "AHB filtering address/mask:", "0x00000000 0x00000000");
		printf("  %-32s %s\n", "Master devices mask", "0x0000");
		printf("  %-32s %s\n", "Slave devices mask", "0x0000");
		printf("  %-32s %s\n", "Performance counter filter", "disabled");

		return;
	}

	filter = dsu_get_ahb_filter_ctrl(cpu);
	fmasks = dsu_get_ahb_filter_mask(cpu);

	dsu_ahb_bp_get(cpu, 2, &bp2_addr, &bp2_mask);

	if (ctrl & DSU_AHB_TRACE_CTRL_BR)
		state = "enabled";
	else
		state = "disabled";

	printf("  %-32s %s\n", "AHB Break", state);

	if (ctrl & DSU_AHB_TRACE_CTRL_FORCE)
		state = "enabled";
	else
		state = "disabled";

	printf("  %-32s %s\n", "AHB Force", state);
	printf("  %-32s %u\n", "AHB Delay", (ctrl & DSU_AHB_TRACE_CTRL_DCNT) >> AHB_DELAY_SHIFT);

	if (ctrl & DSU_AHB_TRACE_CTRL_TIMER)
		state = "enabled";
	else
		state = "disabled";

	printf("  %-32s %s\n", "AHB Timer (while in debug mode)", state);
	printf("  %-32s ", "AHB trace exclude:");

	if (filter & DSU_AHB_FILTER_CTRL_AF)
		printf("adresses ");

	if (filter & DSU_AHB_FILTER_CTRL_FR)
		printf("reads ");

	if (filter & DSU_AHB_FILTER_CTRL_FW)
		printf("writes ");

	printf("\n");
	printf("  %-32s 0x%08X 0x%08X\n", "AHB filtering address/mask:", bp2_addr, bp2_mask);
	printf("  %-32s 0x%04X\n", "Master devices mask", fmasks & DSU_AHB_FILTER_MASK_MMASK);
	printf("  %-32s 0x%04X\n", "Slave devices mask", (fmasks & DSU_AHB_FILTER_MASK_SMASK) >> 16);

	if (filter & DSU_AHB_FILTER_CTRL_PF)
		state = "enabled";
	else
		state = "disabled";

	printf("  %-32s %s\n", "Performance counter filter", state);
}


static uint32_t ahb_filter_value(const char *param, int number)
{
	uint32_t value;


	if ((value = parse_parameter((char *)param)) == 0 && errno != 0) {
		printf("Parameter %d must be a positive integer.\n", number);

		return 0;
	}

	return value;
}


static bool ahb_mask_subcommand(const char *sub)
{
	int result;


	result = strcmp(sub, "mmask");
	if (result)
		result = strcmp(sub, "smask");

	if (result)
		result = strcmp(sub, "bwmask");

	if (result)
		result = strcmp(sub, "dwmask");

	return !result;
}


/* resolve the filter subcommand and its arguments before the device
 * lookup, then program the trace filter registers of the DSU that
 * implements them; the GR740 DSU has no bus or data watchpoint mask, so
 * bwmask and dwmask are accepted without an effect
 */

static void ahb_filter(const char *command, int param_count,
		       char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		       uint32_t cpu)
{
	uint32_t addr;
	uint32_t ctrl;
	uint32_t mask;
	uint32_t value;

	bool range;
	bool enable;
	bool writes;

	const char *sub;


	if (param_count < 2) {
		printf("  wrong # args: should be \"%s filter subcommand "
		       "?arguments ..?\"\n", command);

		return;
	}

	sub = params[1];

	enable = true;
	range = false;
	writes = false;

	if (!strcmp(sub, "reads") || !strcmp(sub, "writes") || !strcmp(sub, "performance")) {
		if (param_count > 3) {
			printf("  wrong # args: should be \"%s filter %s ?boolean?\"\n",
			       command, sub);

			return;
		}

		if (param_count > 2 && parse_boolean(params[2], &enable) < 0) {
			printf("Parameter 3 must be a boolean.\n");

			return;
		}
	} else if (strcmp(sub, "addresses") == 0) {
		if (param_count > 5) {
			printf("  wrong # args: should be \"%s filter addresses "
			       "?boolean? ?address mask?\"\n", command);

			return;
		}

		if (param_count > 2 && parse_boolean(params[2], &enable) < 0) {
			printf("Parameter 3 must be a boolean.\n");

			return;
		}

		if (param_count == 5) {
			addr = ahb_filter_value(params[3], 4);
			if (addr == 0 && errno != 0)
				return;

			mask = ahb_filter_value(params[4], 5);
			if (mask == 0 && errno != 0)
				return;

			range = true;
		}
	} else if (strcmp(sub, "range") == 0) {
		if (param_count != 4) {
			printf("  wrong # args: should be \"%s filter range "
			       "address mask\"\n", command);

			return;
		}

		addr = ahb_filter_value(params[2], 3);
		if (addr == 0 && errno != 0)
			return;

		mask = ahb_filter_value(params[3], 4);
		if (mask == 0 && errno != 0)
			return;

		range = true;
	} else if (ahb_mask_subcommand(sub)) {
		if (param_count != 3) {
			printf("  wrong # args: should be \"%s filter %s mask\"\n", command, sub);

			return;
		}

		value = ahb_filter_value(params[2], 3);
		if (value == 0 && errno != 0)
			return;

		writes = true;
	} else {
		printf("  bad subcommand \"%s\": must be addresses, bwmask, "
		       "dwmask, performance, mmask, smask, range, reads, "
		       "or writes\n", sub);

		return;
	}

	if (target_get_connected_cpu_type() != GR740) {
		printf("  Implementation does not support AHB trace buffer filters.\n");

		return;
	}

	if (range)
		dsu_ahb_bp_set(cpu, 2, addr & ~0x3, mask & ~0x3);

	if (strcmp(sub, "reads") == 0) {
		ctrl = dsu_get_ahb_filter_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_FILTER_CTRL_FR;
		else
			ctrl &= ~DSU_AHB_FILTER_CTRL_FR;

		dsu_set_ahb_filter_ctrl(cpu, ctrl);
	} else if (strcmp(sub, "writes") == 0) {
		ctrl = dsu_get_ahb_filter_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_FILTER_CTRL_FW;
		else
			ctrl &= ~DSU_AHB_FILTER_CTRL_FW;

		dsu_set_ahb_filter_ctrl(cpu, ctrl);
	} else if (strcmp(sub, "performance") == 0) {
		ctrl = dsu_get_ahb_filter_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_FILTER_CTRL_PF;
		else
			ctrl &= ~DSU_AHB_FILTER_CTRL_PF;

		dsu_set_ahb_filter_ctrl(cpu, ctrl);
	} else if (strcmp(sub, "addresses") == 0) {
		ctrl = dsu_get_ahb_filter_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_FILTER_CTRL_AF;
		else
			ctrl &= ~DSU_AHB_FILTER_CTRL_AF;

		dsu_set_ahb_filter_ctrl(cpu, ctrl);
	}

	if (writes && strcmp(sub, "bwmask") != 0 && strcmp(sub, "dwmask") != 0) {
		ctrl = dsu_get_ahb_filter_mask(cpu);

		if (strcmp(sub, "mmask") == 0) {
			ctrl = (ctrl & ~DSU_AHB_FILTER_MASK_MMASK) |
			       (value & DSU_AHB_FILTER_MASK_MMASK);
		} else {
			ctrl = (ctrl & ~DSU_AHB_FILTER_MASK_SMASK) |
			       ((value << 16) & DSU_AHB_FILTER_MASK_SMASK);
		}

		dsu_set_ahb_filter_mask(cpu, ctrl);
	}
}


/**
 * @brief ahb command
 *
 * @param command the command name, always "ahb"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * Without a subcommand the AHB transfer entries of the trace buffer
 * of the active core are printed, the whole buffer or the number of
 * entries given by the first parameter, which is limited to the number
 * of lines of the buffer. The subcommand 'break' enables or disables the
 * debug-mode freeze after an AHB watchpoint was hit and the subcommand
 * 'delay cnt' postpones that freeze by a number of trace entries. The
 * subcommands 'force' and 'timer' keep the trace and the time tag going
 * while the processor is in debug mode. The subcommand 'filter'
 * controls the reads, writes, address range, master/slave and
 * performance counter filters of the DSU that implements them. The
 * subcommand 'status' prints the AHB trace configuration.
 */

void cli_ahb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t cpu;
	uint32_t ctrl;
	uint32_t length;

	bool enable;


	cpu = target_get_active_cpu();

	if (param_count > 0 && strcmp(params[0], "force") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s force ?boolean?\"\n", command);

			return;
		}

		enable = true;

		if (param_count > 1 && parse_boolean(params[1], &enable) < 0) {
			printf("Parameter 2 must be a boolean.\n");

			return;
		}

		ctrl = dsu_get_ahb_trace_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_TRACE_CTRL_FORCE;
		else
			ctrl &= ~DSU_AHB_TRACE_CTRL_FORCE;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);

		return;
	}

	if (param_count > 0 && strcmp(params[0], "timer") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s timer ?boolean?\"\n", command);

			return;
		}

		enable = true;

		if (param_count > 1 && parse_boolean(params[1], &enable) < 0) {
			printf("Parameter 2 must be a boolean.\n");

			return;
		}

		ctrl = dsu_get_ahb_trace_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_TRACE_CTRL_TIMER;
		else
			ctrl &= ~DSU_AHB_TRACE_CTRL_TIMER;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);

		return;
	}

	if (param_count > 0 && strcmp(params[0], "filter") == 0) {
		ahb_filter(command, param_count, params, cpu);
		return;
	}

	if (param_count > 0 && strcmp(params[0], "break") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s break ?boolean?\"\n", command);

			return;
		}

		enable = true;

		if (param_count > 1 && parse_boolean(params[1], &enable) < 0) {
			printf("Parameter 2 must be a boolean.\n");

			return;
		}

		ctrl = dsu_get_ahb_trace_ctrl(cpu);

		if (enable)
			ctrl |= DSU_AHB_TRACE_CTRL_BR;
		else
			ctrl &= ~DSU_AHB_TRACE_CTRL_BR;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);

		return;
	}

	if (param_count > 0 && strcmp(params[0], "delay") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"%s delay cnt\"\n", command);

			return;
		}

		if ((length = parse_parameter(params[1])) == 0 && errno != 0) {
			printf("Parameter 2 must be a positive integer.\n");

			return;
		}

		ctrl = dsu_get_ahb_trace_ctrl(cpu);
		ctrl &= ~DSU_AHB_TRACE_CTRL_DCNT;
		ctrl |= (length << AHB_DELAY_SHIFT) & DSU_AHB_TRACE_CTRL_DCNT;

		dsu_set_ahb_trace_ctrl(cpu, ctrl);

		return;
	}

	if (param_count > 0 && strcmp(params[0], "status") == 0) {
		if (param_count != 1) {
			printf("  wrong # args: should be \"%s status\"\n", command);

			return;
		}

		ahb_print_status(cpu);
		return;
	}

	if (param_count > 1) {
		printf("  wrong # args: should be \"%s ?length?\"\n", command);

		return;
	}

	length = DSU_AHB_TRCE_BUF_LINES;

	if (param_count > 0) {
		if ((length = parse_parameter(params[0])) == 0 && errno != 0) {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}
	}

	if (length > DSU_AHB_TRCE_BUF_LINES)
		length = DSU_AHB_TRCE_BUF_LINES;

	if (length == 0)
		return;

	ctrl = dsu_get_ahb_trace_ctrl(cpu);
	if (!(ctrl & DSU_AHB_TRACE_CTRL_EN)) {
		printf("  Not enabled\n");

		return;
	}

	ahb_print_trace(cpu, length);
}
