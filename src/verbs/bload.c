/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/bload.c
 *
 * @brief bload command
 *
 * The 'bload' verb of the console command line interface: upload a raw
 * binary file into the target memory. It is an alias of 'load -binary',
 * so the command itself is the upload of the load command in
 * verbs/load.c, taken with the raw-binary interpretation forced.
 */

#include <cli.h>


void cli_bload(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	load_execute(command, param_count, params, true);
}
