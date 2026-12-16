/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/run.c
 *
 * @brief run command
 *
 * The 'run' verb of the console command line interface: runs the
 * executable that has recently been uploaded to memory on the active
 * CPU core and reports the trap status.
 */

#include <errno.h>
#include <signal.h>
#include <string.h>

#include <cli.h>
#include <target.h>


struct tt_error tt_errors[] = {
	{0x0,	"reset"},
	{0x2b,	"[write_error]: write buffer error"},
	{0x01,	"[instruction_access_error]: Error during instruction fetch"},
	{0x02,	"illegal instruction"},
	{0x03,	"[privileged_instruction]: Execution of privileged instruction in user mode"},
	{0x04,	"[fp_disabled]: FP instruction while FPU disabled"},
	{0x24,	"[cp_disabled]: CP instruction while Co-processor disabled. "
		"The GR712RC does not implement a co-processor and CP "
		"instructions will trigger this trap "},
	{0x0B,	"[watchpoint_detected]: Hardware breakpoint match"},
	{0x05,	"[window_overflow]: SAVE into invalid window"},
	{0x06,	"[window_underflow]: RESTORE into invalid window"},
	{0x20,	"[register_hadrware_error]: Uncorrectable register file EDAC error"},
	{0x07,	"[mem_address_not_aligned]: Memory access to un-aligned address"},
	{0x08,	"[fp_exception]: FPU exception"},
	{0x09,	"[data_access_exception]: Access error during load or store instruction"},
	{0x0A,	"[tag_overflow]: Tagged arithmetic overflow"},
	{0x2A,	"[divide_exception]: Divide by zero"},

	{0x11,	"[interrupt_level_1]: Asynchronous interrupt 1"},
	{0x12,	"[interrupt_level_2]: Asynchronous interrupt 2"},
	{0x13,	"[interrupt_level_3]: Asynchronous interrupt 3"},
	{0x14,	"[interrupt_level_4]: Asynchronous interrupt 4"},
	{0x15,	"[interrupt_level_5]: Asynchronous interrupt 5"},
	{0x16,	"[interrupt_level_6]: Asynchronous interrupt 6"},
	{0x17,	"[interrupt_level_7]: Asynchronous interrupt 7"},
	{0x18,	"[interrupt_level_8]: Asynchronous interrupt 8"},
	{0x19,	"[interrupt_level_9]: Asynchronous interrupt 9"},
	{0x1A,	"[interrupt_level_10]: Asynchronous interrupt 10"},
	{0x1B,	"[interrupt_level_11]: Asynchronous interrupt 11"},
	{0x1C,	"[interrupt_level_12]: Asynchronous interrupt 12"},
	{0x1D,	"[interrupt_level_13]: Asynchronous interrupt 13"},
	{0x1E,	"[interrupt_level_14]: Asynchronous interrupt 14"},
	{0x1F,	"[interrupt_level_15]: Asynchronous interrupt 15"},

	{0x80,	"ok"}
	/* anything larger than 0x80 will be some other software trap
	 * instruction (TA)
	 */
};

struct sigaction run_prev_sigint;


void run_sigint(int sig)
{
	(void)sig;

	target_run_interrupt();
}


void run_sigint_install(void)
{
	struct sigaction act;


	sigemptyset(&act.sa_mask);
	act.sa_handler = run_sigint;
	act.sa_flags   = SA_RESTART;

	sigaction(SIGINT, &act, &run_prev_sigint);
}


void run_sigint_remove(void)
{
	sigaction(SIGINT, &run_prev_sigint, NULL);
}


const char * const get_tt_error_desc(uint32_t error_code)
{
	size_t i;


	for (i = 0; i < sizeof(tt_errors) / sizeof(tt_errors[0]); i++) {
		if (tt_errors[i].error_code == error_code)
			return tt_errors[i].error_desc;
	}

	return "Error code not found";
}


void cli_run(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint8_t tt;

	uint32_t cpu;
	uint32_t count;
	uint32_t address;


	/* the address and the instruction count are optional positional
	 * parameters, in that order
	 */
	if (param_count > 2) {
		printf("run takes at most an address and a count.\n");

		return;
	}

	if (param_count > 1) {
		if ((count = parse_parameter(params[1])) == 0 && errno != 0) {
			printf("Parameter 2 count must be a positive integer.\n");

			return;
		}

		/* the count is a DSU4 single-step facility, not available
		 * here; running the whole program is the closest behaviour,
		 * so the parameter is refused instead of silently ignored
		 */
		printf("The instruction count is not supported, run executes "
		       "until the core stops.\n");

		return;
	}

	if (param_count > 0) {
		if ((address = parse_parameter(params[0])) == 0 && errno != 0) {
			printf("Parameter 1 address must be a positive integer.\n");

			return;
		}
	} else {
		address = 0;
	}

	/* without an address the execution starts at the entry point of
	 * the last loaded object, or at the base of the detected RAM when
	 * nothing has been loaded
	 */
	cpu = target_get_active_cpu();

	run_sigint_install();

	if (param_count > 0)
		tt = target_run_from(cpu, address);
	else
		tt = target_run(cpu);

	run_sigint_remove();

	if (target_run_was_interrupted()) {
		printf(" => Run interrupted by user.\n");

		return;
	}

	if (tt < 0x80) {
		printf(" => Error: hardware trap\n\n");
		printf("tt 0x%02x, %s\n", (uint8_t)tt, get_tt_error_desc(tt));
	} else if (tt == 0x80) {
		printf(" => Run completed successfully.\n");
	} else if (tt > 0x80 && tt <= 0xFF) {
		printf(" => Error: software trap\n\n");
		printf("tt 0x%02x, [trap_instruction]: Software trap "
		       "instruction (TA)\n", (uint8_t)tt);
	} else {
		printf(" => Error: unknown trap\n\n");
		printf("tt 0x%02x, [unknown]: unknown trap\n", (uint8_t)tt);
	}
}
