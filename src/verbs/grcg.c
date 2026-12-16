/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/grcg.c
 *
 * @brief grcg command
 *
 * The 'grcg' verb of the console command line interface: control the
 * GRCLKGATE clock gating unit. The unit carries an unlock, a clock
 * enable and a reset register with one bit per gated core, and a write
 * to the enable or the reset register is only applied to the bits that
 * are held in the unlock register. The device is located through the
 * AMBA plug and play report of the target, the register layout follows
 * the GRCLKGATE clock gating unit registers and the gate order of every
 * supported CPU is listed in the decode table of this file.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <address_map.h>
#include <ambapp.h>
#include <cli.h>
#include <clkgate.h>
#include <info_sys.h>
#include <target.h>


#define CLKGATE_UNLOCK	0x00

#define CLKGATE_ENABLE	0x04

#define CLKGATE_RESET	0x08

struct clkgate_gate {
	const char *core;
	const char *description;
};

static const struct clkgate_gate clkgate_gr712rc[] = {
	{"GRETH",    "10/100 Ethernet MAC"},
	{"GRSPW",    "Spacewire link 0"},
	{"GRSPW",    "Spacewire link 1"},
	{"GRSPW",    "Spacewire link 2"},
	{"GRSPW",    "Spacewire link 3"},
	{"GRSPW",    "Spacewire link 4"},
	{"GRSPW",    "Spacewire link 5"},
	{"CAN",      "CAN core 1 & 2"},
	{"SatCAN",   "SatCAN controller"},
	{"GRTM",     "Telemetry Encoder"},
	{"GRTC",     "Telecommand Decoder"},
	{"B1553BRM", "MIL-STD-1553 BRM"}
};

static const struct clkgate_gate clkgate_gr740[] = {
	{"GRETH",   "Ethernet MAC 0"},
	{"GRETH",   "Ethernet MAC 1"},
	{"SPWRTR",  "SpaceWire router"},
	{"PCI",     "PCI (GRPCI, PCIDMA)"},
	{"GR1553B", "MIL-STD-1553B"},
	{"GRCAN",   "CAN core 0 & 1"},
	{"L4STAT",  "LEON4 Statistics"},
	{"APBUART", "UART 0"},
	{"APBUART", "UART 1"},
	{"SPICTRL", "SPI Controller"},
	{"MCTRL",   "PROM/IO"}
};

struct clkgate_info {
	const char *name;
	const struct clkgate_gate *gates;
	uint32_t count;
	bool report;
};

enum clkgate_int_status {
	CLKGATE_INT_OK,
	CLKGATE_INT_BAD,
	CLKGATE_INT_RANGE,
};

static const struct clkgate_info clkgate_info[SUPPORTED_CPUS] = {
	[GR712RC] = {"generic", clkgate_gr712rc,
		     sizeof(clkgate_gr712rc) / sizeof(clkgate_gr712rc[0]),
		     false},
	[GR740]   = {"GR740", clkgate_gr740,
		     sizeof(clkgate_gr740) / sizeof(clkgate_gr740[0]),
		     true},
	/* the GR716 carries two clock gating units whose per-unit gate
	 * order is not decoded here, so their registers are printed without
	 * a gate decode
	 */
	[GR716]   = {"GR716", NULL, 0, false}
};


static const struct clkgate_info *clkgate_table(void)
{
	int cpu_type;


	cpu_type = target_get_connected_cpu_type();
	if (cpu_type < 0 || cpu_type >= SUPPORTED_CPUS)
		cpu_type = 0;

	return &clkgate_info[cpu_type];
}


/* a gate name matches a core name when the two are equal or when one of
 * them is a prefix of the other, so that 'GRETH' selects 'GRETH0'
 */

static bool clkgate_match(const char *gate, const char *core)
{
	size_t len;


	len = strlen(gate);
	if (strncmp(gate, core, len) == 0)
		return true;

	len = strlen(core);

	return strncmp(gate, core, len) == 0;
}


/* gate number of a core: the instance number selects the gate that
 * carries the core name, and an instance beyond the gates of that name
 * falls back to the first one, so that the instances of a core that
 * shares one gate select that gate
 */

static bool clkgate_gate(const char *core, uint32_t instance, uint32_t *gate)
{
	uint32_t i;
	uint32_t first;
	uint32_t found;

	const struct clkgate_info *table;


	table = clkgate_table();
	found = 0;
	first = 0;

	for (i = 0; i < table->count; i++) {
		if (!clkgate_match(table->gates[i].core, core))
			continue;

		if (found == 0)
			first = i;

		if (found == instance) {
			(*gate) = i;

			return true;
		}

		found++;
	}

	if (found == 0)
		return false;

	(*gate) = first;

	return true;
}


/* instance name of the device: the 'grcg' prefix followed by its
 * instance number, as listed by 'info sys'
 */

