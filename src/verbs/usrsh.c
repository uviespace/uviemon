/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/usrsh.c
 *
 * @brief usrsh command
 *
 * The 'usrsh' verb of the console command line interface: list the user
 * shells of the console. No user shells are created, so the list is
 * always empty.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>


void cli_usrsh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	(void)command;

	if (param_count > 1) {
		printf("  wrong # args: should be \"usrsh subcommand ?arg?\"\n");

		return;
	}

	if (param_count == 1 && strcmp(params[0], "list") != 0) {
		printf("  User shells not supported\n");

		return;
	}

	printf("  No user shells available\n");
}
