/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/walk.c
 *
 * @brief walk command
 */

#include <cli.h>
#include <mmu_walk.h>


void cli_walk(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	(void)command;

	mmu_translate_command("mmu walk", param_count, params, true);
}
