/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/nolog.c
 *
 * @brief nolog command
 *
 * The 'nolog' verb of the console command line interface: run the
 * command that follows it. uviemon holds no log file, so the output is
 * printed the same way it is printed without nolog.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>


/* join the parameters of the command back into one command line,
 * separated by single spaces
 *
 * params: the parameters to join
 * param_count: the number of parameters
 * line: the joined line, sized by the caller
 * line_len: the size of line
 */

static void nolog_join(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		       int param_count, char *line, size_t line_len)
{
	int i;

	size_t pos;

	const char *sep;


	pos = 0;

	line[0] = '\0';

	for (i = 0; i < param_count; i++) {
		if (i > 0)
			sep = " ";
		else
			sep = "";

		snprintf(line + pos, line_len - pos, "%s%s", sep, params[i]);
		pos = strlen(line);
	}
}


void cli_nolog(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	char line[MAX_PARAMETERS * (MAX_PARAM_LENGTH + 1)];


	(void)command;

	if (param_count < 1) {
		printf("  wrong # args: should be \"nolog cmd ...\"\n");

		return;
	}

	nolog_join(params, param_count, line, sizeof(line));

	parse_input(line);
}
