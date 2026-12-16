/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mcfg2.c
 *
 * @brief mcfg2 command
 *
 * The 'mcfg2' command of the console command line interface: print or
 * set the MCFG2 reset value. The command itself is the
 * one of the mcfg1 command in verbs/mcfg1.c, taken on the second of the
 * three memory controller reset registers.
 */

#include <cli.h>


void cli_mcfg2(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	mcfg_execute(command, 1, param_count, params);
}
