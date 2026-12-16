/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/scan.c
 *
 * @brief scan command
 *
 * The 'scan' verb of the console command line interface: scans for the
 * number of and all available IR opcodes on the device.
 */

#include <cli.h>
#include <jtag.h>


void cli_scan(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint8_t irl;


	/* grab IR length, it's always (needs to be) 6 so I could skip this
	 * technically
	 */
	irl = scan_IR_length();

	/* debug function: scan for the number of and all available opcodes on
	 * the device
	 */
	scan_instruction_codes(irl);
}
