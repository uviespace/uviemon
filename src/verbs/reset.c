/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/reset.c
 *
 * @brief reset command
 *
 * The 'reset' verb of the console command line interface: resets the
 * DSU state of every processor core of the connected target.
 */

#include <stdio.h>

#include <cli.h>
#include <target.h>


void cli_reset(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;


	(void)command;

	for (i = 0; i < param_count; i++)
		printf("  Warning: Ignoring argument %s\n", params[i]);

	target_reset_all();
}
