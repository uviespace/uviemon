/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/at.c
 *
 * @brief at command
 *
 * The 'at' verb of the console command line interface: print the entries
 * of the AMBA trace buffer core, which traces the master I/O AHB bus of
 * the GR740 outside the debug support unit (GR740-UM-DS v2.10 ch. 36).
 * The device is located through the AMBA plug and play report of the
 * target; it is absent on the GR712RC.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <target.h>


#define AT_LENGTH_DEFAULT	10

#define AT_CTRL			0x00

#define AT_INDEX		0x04

#define AT_BUF_START		0x10000

#define AT_LINE_SIZE		16

#define AT_LINES		128

#define AT_LINE_MASK		(AT_LINES - 1)

static const char * const at_columns[] = {
	"    TIME",
	"   ADDRESS",
	" D[31:0]",
	" TYPE",
	" TRANS",
	"SIZE",
	"BURST",
	"MST",
	"LOCK",
	"RESP",
	"HIRQ"
};

#define AT_COLUMNS		(sizeof(at_columns) / sizeof(at_columns[0]))


static void at_print_header(void)
{
	char sep;

	size_t i;


	printf("  ");

	for (i = 0; i < AT_COLUMNS; i++) {
		if (i + 1 < AT_COLUMNS)
			sep = ' ';
		else
			sep = '\n';

		printf("%s%c", at_columns[i], sep);
	}
}


/* locate the AMBA trace buffer device: the device named by an info sys
 * instance name, or the first one of the report when no name is given
 */

static bool at_find_device(const char *devname, uint32_t *base)
{
	uint32_t i;
	uint32_t count;
	uint32_t index;

	char name[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	index = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_AHBTRACE)
			continue;

		if (devname == NULL) {
			(*base) = devs[i].base;
			return true;
		}

		snprintf(name, sizeof(name), "ahbtrace%u", index);

		if (strcmp(devname, name) == 0) {
			(*base) = devs[i].base;
			return true;
		}

		index++;
	}

	return false;
}


static void at_print_trace(uint32_t base, uint32_t length)
{
	uint32_t i;
	uint32_t first;

	struct ahb_trace_buffer_line line;

	const char *rw;


	(void)ioread32(base + AT_CTRL);

	if (length > AT_LINES)
		length = AT_LINES;

	first = (ioread32(base + AT_INDEX) / AT_LINE_SIZE) & AT_LINE_MASK;
	first -= length;

	at_print_header();

	for (i = 0; i < length; i++) {
		ioread32_buffer(base + AT_BUF_START +
				(((first + i) & AT_LINE_MASK) * AT_LINE_SIZE),
				(uint32_t *)&line, 4);

		if (line.hwrite)
			rw = "write";
		else
			rw = "read";

		/* the printed field carries HIRQ[15] and HIRQ[12:1] only
		 */
		printf("   %10u %08X %08X %-5s   %d    %d     %d   "
		       "%2d   %d    %d   %04X\n",
		       line.field[0], line.load_store_addr,
		       line.load_store_data, rw,
		       (int)line.htrans, (int)line.hsize, (int)line.hburst,
		       (int)line.hmaster, (int)line.hmastlock,
		       (int)line.hresp,
		       (uint32_t)((line.hirq << 1) & 0x9fff));
	}
}


/**
 * @brief at command
 *
 * @param command the command name, always "at"
 * @param param_count the number of parameters
 * @param params the parameter list, the optional length and device name
 *
 * Without a parameter the last ten transfer entries of the AMBA trace
 * buffer are printed, or the number of entries given by the first
 * parameter. The optional second parameter names the device to read.
 */

void cli_at(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t base;
	uint32_t length;

	const char *devname;


	(void)command;

	if (param_count > 2) {
		printf("  wrong # args: should be \"at ?length?\"\n");

		return;
	}

	devname = NULL;

	length = AT_LENGTH_DEFAULT;

	if (param_count >= 1) {
		length = parse_parameter(params[0]);

		if (errno != 0) {
			devname = params[0];
			length = AT_LENGTH_DEFAULT;
		}
	}

	if (param_count == 2)
		devname = params[1];

	if (!at_find_device(devname, &base)) {
		printf("  Device not found!\n");

		return;
	}

	at_print_trace(base, length);
}
