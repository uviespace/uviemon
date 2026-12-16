/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mcfg1.c
 *
 * @brief mcfg1 command
 *
 * The 'mcfg1' command of the console command line interface: print or
 * set the MCFG1 reset value. The register is the first FTMCTRL
 * configuration register of the memory controller base shared by the
 * supported targets (the GR712RC FTMCTRL114, the GR740 FTMCTRL and the
 * GR716 FTMCTRL registers share the same layout). A bare command prints
 * the stored reset value; a value writes the full register, keeps the
 * hardware read-back as the new reset value and prints it. The 'mcfg2'
 * (verbs/mcfg2.c) and 'mcfg3' (verbs/mcfg3.c) commands are the same
 * command on the other two of the three reset registers.
 */

#include <stdlib.h>

#include <cli.h>
#include <target.h>


/* print or set one of the three memory controller reset values
 *
 * @param command the command name, used in the error messages
 * @param index the register the command works on, 0 for MCFG1 up to 2
 * for MCFG3
 * @param param_count the number of parameters
 * @param params the command parameters
 */

void mcfg_execute(const char *command, uint32_t index, int param_count,
		  char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t value;

	char *end;


	if (param_count > 1) {
		printf("  wrong # args: should be \"%s ?value?\"\n", command);

		return;
	}

	if (param_count == 0) {
		/* print the stored reset value without touching the bus */
		printf("  %s: 0x%08x\n", command, target_mcfg_get_reset_value(index));

		return;
	}

	value = (uint32_t)strtoul(params[0], &end, 0);

	if ((*end) != '\0') {
		printf("  expected integer but got \"%s\"\n", params[0]);

		return;
	}

	value = target_mcfg_set_reset_value(index, value);
	printf("  %s: 0x%08x\n", command, value);
}


void cli_mcfg1(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	mcfg_execute(command, 0, param_count, params);
}
