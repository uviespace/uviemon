/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/dump.c
 *
 * @brief dump command
 *
 * The 'dump' verb of the console command line interface: dumps device
 * memory to a file in Motorola SREC format, or, with -binary, to a raw
 * binary file. The dump engine and the file summary are shared with the
 * 'bdump' verb (verbs/bdump.c).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>


#define DUMP_DEFAULT_PATH	"uviemon-dump.srec"

#define DUMP_DEFAULT_BINARY_PATH	"uviemon-dump.bin"


/* drop n parameters from the list and shrink the count
 *
 * params: the parameter list
 * count: the number of parameters, updated in place
 * index: the first parameter to drop
 * n: the number of parameters to drop
 */

static void dump_remove_params(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], int *count, int index, int n)
{
	int i;


	for (i = index; i < (*count) - n; i++)
		strcpy(params[i], params[i + n]);

	(*count) -= n;
}


/* take the -binary, -bsize and -append options off the parameter list,
 * the option may be given before or after the address and the length
 *
 * params: the parameter list
 * count: the number of parameters, updated in place
 * block_size: the read block size in bytes, zero when absent
 * append: set when -append was given
 * binary: set when -binary was given
 *
 * returns 0 when the options were taken, -1 when one was malformed
 */

static int dump_parse_options(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
			      int *count, uint32_t *block_size, bool *append, bool *binary)
{
	int i;

	char *end;


	for (i = 0; i < (*count); i++) {
		if (strcmp(params[i], "-binary") == 0) {
			(*binary) = true;
			dump_remove_params(params, count, i, 1);
			i--;
			continue;
		}

		if (strcmp(params[i], "-append") == 0) {
			(*append) = true;
			dump_remove_params(params, count, i, 1);
			i--;
			continue;
		}

		if (strcmp(params[i], "-bsize") != 0)
			continue;

		if (i + 1 >= (*count)) {
			printf("The -bsize option needs a value in bytes.\n");
			return -1;
		}

		errno = 0;
		(*block_size) = (uint32_t)strtoul(params[i + 1], &end, 0);
		if (end == params[i + 1] || (*end) != '\0' || (*block_size) == 0) {
			printf("The -bsize option needs a value in bytes.\n");
			return -1;
		}

		dump_remove_params(params, count, i, 2);
		i--;
	}

	return 0;
}


void cli_dump(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;
	uint32_t length;
	uint32_t block_size;

	bool append;
	bool binary;

	const char *path;


	block_size = 0;
	append     = false;
	binary     = false;

	(void)command;

	result = dump_parse_options(params, &param_count, &block_size, &append, &binary);
	if (result < 0)
		return;

	if (param_count < 2 || param_count > 3) {
		printf("  wrong # args: should be \"dump address length ?filename?\"\n");
		return;
	}

	errno = 0;
	if ((addr = parse_parameter(params[0])) == 0 && errno != 0) {
		printf("Parameter 1 must be a positive integer.\n");
		return;
	}

	if ((length = parse_parameter(params[1])) == 0) {
		printf("Parameter 2 must be a positive integer.\n");
		return;
	}

	if (param_count == 3) {
		path = params[2];
	} else {
		if (binary)
			path = DUMP_DEFAULT_BINARY_PATH;
		else
			path = DUMP_DEFAULT_PATH;
	}

	dump_run(addr, length, path, block_size, append, binary);
}