static bool clkgate_parse_name(const char *name, uint32_t *index)
{
	long num;

	char *end;

	const char *p;


	if (strncmp(name, "grcg", 4) != 0)
		return false;

	p = name + 4;
	if ((*p) == '\0')
		return false;

	num = strtol(p, &end, 10);

	if ((*end) != '\0')
		return false;

	if (num == -1)
		num = 0;

	(*index) = (uint32_t)num;

	return true;
}


/* locate the clock gating unit with the given instance number */

static bool clkgate_find(uint32_t wanted, struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t seen;
	uint32_t count;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	seen = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_CLKGATE)
			continue;

		if (seen == wanted) {
			(*dev) = devs[i];

			return true;
		}

		seen++;
	}

	return false;
}


static enum clkgate_int_status clkgate_parse_int(const char *text, int32_t *value)
{
	uint32_t base;

	uint64_t num;
	uint64_t digit;
	uint64_t limit;

	bool neg;

	const char *p;


	p = text;
	neg = false;

	if ((*p) == '+' || (*p) == '-') {
		neg = ((*p) == '-');
		p++;
	}

	base = 10;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
		base = 2;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
		base = 8;
		p += 2;
	} else if (p[0] == '0' && p[1] != '\0') {
		base = 8;
		p++;
	}

	if ((*p) == '\0')
		return CLKGATE_INT_BAD;

	num = 0;

	if (neg)
		limit = (uint64_t)INT32_MAX + 1;
	else
		limit = (uint64_t)INT32_MAX;

	while ((*p)) {
		if ((*p) >= '0' && (*p) <= '9')
			digit = (uint64_t)((*p) - '0');
		else if ((*p) >= 'a' && (*p) <= 'f')
			digit = (uint64_t)((*p) - 'a' + 10);
		else if ((*p) >= 'A' && (*p) <= 'F')
			digit = (uint64_t)((*p) - 'A' + 10);
		else
			return CLKGATE_INT_BAD;

		if (digit >= base)
			return CLKGATE_INT_BAD;

		if (num > (limit - digit) / base)
			return CLKGATE_INT_RANGE;

		num = num * base + digit;
		p++;
	}

	if (neg)
		(*value) = (int32_t)(0 - num);
	else
		(*value) = (int32_t)num;

	return CLKGATE_INT_OK;
}


/* the gate mask named by a parameter: the keyword 'all' selects every
 * gate of the connected CPU, a number selects a single gate
 */

static bool clkgate_mask(const char *param, uint32_t *mask)
{
	int32_t value;

	enum clkgate_int_status status;

	const struct clkgate_info *table;


	if (strcmp(param, "all") == 0) {
		table = clkgate_table();

		(*mask) = ((uint32_t)1 << table->count) - 1;

		return true;
	}

	status = clkgate_parse_int(param, &value);
	if (status == CLKGATE_INT_BAD) {
		printf("  expected integer but got \"%s\"\n", param);

		return false;
	}

	if (status == CLKGATE_INT_RANGE) {
		printf("  integer value too large to represent\n");

		return false;
	}

	(*mask) = (uint32_t)1 << (uint32_t)(value & 31);

	return true;
}


static void clkgate_print(const struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t base;
	uint32_t count;
	uint32_t reset;
	uint32_t enable;
	uint32_t unlock;

	const char *name;

	const struct clkgate_info *table;


	table = clkgate_table();
	name = table->name;
	count = table->count;
	base = dev->base;

	unlock = ioread32(base + CLKGATE_UNLOCK);
	enable = ioread32(base + CLKGATE_ENABLE);
	reset  = ioread32(base + CLKGATE_RESET);

	printf("%25s%-16s\n", "", name);
	printf("  Unlock register:       0x%08x\n", unlock);
	printf("  Clock enable register: 0x%08x\n", enable);
	printf("  Reset register:        0x%08x\n", reset);
	printf("\n");

	if (!table->report)
		return;

	printf("   GATE  CORE(S)     DESCRIPTION                 UNLOCKED  ENABLED  RESET \n");

	for (i = 0; i < count; i++) {
		printf("    %2d   %-10s  %-26s     %d         %d       %d   \n",
		       (int)i, table->gates[i].core, table->gates[i].description,
		       (int)((unlock >> i) & 1), (int)((enable >> i) & 1), (int)((reset >> i) & 1));
	}
}


/* the enable and the reset register are only written for the bits held
 * in the unlock register, so the write sequence leaves every other gate
 * untouched; a core is taken out of reset while its clock is enabled
 */

static void clkgate_enable(uint32_t base, uint32_t mask)
{
	mask &= ~ioread32(base + CLKGATE_ENABLE);
	if (!mask)
		return;

	iowrite32(base + CLKGATE_UNLOCK, mask);
	iowrite32(base + CLKGATE_RESET, mask);
	iowrite32(base + CLKGATE_ENABLE, mask);
	iowrite32(base + CLKGATE_RESET, 0);
	iowrite32(base + CLKGATE_UNLOCK, 0);
}


