/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/echo.c
 *
 * @brief echo command
 *
 * The 'echo' verb of the console command line interface: prints the
 * given arguments to the console.
 */

#include <cli.h>


void cli_echo(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	size_t i;

	const char *sep;


	for (i = 0; i < param_count; i++) {
		if (i)
			sep = " ";
		else
			sep = "";

		printf("%s%s", sep, params[i]);
	}

	printf("\n");
}
