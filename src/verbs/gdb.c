/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/gdb.c
 *
 * @brief gdb command
 *
 * The 'gdb' verb of the console command line interface: start, inspect
 * and stop the native GDB Remote Serial Protocol server and reset or
 * synchronize the target around a GDB session.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>
#include <gdb_server.h>
#include <gdb_target.h>


static void gdb_print_start_error(int error)
{
	char text[256];


	printf("  %s\n", gdb_service_error_text(error, text, sizeof(text)));
}


static void gdb_print_status(void)
{
	enum gdb_server_state state;

	int port;


	state = gdb_service_get_state();
	port  = gdb_service_get_port();

	switch (state) {
	case GDB_SERVER_STOPPED:
		printf("  GDB Service is stopped\n");
		break;
	case GDB_SERVER_WAITING:
		printf("  GDB Service is waiting for incoming connection\n");
		printf("  Port: %d\n", port);
		break;
	case GDB_SERVER_CONNECTED:
		printf("  GDB Service is running\n");
		printf("  Port: %d\n", port);
		break;
	}
}


void cli_gdb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	long port;

	char *end;


	if (param_count > 1) {
		printf("  wrong # args: should be \"%s ?port?\"\n", command);

		return;
	}

	if (param_count == 0) {
		int ret;


		ret = gdb_service_start(-1);
		if (ret != GDB_SERVER_OK) {
			gdb_print_start_error(ret);

			return;
		}

		printf("  Started GDB service on port %d.\n", gdb_service_get_port());

		return;
	}

	if (strcmp(params[0], "status") == 0) {
		gdb_print_status();

		return;
	}

	if (strcmp(params[0], "stop") == 0) {
		if (gdb_service_stop() == 0)
			printf("  GDB server stopped successfully.\n");
		else
			printf("  Failed to stop the GDB service.\n");

		return;
	}

	if (strcmp(params[0], "reset") == 0) {
		if (gdb_service_reset() != 0)
			printf("  Failed to reset the GDB service.\n");

		return;
	}

	if (strcmp(params[0], "postload") == 0) {
		if (gdb_service_postload() != 0)
			printf("  Failed GDB postload.\n");

		return;
	}

	errno = 0;
	port = strtol(params[0], &end, 10);
	if (errno != 0 || end == params[0] || (*end) != '\0' ||
	    !gdb_server_port_valid((int)port)) {
		printf("  The GDB port must be between %u and %u.\n",
		       GDB_SERVER_MIN_PORT, GDB_SERVER_MAX_PORT);

		return;
	}

	{
		int ret;


		ret = gdb_service_start((int)port);
		if (ret != GDB_SERVER_OK) {
			gdb_print_start_error(ret);

			return;
		}

		printf("  Started GDB service on port %d.\n", gdb_service_get_port());
	}
}
