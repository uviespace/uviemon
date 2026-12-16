/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mdio.c
 *
 * @brief mdio command
 *
 * The 'mdio' verb of the console command line interface: read one PHY
 * register of a GRETH or MDIOCTRL core, or report the model and link state
 * or the full register file of every accessible PHY. The cores are located
 * through the AMBA plug and play report, and the management interface is
 * driven by the shared GRETH helpers.
 *
 * The command parses a PHY address, register address and optional core
 * selector; the report modes print the model and link state or the full
 * register file of every accessible PHY.
 */

#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <greth.h>


#define MDIO_MAX_CORES		8

#define MDIO_PHY_MAX		32

struct mdio_args {
	uint8_t phy;
	uint8_t reg;
	uint16_t value;
	const char *core;
};

enum mdio_integer {
	MDIO_INT_BAD,
	MDIO_INT_RANGE,
	MDIO_INT_OK
};

static const char * const mdio_reg_names[16] = {
	"Control",
	"Status",
	"PHY Identifier 1",
	"PHY Identifier 2",
	"Auto-neg Advertisement",
	"Auto-neg Link Partner Ability",
	"Auto-neg Expansion",
	"Auto-neg Next Page",
	"Auto-neg Link Partner Next Page Ability",
	"1000Base-T Control",
	"1000Base-T Status",
	"Reserved",
	"Reserved",
	"Reserved",
	"Reserved",
	"Extended Status",
};

static const struct {
	uint32_t id;
	const char *model;
} mdio_models[] = {
	{0x50430c,  "88E1111"},
	{0x88521,   "KSZ9021"},
	{0x88522,   "KSZ9031"},
	{0x8001709, "DP83848C"},
};

static const struct {
	uint32_t oui;
	const char *vendor;
} mdio_vendors[] = {
	{0x5043,  "Marvell"},
	{0x885,   "Micrel"},
	{0x80017, "Texas Instruments"},
};


static bool mdio_greth_token(const char *token)
{
	const char *p;


	if (strncmp(token, "greth", 5))
		return false;

	p = token + 5;
	if ((*p) == '+' || (*p) == '-')
		p++;

	if (!(*p))
		return false;

	while ((*p)) {
		if ((*p) < '0' || (*p) > '9')
			return false;
		p++;
	}

	return true;
}


static bool mdio_mdio_token(const char *token)
{
	const char *p;


	if (strncmp(token, "mdio", 4))
		return false;

	p = token + 4;
	if ((*p) == '+' || (*p) == '-')
		p++;

	if (!(*p))
		return false;

	while ((*p)) {
		if ((*p) < '0' || (*p) > '9')
			return false;
		p++;
	}

	return true;
}


static enum mdio_integer mdio_classify(const char *token, uint8_t *value)
{
	int result;

	uint64_t v;


	result = parse_integer(token, &v);
	if (result)
		return MDIO_INT_BAD;

	if ((v & 0xff) > MDIO_PHY_MAX)
		return MDIO_INT_RANGE;

	(*value) = (uint8_t)(v & 0xff);

	return MDIO_INT_OK;
}


static void mdio_arity(bool write)
{
	if (write)
		greth_print("wrong # args: should be \"wmdio  phy reg value ?core#?\"\n");
	else
		greth_print("wrong # args: should be \"mdio  phy reg ?core#?\"\n");
}


static void mdio_opt_arity(int mode)
{
	if (mode)
		greth_print("wrong # args: should be \"mdio reg ?phy? ?core#?\"\n");
	else
		greth_print("wrong # args: should be \"mdio info ?phy? ?core#?\"\n");
}


static void mdio_range(const char *token)
{
	greth_print("Bad argument \"%s\" : Argument value out of range\n", token);
}


static void mdio_not_int(const char *token)
{
	greth_print("Bad argument \"%s\" : Argument is not a valid integer\n", token);
}


static bool mdio_required_int(const char *token, uint8_t *value)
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

	if ((v & 0xff) > MDIO_PHY_MAX) {
		mdio_range(token);

		return false;
	}

	(*value) = (uint8_t)(v & 0xff);

	return true;
}


static bool mdio_required_value(const char *token, uint16_t *value)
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


