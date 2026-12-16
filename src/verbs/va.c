/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/va.c
 *
 * @brief va command
 */

#include <cli.h>
#include <mmu_walk.h>


void cli_va(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	(void)command;

	mmu_translate_command("mmu va", param_count, params, false);
}
