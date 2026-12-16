/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/shell.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>


/**
 * @brief run one host shell command line
 *
 * @param line the command line after the command name
 *
 * Passes the line to the host system shell and waits for it to finish.
 * The command output and its exit status are left to the shell.
 */

void cli_shell_line(const char *line)
{
	while ((*line) == ' ' || (*line) == '\t')
		line++;

	if ((*line) == '\0') {
		printf("  wrong # args: should be \"shell command ?arg ...?\"\n");

		return;
	}

	fflush(stdout);

	if (system(line) == -1)
		printf("  Failed to run the host command\n");
}


/**
 * @brief shell command
 *
 * @param command the command name, always "shell"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * Joins the parameters and runs the resulting command line in the host
 * system shell. A line that starts with the command name is handled
 * before the parameter split, so its quoting and separators reach the
 * shell as written.
 */

void cli_shell(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int n;

	uint32_t i;

	size_t len;

	const char *sep;

	char line[MAX_PARAMETERS * (MAX_PARAM_LENGTH + 1)];


	(void)command;

	line[0] = '\0';

	len = 0;

	for (i = 0; i < (uint32_t)param_count; i++) {
		if (i)
			sep = " ";
		else
			sep = "";

		n = snprintf(line + len, sizeof(line) - len, "%s%s", sep, params[i]);
		if (n < 0 || (size_t)n >= sizeof(line) - len)
			break;

		len += (size_t)n;
	}

	cli_shell_line(line);
}
