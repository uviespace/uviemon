/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/import.c
 *
 * @brief import command
 *
 * The 'import' verb of the console command line interface: load Lua
 * extension scripts from a directory and register the commands they
 * provide.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <lua_script.h>


void cli_import(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int count;


	if (param_count != 2 || strcmp(params[0], "lua") != 0) {
		printf("  wrong # args: should be \"%s lua <directory>\"\n", command);

		return;
	}

	count = lua_script_import_directory(params[1]);
	if (count < 0)
		return;

	if (count == 1)
		printf("Imported 1 Lua command from %s\n", params[1]);
	else
		printf("Imported %d Lua commands from %s\n", count, params[1]);
}
