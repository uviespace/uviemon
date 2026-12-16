/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/dccfg.c
 *
 * @brief dccfg command
 *
 * The 'dccfg' verb of the console command line interface: display or
 * set the data cache configuration register of a CPU through ASI 2
 * offset 12 (GR712RC-UM v2.17 ch. 4.5.6). The display and set path is
 * shared with the other cache registers in verbs/cctrl.c.
 */

#include <cli.h>


void cli_dccfg(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	cache_register(command, param_count, params, 0x0c);
}