static void clkgate_disable(uint32_t base, uint32_t mask)
{
	iowrite32(base + CLKGATE_UNLOCK, mask);
	iowrite32(base + CLKGATE_RESET, mask);
	iowrite32(base + CLKGATE_ENABLE, 0);
	iowrite32(base + CLKGATE_UNLOCK, 0);
}


/* synopsis of the command form whose arguments were rejected: a
 * malformed instance name is reported exactly like a surplus argument,
 * so both paths share one message
 */

static void clkgate_usage(bool clkinfo, const char *subcommand)
{
	if (subcommand)
		printf("  wrong # args: should be \"grcg %s number ?grcg#?\"\n", subcommand);
	else if (clkinfo)
		printf("  wrong # args: should be \"grcg clkinfo ?grcg#?\"\n");
	else
		printf("  wrong # args: should be \"grcg ?grcg#?\"\n");
}


/**
 * @brief clock state of a core of the connected target
 *
 * @param core the gate name of the core as printed by the grcg command
 * @param instance the instance number of that gate
 * @return true when the clock gating unit carries no gate for the core
 *         or when the gate is enabled
 *
 * The gate is decoded from the report of the connected CPU, so a core
 * that the clock gating unit does not list is never gated. The device
 * inventory reports a core whose gate is closed as 'Device is
 * clockgated' and does not reach its registers, so a device lookup
 * shall treat it as absent. Only a version 1 unit carries a gate table;
 * a version 0 unit keeps every device in the inventory.
 */

bool clkgate_core_enabled(const char *core, uint32_t instance)
{
	struct ambapp_dev dev;


	if (!clkgate_find(0, &dev))
		return true;

	return clkgate_core_enabled_at(&dev, core, instance);
}


/**
 * @brief clock state of a core at a given clock gating unit
 *
 * @param unit the clock gating unit plug and play record
 * @param core the gate name of the core as printed by the grcg command
 * @param instance the instance number of that gate
 * @return true when the clock gating unit carries no gate for the core
 *         or when the gate is enabled
 */

bool clkgate_core_enabled_at(const struct ambapp_dev *unit, const char *core, uint32_t instance)
{
	uint32_t gate;
	uint32_t status;


	if (unit->ver == 0)
		return true;

	if (!clkgate_gate(core, instance, &gate))
		return true;

	status = ioread32(unit->base + CLKGATE_ENABLE);
	status = (status >> gate) & 1;

	return !!status;
}


/**
 * @brief grcg command
 *
 * @param command the command name, always "grcg"
 * @param param_count the number of parameters
 * @param params the parameter list, the subcommand and its arguments
 *
 * Without a subcommand, or with the subcommand 'clkinfo', the three
 * registers of the clock gating unit and the decode of their bits are
 * printed. The subcommands 'enable' and 'disable' take a gate number
 * or the keyword 'all' and store the resulting gate mask. In every
 * form the unit is selected by an 'info sys' instance name (grcgN) and
 * defaults to the first one of the report.
 */

void cli_grcg(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int first;

	uint32_t mask;
	uint32_t index;

	bool on;
	bool set;

	struct ambapp_dev dev;

	const char *name;


	first = 0;
	set   = false;
	on    = false;
	mask  = 0;

	if (param_count > 0) {
		if (strcmp(params[0], "clkinfo") == 0) {
			first = 1;
		} else if (strcmp(params[0], "enable") == 0) {
			first = 1;
			set   = true;
			on    = true;
		} else if (strcmp(params[0], "disable") == 0) {
			first = 1;
			set   = true;
			on    = false;
		}
	}

	if (set) {
		if (param_count > 3 || param_count < 2) {
			clkgate_usage(first != 0, params[0]);
			return;
		}

		if (!clkgate_mask(params[1], &mask))
			return;

		if (param_count > 2)
			name = params[2];
		else
			name = NULL;
	} else {
		if (param_count > first + 1) {
			clkgate_usage(first != 0, NULL);
			return;
		}

		if (param_count > first)
			name = params[first];
		else
			name = NULL;
	}

	index = 0;

	if (name && !clkgate_parse_name(name, &index)) {
		if (set)
			clkgate_usage(first != 0, params[0]);
		else
			clkgate_usage(first != 0, NULL);

		return;
	}

	if (!clkgate_find(index, &dev)) {
		if (set)
			printf("  Device %d not found\n", (int)index);
		else
			printf("  Device not found\n");

		return;
	}

	if (!set) {
		clkgate_print(&dev);

		return;
	}

	if (on)
		clkgate_enable(dev.base, mask);
	else
		clkgate_disable(dev.base, mask);
}
