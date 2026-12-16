/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/wmdio.c
 *
 * @brief wmdio command
 *
 * The 'wmdio' verb of the console command line interface: write one PHY
 * register of a GRETH or MDIOCTRL core. The cores are located through the
 * AMBA plug and play report, and the management interface is driven by the
 * shared GRETH helpers.
 *
 * The value is truncated to its low 16 bits and has no range check. The
 * command parses a PHY address, register address, value and optional core
 * selector.
 */

#include <string.h>

#include <cli.h>
#include <greth.h>


#define WMDIO_MAX_CORES	8

#define WMDIO_PHY_MAX	32

struct wmdio_args {
	uint8_t phy;
	uint8_t reg;
	uint16_t value;
	const char *core;
};


static void wmdio_arity(void)
{
	greth_print("wrong # args: should be \"wmdio  phy reg value ?core#?\"\n");
}


static void wmdio_range(const char *token)
{
	greth_print("Bad argument \"%s\" : Argument value out of range\n", token);
}


static bool wmdio_required_int(const char *token, uint8_t *value)
{
	int result;

	uint64_t v;


	result = parse_integer(token, &v);
	if (result == -1) {
		greth_print("expected integer but got \"%s\"\n", token);

		return false;
	}

	if (result == -2) {
		greth_print("integer value too large to represent\n");

		return false;
	}

	if ((v & 0xff) > WMDIO_PHY_MAX) {
		wmdio_range(token);

		return false;
	}

	(*value) = (uint8_t)(v & 0xff);

	return true;
}


static bool wmdio_required_value(const char *token, uint16_t *value)
{
	int result;

	uint64_t v;


	result = parse_integer(token, &v);
	if (result == -1) {
		greth_print("expected integer but got \"%s\"\n", token);

		return false;
	}

	if (result == -2) {
		greth_print("integer value too large to represent\n");

		return false;
	}

	(*value) = (uint16_t)v;

	return true;
}


static int wmdio_parse_required(int count, char params[][MAX_PARAM_LENGTH], struct wmdio_args *args)
{
	args->phy   = 0;
	args->reg   = 0;
	args->value = 0;
	args->core  = NULL;

	if (count >= 1) {
		if (!wmdio_required_int(params[0], &args->phy))
			return -1;
	}

	if (count >= 2) {
		if (!wmdio_required_int(params[1], &args->reg))
			return -1;
	}

	if (count >= 3) {
		if (!wmdio_required_value(params[2], &args->value))
			return -1;
	}

	if (count != 3 && count != 4) {
		wmdio_arity();

		return -1;
	}

	if (count == 4) {
		if (!greth_core_token(params[3])) {
			wmdio_arity();

			return -1;
		}

		args->core = params[3];
	}

	return 0;
}


/**
 * @brief wmdio command
 *
 * @param command the command name, always "wmdio"
 * @param param_count the number of parameters
 * @param params the parameter list, the PHY address, register address,
 * value and the optional core selector
 *
 * The Writing line is printed before the transfer; a successful write is
 * otherwise silent.
 */

void cli_wmdio(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int status;

	uint32_t count;

	struct wmdio_args args;

	const struct greth_core *core;

	struct greth_core cores[WMDIO_MAX_CORES];


	(void)command;

	greth_print_reset();

	if (wmdio_parse_required(param_count, params, &args))
		return;

	count = greth_cores(cores, WMDIO_MAX_CORES);

	core = NULL;

	if (args.core)
		core = greth_lookup(cores, count, args.core);
	else if (count)
		core = &cores[0];

	if (!core) {
		if (args.core)
			greth_print("No core found\n");

		return;
	}

	greth_print("Writing %s: PHY addr: %d  Reg addr: %d  Value: 0x%04x\n",
		    core->name, args.phy, args.reg, args.value);

	status = greth_mdio_write(core->base, args.phy, args.reg, args.value, GRETH_MDIO_HELPER_MS);
	if (status == 0)
		return;

	if (status == 9) {
		greth_print("Timeout!\n");

		return;
	}

	if (status == 10) {
		greth_print("User interrupted!\n");

		return;
	}

	greth_print("%s\n", greth_status_text(status));
}