static int mdio_parse_required(bool write, int count, char params[][MAX_PARAM_LENGTH], struct mdio_args *args)
{
	args->phy   = 0;
	args->reg   = 0;
	args->value = 0;
	args->core  = NULL;

	if (count >= 1) {
		if (!mdio_required_int(params[0], &args->phy))
			return -1;
	}

	if (count >= 2) {
		if (!mdio_required_int(params[1], &args->reg))
			return -1;
	}

	if (write && count >= 3) {
		if (!mdio_required_value(params[2], &args->value))
			return -1;
	}

	if (write) {
		if (count != 3 && count != 4) {
			mdio_arity(true);

			return -1;
		}

		if (count == 4) {
			if (!greth_core_token(params[3])) {
				mdio_arity(true);

				return -1;
			}

			args->core = params[3];
		}
	} else {
		if (count != 2 && count != 3) {
			mdio_arity(false);

			return -1;
		}

		if (count == 3) {
			if (!greth_core_token(params[2])) {
				mdio_arity(false);

				return -1;
			}

			args->core = params[2];
		}
	}

	return 0;
}


static void mdio_info_dump(const struct greth_core *core, int index, uint32_t phy)
{
	int status;

	uint32_t i;
	uint32_t oui;
	uint32_t both;
	uint32_t number;
	uint32_t model_id;
	uint32_t link_full;
	uint32_t mac_speed;
	uint32_t link_speed;
	uint32_t mac_duplex;

	const char *text;
	const char *model;
	const char *duplex;
	const char *vendor;

	uint16_t regs[16];


	for (i = 0; i < 16; i++) {
		status = greth_mdio_read(core->base, phy, i, &regs[i], GRETH_MDIO_HELPER_MS);
		if (status) {
			greth_print("%s: PHY address %d: %s\n", core->name,
				    phy, greth_status_text(status));

			return;
		}
	}

	if (!(regs[1] & 0x100)) {
		regs[9]  = 0;
		regs[10] = 0;
	}

	oui = (uint32_t)(regs[2] << 6) | (regs[3] >> 10);
	number = (uint32_t)(regs[3] >> 4) & 0x3f;

	model_id = (oui << 8) | number;

	model = NULL;

	for (i = 0; i < 4; i++) {
		if (mdio_models[i].id == model_id)
			model = mdio_models[i].model;
	}

	vendor = NULL;

	for (i = 0; i < 3; i++) {
		if (mdio_vendors[i].oui == oui)
			vendor = mdio_vendors[i].vendor;
	}

	greth_print("%s: PHY address %d\n", core->name, phy);

	if (model)
		greth_print("  Model: %s %s\n", vendor, model);
	else if (vendor)
		greth_print("  Model: %s (0x%02x)\n", vendor, number);
	else
		greth_print("  Model: 0x%x (0x%02x)\n", oui, number);

	if (!(regs[1] & 0x4)) {
		greth_print("  Link: Down\n");

		return;
	}

	if (regs[0] & 0x1000) {
		link_full = 0;

		if ((regs[9] & 0x200) && (regs[10] & 0x800)) {
			link_speed = 1000;
			link_full  = 1;
		} else if ((regs[9] & 0x100) && (regs[10] & 0x400)) {
			link_speed = 1000;
		} else {
			both = (uint32_t)(regs[5] & regs[4]);
			if (both & 0x100) {
				link_speed = 100;
				link_full  = 1;
			} else if (both & 0x80) {
				link_speed = 100;
			} else if (both & 0x60) {
				link_speed = 10;
				link_full  = 1;
			} else {
				greth_print("  Link: Invalid\n");

				return;
			}
		}

		text = "(autoneg on)";
	} else {
		if (regs[0] & 0x40)
			link_speed = 1000;
		else if (regs[0] & 0x2000)
			link_speed = 100;
		else
			link_speed = 10;

		link_full = (regs[0] >> 8) & 1;

		text = "(autoneg off)";
	}

	if (link_full)
		duplex = "Full";
	else
		duplex = "Half";

	greth_print("  Link: %dMbps %s Duplex %s\n", link_speed, duplex, text);

	if (strstr(core->name, "mdio"))
		return;

	greth_mac_speed(core->base, &mac_speed, &mac_duplex);

	if (mac_speed == link_speed && mac_duplex == link_full)
		return;

	if (mac_duplex)
		duplex = "Full";
	else
		duplex = "Half";

	greth_print("  Mismatch with greth%d speed mode (%dMbps %s Duplex)!\n",
		    index, mac_speed, duplex);
}


