/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/batch.c
 *
 * @brief batch command
 *
 * The 'batch' verb of the console command line interface: executes the
 * commands of a batch file through the command stream runner.
 */

#include <string.h>

#include <cli.h>


/* take the batch options off the parameter list: -echo echoes every
 * command line of the file as it is executed and -prefix ?string? prints
 * a string in front of each echoed line; the prefix has no effect
 * without -echo
 *
 * params: the parameter list
 * count: the number of parameters, updated in place
 * echo: set when the commands are echoed
 * prefix: the echo prefix
 *
 * returns 0 when the options were taken, -1 when one was malformed
 */

static int batch_parse_options(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
			       int *count, bool *echo, char *prefix)
{
	int i;
	int j;
	int consumed;


	for (i = 0; i < (*count); i++) {
		consumed = 1;

		if (strcmp(params[i], "-echo") == 0) {
			(*echo) = true;
		} else if (strcmp(params[i], "-prefix") == 0) {
			if (i + 1 >= (*count)) {
				printf("The -prefix option needs a string.\n");

				return -1;
			}

			snprintf(prefix, MAX_PARAM_LENGTH + 1, "%s", params[i + 1]);

			consumed = 2;
		} else {
			/* the file name and the script arguments that follow
			 * it are not options
			 */
			return 0;
		}

		for (j = i; j < (*count) - consumed; j++)
			strcpy(params[j], params[j + consumed]);

		(*count) -= consumed;
		i -= consumed;
	}

	return 0;
}


void cli_batch(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	bool echo;
	bool echo_set;

	FILE *file;

	char prefix[MAX_PARAM_LENGTH + 1];


	prefix[0] = '\0';

	echo = false;

	if (batch_parse_options(params, &param_count, &echo, prefix) < 0)
		return;

	if (param_count < 1) {
		printf("  wrong # args: should be \"source ?-encoding name? fileName\"\n");

		return;
	}

	file = fopen(params[0], "r");
	if (!file) {
		fprintf(stderr, "Could not open batch file '%s'\n", params[0]);

		return;
	}

	echo_set = false;

	if (echo) {
		uvie_set_command_echo(true);
		echo_set = true;
	}

	uvie_set_command_echo_prefix(prefix);

	result = uvie_run_command_stream(file);
	fclose(file);

	if (echo_set)
		uvie_set_command_echo(false);

	uvie_set_command_echo_prefix("");

	if (result == -1)
		printf("Batch stopped by an exit/quit command.\n");
}
