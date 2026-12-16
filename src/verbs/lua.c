/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/lua.c
 *
 * @brief lua command
 *
 * The 'lua' verb of the console command line interface: run a Lua script
 * file with its arguments, or run an inline chunk.
 */

#include <string.h>

#include <cli.h>
#include <lua_script.h>


void cli_lua(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;

	char *args[MAX_PARAMETERS];


	if (param_count < 1) {
		printf("  wrong # args: should be \"%s <script.lua> ?args...?\" "
		       "or \"%s -e <chunk>\"\n", command, command);

		return;
	}

	if (strcmp(params[0], "-e") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"%s -e <chunk>\"\n", command);

			return;
		}

		lua_script_run_chunk(params[1]);

		return;
	}

	for (i = 1; i < param_count; i++)
		args[i - 1] = params[i];

	if (strcmp(params[0], "-") == 0) {
		if (!uvie_standard_input_available()) {
			printf("  lua: standard input belongs to the console; use a file or -e\n");

			return;
		}

		lua_script_run_stdin(param_count - 1, args);

		return;
	}

	lua_script_run_file(params[0], param_count - 1, args);
}