static void mdio_reg_dump(const struct greth_core *core, uint32_t phy)
{
	int status;

	uint32_t i;

	uint16_t regs[32];


	for (i = 0; i < 32; i++) {
		status = greth_mdio_read(core->base, phy, i, &regs[i], GRETH_MDIO_HELPER_MS);
		if (status) {
			greth_print("%s: PHY address %d: %s", core->name, phy,
				    greth_status_text(status));

			return;
		}
	}

	greth_print("%s PHY address %d\n", core->name, phy);

	for (i = 0; i < 16; i++)
		greth_print("    %2d  %-39s 0x%04x\n", i, mdio_reg_names[i], regs[i]);

	greth_print("    Vendor specific");

	for (i = 16; i < 32; i++) {
		if ((i & 3) == 0)
			greth_print("\n  ");

		greth_print("  %d   0x%04x", i, regs[i]);
	}

	greth_print("\n");
}


static void mdio_run(int mode, const char *core_name, int first_phy)
{
	int n;
	int end;
	int start;
	int status;

	uint16_t value;

	uint32_t phy;
	uint32_t count;

	const struct greth_core *core;

	struct greth_core cores[MDIO_MAX_CORES];


	count = greth_cores(cores, MDIO_MAX_CORES);

	start = 0;
	end   = MDIO_PHY_MAX;

	if (first_phy >= 0) {
		start = first_phy;
		end   = first_phy + 1;
	}

	if (core_name) {
		core = greth_lookup(cores, count, core_name);
		if (!core) {
			greth_print("Device not found!\n");

			return;
		}

		status = greth_mdio_read(core->base, 0, 0, &value, GRETH_MDIO_POLL_MS);
		if (status == 2 || status == 3 || status == 4) {
			greth_print("Device not found!\n");

			return;
		}

		for (phy = (uint32_t)start; phy < (uint32_t)end; phy++) {
			status = greth_mdio_read(core->base, phy, 0, &value, GRETH_MDIO_POLL_MS);
			if (status == 7)
				continue;

			if (mode)
				mdio_reg_dump(core, phy);
			else
				mdio_info_dump(core, (int)core->index, phy);
		}

		return;
	}

	for (n = 0; n < (int)count; n++) {
		status = greth_mdio_read(cores[n].base, 0, 0, &value, GRETH_MDIO_POLL_MS);
		if (status == 4) {
			greth_print("Device not found!\n");

			return;
		}

		if (status == 3)
			return;

		if (status == 2)
			continue;

		if (status == 9) {
			greth_print("%s: Timeout!\n", cores[n].name);
			continue;
		}

		for (phy = (uint32_t)start; phy < (uint32_t)end; phy++) {
			status = greth_mdio_read(cores[n].base, phy, 0, &value, GRETH_MDIO_POLL_MS);
			if (status == 7)
				continue;

			if (mode)
				mdio_reg_dump(&cores[n], phy);
			else
				mdio_info_dump(&cores[n], n, phy);
		}
	}
}


