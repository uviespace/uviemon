/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/ambapp.c
 *
 * @brief ambapp command
 *
 * The 'ambapp' verb of the console command line interface: lists all
 * AMBA plug and play devices.
 */

#include <cli.h>
#include <info_sys.h>


void cli_ambapp(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	ambapp_list();
}
