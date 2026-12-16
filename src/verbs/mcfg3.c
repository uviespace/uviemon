/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mcfg3.c
 *
 * @brief mcfg3 command
 *
 * The 'mcfg3' command of the console command line interface: print or
 * set the MCFG3 reset value. The command itself is the
 * one of the mcfg1 command in verbs/mcfg1.c, taken on the third of the
 * three memory controller reset registers.
 */

#include <cli.h>


void cli_mcfg3(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	mcfg_execute(command, 2, param_count, params);
}