static void mdio_optional(int mode, int count, char params[][MAX_PARAM_LENGTH])
{
	int first;

	uint8_t value;

	const char *last;


	if (count == 0) {
		if (mode)
			first = 0;
		else
			first = -1;

		mdio_run(mode, NULL, first);

		return;
	}

	if (count == 1) {
		if (greth_core_token(params[0])) {
			if (mode)
				first = 0;
			else
				first = -1;

			mdio_run(mode, params[0], first);

			return;
		}

		switch (mdio_classify(params[0], &value)) {
		case MDIO_INT_BAD:
			mdio_opt_arity(mode);

			return;
		case MDIO_INT_RANGE:
			mdio_range(params[0]);

			return;
		case MDIO_INT_OK:
			mdio_run(mode, NULL, value);

			return;
		}
	}

	if (count == 2) {
		if (mdio_greth_token(params[0])) {
			if (greth_core_token(params[1])) {
				mdio_not_int(params[0]);

				return;
			}

			switch (mdio_classify(params[1], &value)) {
			case MDIO_INT_BAD:
				mdio_opt_arity(mode);

				return;
			case MDIO_INT_RANGE:
				mdio_range(params[0]);

				return;
			case MDIO_INT_OK:
				mdio_run(mode, params[0], value);

				return;
			}
		}

		switch (mdio_classify(params[0], &value)) {
		case MDIO_INT_BAD:
			mdio_not_int(params[0]);

			return;
		case MDIO_INT_RANGE:
			mdio_range(params[0]);

			return;
		case MDIO_INT_OK:
			if (!greth_core_token(params[1])) {
				mdio_opt_arity(mode);

				return;
			}

			mdio_run(mode, params[1], value);

			return;
		}
	}

	if (count == 3) {
		if (mdio_greth_token(params[0])) {
			switch (mdio_classify(params[1], &value)) {
			case MDIO_INT_BAD:
				if (greth_core_token(params[2]))
					mdio_not_int(params[0]);
				else
					mdio_opt_arity(mode);

				return;
			case MDIO_INT_RANGE:
				if (mdio_mdio_token(params[2]))
					mdio_not_int(params[0]);
				else
					mdio_range(params[0]);

				return;
			case MDIO_INT_OK:
				if (mdio_mdio_token(params[2])) {
					mdio_not_int(params[0]);

					return;
				}

				if (!mdio_greth_token(params[2])) {
					mdio_opt_arity(mode);

					return;
				}

				mdio_run(mode, params[2], value);

				return;
			}
		}

		if (mdio_mdio_token(params[0])) {
			switch (mdio_classify(params[1], &value)) {
			case MDIO_INT_BAD:
				mdio_not_int(params[0]);

				return;
			case MDIO_INT_RANGE:
				if (mdio_mdio_token(params[2]))
					mdio_range(params[0]);
				else
					mdio_not_int(params[0]);

				return;
			case MDIO_INT_OK:
				if (!mdio_mdio_token(params[2])) {
					mdio_not_int(params[0]);

					return;
				}

				mdio_run(mode, params[2], value);

				return;
			}
		}

		switch (mdio_classify(params[0], &value)) {
		case MDIO_INT_BAD:
			mdio_not_int(params[0]);

			return;
		case MDIO_INT_RANGE:
			mdio_range(params[0]);

			return;
		case MDIO_INT_OK:
			mdio_opt_arity(mode);

			return;
		}
	}

	last = params[count - 1];

	if (mdio_greth_token(params[0])) {
		switch (mdio_classify(params[1], &value)) {
		case MDIO_INT_BAD:
			if (greth_core_token(last))
				mdio_not_int(params[0]);
			else
				mdio_opt_arity(mode);

			return;
		case MDIO_INT_RANGE:
			if (mdio_mdio_token(last))
				mdio_not_int(params[0]);
			else
				mdio_range(params[0]);

			return;
		case MDIO_INT_OK:
			if (mdio_mdio_token(last))
				mdio_not_int(params[0]);
			else
				mdio_opt_arity(mode);

			return;
		}
	}

	if (mdio_mdio_token(params[0])) {
		switch (mdio_classify(params[1], &value)) {
		case MDIO_INT_BAD:
			mdio_not_int(params[0]);

			return;
		case MDIO_INT_RANGE:
			if (mdio_mdio_token(last))
				mdio_range(params[0]);
			else
				mdio_not_int(params[0]);

			return;
		case MDIO_INT_OK:
			if (mdio_mdio_token(last))
				mdio_opt_arity(mode);
			else
				mdio_not_int(params[0]);

			return;
		}
	}

	switch (mdio_classify(params[0], &value)) {
	case MDIO_INT_BAD:
		mdio_not_int(params[0]);

		return;
	case MDIO_INT_RANGE:
		mdio_range(params[0]);

		return;
	case MDIO_INT_OK:
		mdio_opt_arity(mode);

		return;
	}
}


static void mdio_required(const struct mdio_args *args)
{
	int status;

	uint16_t value;

	uint32_t count;

	const struct greth_core *core;

	struct greth_core cores[MDIO_MAX_CORES];


	count = greth_cores(cores, MDIO_MAX_CORES);

	core = NULL;

	if (args->core)
		core = greth_lookup(cores, count, args->core);
	else if (count)
		core = &cores[0];

	if (!core) {
		if (args->core)
			greth_print("No core found\n");

		return;
	}

	value = 0;

	status = greth_mdio_read(core->base, args->phy, args->reg, &value, GRETH_MDIO_HELPER_MS);
	if (status == 0) {
		greth_print("Reading %s: PHY addr: %d  Reg addr: %d  Value: 0x%04x\n", core->name,
			    args->phy, args->reg, value);

		return;
	}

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


/**
 * @brief mdio command
 *
 * @param command the command name, always "mdio"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * The bare form reads one PHY register; the subcommands info and reg scan
 * a PHY or all PHYs of the selected core or of every core.
 */

void cli_mdio(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	struct mdio_args args;


	(void)command;

	greth_print_reset();

	if (param_count >= 1 && !strcmp(params[0], "info")) {
		mdio_optional(0, param_count - 1, &params[1]);

		return;
	}

	if (param_count >= 1 && !strcmp(params[0], "reg")) {
		mdio_optional(1, param_count - 1, &params[1]);

		return;
	}

	if (mdio_parse_required(false, param_count, params, &args))
		return;

	mdio_required(&args);
}
