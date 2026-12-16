/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/irq.c
 *
 * @brief irq command
 *
 * The 'irq' verb of the console command line interface: inspect the
 * multiprocessor interrupt controller, force an interrupt line, and
 * report or set the IRQ(A)MP controller routing, timestamp and watchdog
 * extensions. The controller is located through the AMBA plug and play
 * report of the target (GR712RC-UM v2.17 ch. 8.3, IRQ(A)MP chapters of
 * the GRLIB IP Core user's manual).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_reg.h>
#include <info_sys.h>
#include <target.h>


#define IRQMP_APB_STRIDE	0x1000

#define IRQMP_FORCE_REG		0x08

#define IRQMP_WDOG_REG		0x1c

#define IRQMP_ROUTING_REG	0x20

#define IRQMP_ROUTE_REG		0x24

#define IRQMP_TSTAMP_REG	0x104

#define IRQMP_TSTAMP_STRIDE	0x10

#define IRQMP_TSTAMP_SIZE	0x100

#define IRQMP_IRQ_MAX		15

#define IRQMP_NAME_LENGTH	32

struct irq_device {
	char name[IRQMP_NAME_LENGTH];
	uint32_t base;
	uint32_t size;
	uint8_t ver;
};

static int32_t irq_selected = 0;


static uint32_t irq_devices(struct irq_device *devices, uint32_t max)
{
	uint32_t e;
	uint32_t i;
	uint32_t n;
	uint32_t apb;
	uint32_t count;

	const struct ambapp_dev *dev;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];
	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);
	count = 0;

	for (i = 0; i < e; i++) {
		dev = &devs[entries[i].i];
		if (dev->vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (dev->device != AMBAPP_GAISLER_IRQMP)
			continue;

		if (count >= max)
			break;

		snprintf(devices[count].name, IRQMP_NAME_LENGTH, "%s", entries[i].name);

		devices[count].base = info_sys_apb_base(devs, n, &entries[i]);

		if (entries[i].apb < n)
			apb = entries[i].apb;
		else
			apb = entries[i].i;

		devices[count].size = devs[apb].mask + 1;
		devices[count].ver  = dev->ver;
		count++;
	}

	return count;
}


static uint32_t irq_nctrl(uint32_t base)
{
	return (ioread32(base + IRQMP_ROUTING_REG) >> 28) + 1;
}


static bool irq_selector(const char *selector, const struct irq_device *devices,
			 uint32_t ndev, bool device_only,
			 const struct irq_device **device, int32_t *index)
{
	unsigned long value;

	uint32_t i;

	char *end;
	char *base;
	char *copy;
	char *save;
	char *suffix;


	if (ndev == 0)
		return false;

	if (selector)
		copy = strdup(selector);
	else
		copy = strdup("");

	if (!copy)
		return false;

	save = NULL;
	base = strtok_r(copy, ":", &save);
	if (base)
		suffix = strtok_r(NULL, ":", &save);
	else
		suffix = NULL;

	if (!base) {
		(*device) = &devices[0];
		(*index)  = irq_selected;
		free(copy);

		return true;
	}

	(*device) = NULL;

	for (i = 0; i < ndev; i++) {
		if (strcmp(devices[i].name, base) != 0)
			continue;

		(*device) = &devices[i];
		break;
	}

	if (!(*device)) {
		free(copy);

		return false;
	}

	if (!suffix) {
		if (selector[strlen(base)] != '\0') {
			free(copy);

			return false;
		}

		(*index) = irq_selected;
		free(copy);

		return true;
	}

	if (device_only) {
		free(copy);

		return false;
	}

	value = strtoul(suffix, &end, 0);

	if ((*end) != '\0') {
		free(copy);

		return false;
	}

	(*index) = (int32_t)(uint32_t)value;
	free(copy);

	return true;
}


static bool irq_number(const char *text, uint32_t *number)
{
	int result;

	uint64_t value;


	result = parse_integer(text, &value);
	if (result == -2) {
		printf("  integer value too large to represent\n");

		return false;
	}

	if (result < 0) {
		printf("  expected integer but got \"%s\"\n", text);

		return false;
	}

	(*number) = (uint32_t)value;

	return true;
}


static void irq_reg(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t ndev;

	bool selected;

	const char *devname;

	const struct irq_device *device;

	char selector[64];

	struct irq_device devices[AMBAPP_IDENT_MAX];

	const char *selectors[1];


	if (param_count > 2) {
		printf("  wrong # args: should be \"irq reg ?devname?\"\n");

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 2)
		devname = params[1];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, false, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq reg ?devname?\"\n");

		return;
	}

	if (index < 0 || (uint32_t)index >= irq_nctrl(device->base))
		return;

	if (device->ver >= 4) {
		snprintf(selector, sizeof(selector), "%s::%d", device->name, index);
		selectors[0] = selector;
		info_reg(selectors, 1, false, false, false, false);

		return;
	}

	selectors[0] = device->name;
	info_reg(selectors, 1, false, false, false, false);
}


static void irq_force(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t irq;
	uint32_t ndev;

	bool selected;

	const char *devname;

	const struct irq_device *device;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count < 2 || param_count > 3) {
		printf("  wrong # args: should be \"irq force irq devname\"\n");

		return;
	}

	if (!irq_number(params[1], &irq))
		return;

	if (irq > IRQMP_IRQ_MAX) {
		printf("  Bad argument \"%s\" : Argument value out of range\n", params[1]);

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 3)
		devname = params[2];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, false, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq force irq devname\"\n");

		return;
	}

	if (index < 0 || (uint32_t)index >= irq_nctrl(device->base))
		return;

	iowrite32(device->base + (uint32_t)index * IRQMP_APB_STRIDE + IRQMP_FORCE_REG,
		  (uint32_t)1 << irq);
}


static void irq_ctrl(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	int32_t index;

	uint32_t ndev;
	uint32_t nctrl;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count < 2) {
		printf("\n   Selected internal controller: %d", irq_selected);

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);
	if (ndev == 0)
		return;

	nctrl = irq_nctrl(devices[0].base);
	result = parse_integer32(params[1], &index);
	if (result == -2) {
		printf("  integer value too large to represent\n");
	} else if (result == -3) {
		printf("  integer value too large to represent as non-long integer\n");
	} else if (result < 0) {
		printf("  expected integer but got \"%s\"\n", params[1]);
	} else if (index < 0 || (uint32_t)index >= nctrl) {
		printf("  Invalid selection: %d (number of internal "
		       "controllers: %d)\n", index, (int)nctrl);
	} else {
		irq_selected = index;
	}
}


static void irq_routing(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t asmp;
	uint32_t base;
	uint32_t ndev;
	uint32_t nctrl;
	uint32_t select1;
	uint32_t select2;

	bool selected;

	const char *state;
	const char *devname;

	const struct irq_device *device;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count > 2) {
		printf("  wrong # args: should be \"irq routing ?devname?\"\n");

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 2)
		devname = params[1];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, false, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq routing ?devname?\"\n");

		return;
	}

	if (irq_nctrl(device->base) <= 1) {
		printf("  Only available for IRQ(A)MP controller with several "
		       "internal controllers\n");

		return;
	}

	base    = device->base + (uint32_t)index * IRQMP_APB_STRIDE;
	asmp    = ioread32(base + IRQMP_ROUTING_REG);
	select1 = ioread32(base + IRQMP_ROUTING_REG + 0x04);
	select2 = ioread32(base + IRQMP_ROUTING_REG + 0x08);
	nctrl   = (asmp >> 28) + 1;

	printf("  ASMP control register:  0x%08x\n", asmp);
	printf("  IRQCSEL 0-7 register:   0x%08x\n", select1);
	printf("  IRQCSEL 8-15 register:  0x%08x\n\n", select2);
	printf("  Decode of ASMP control register:\n");
	printf("  \tNumber of internal controllers (NCTRL+1): %d\n", (int)nctrl);

	if ((asmp >> 1) & 1)
		state = "Enabled";
	else
		state = "Disabled";

	printf("  \tInter-controller Force: %s\n", state);

	if (asmp & 1)
		state = "Yes";
	else
		state = "No";

	printf("  \tRouting locked: %s\n", state);
}


static void irq_tstamp(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t set;
	uint32_t addr;
	uint32_t base;
	uint32_t ndev;
	uint32_t count;

	bool selected;

	const char *devname;

	const struct irq_device *device;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count > 2) {
		printf("  wrong # args: should be \"irq tstamp ?devname?\"\n");

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 2)
		devname = params[1];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, false, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq tstamp ?devname?\"\n");

		return;
	}

	count = 0;

	if (device->size > IRQMP_TSTAMP_SIZE)
		count = ioread32(device->base + IRQMP_TSTAMP_REG) >> 27;

	if (count == 0) {
		printf("  No timestamp register set available!\n");

		return;
	}

	base = device->base + (uint32_t)index * IRQMP_APB_STRIDE + IRQMP_TSTAMP_REG;

	for (set = 0; set < count; set++) {
		addr = base + set * IRQMP_TSTAMP_STRIDE;

		printf("  Interrupt timestamp %d register: 0x%08x\n", (int)set, ioread32(addr));
		printf("  Interrupt assertion timestamp %d register: "
		       "0x%08x\n", (int)set, ioread32(addr + 0x04));
		printf("  Interrupt acknowledge timestamp %d register: "
		       "0x%08x\n", (int)set, ioread32(addr + 0x08));
	}
}


static void irq_wdog(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t base;
	uint32_t ndev;
	uint32_t value;

	bool selected;

	const char *devname;

	const struct irq_device *device;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count > 2) {
		printf("  wrong # args: should be \"irq wdog ?devname?\"\n");

		return;
	}

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 2)
		devname = params[1];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, false, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq wdog ?devname?\"\n");

		return;
	}

	base = device->base + (uint32_t)index * IRQMP_APB_STRIDE;
	value = ioread32(base + IRQMP_WDOG_REG);

	printf("  Watchdog control register:  0x%08x", value);
	printf("Decode of watchdog control register:\n");
	printf("  \tNumber of watchdog inputs: %d\n", (int)(value >> 27));
	printf("  \tWatchdog interrupt: %d\n", (int)((value >> 16) & 0x0f));
	printf("  \tWatchdog mask 0x%04x", value & 0xffff);
}


static void irq_route(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t cpu;
	int32_t ctrl;
	int32_t ncpu;
	int32_t index;
	int32_t nctrl;

	uint32_t addr;
	uint32_t ndev;
	uint32_t word;

	bool selected;

	const char *devname;

	const struct irq_device *device;

	struct irq_device devices[AMBAPP_IDENT_MAX];


	if (param_count < 3 || param_count > 4) {
		printf("  wrong # args: should be \"irq route cpu ctrl devname\"\n");

		return;
	}

	if (!irq_number(params[1], &word))
		return;

	cpu = (int32_t)word;

	if (!irq_number(params[2], &word))
		return;

	ctrl = (int32_t)word;

	ndev = irq_devices(devices, AMBAPP_IDENT_MAX);

	if (param_count == 4)
		devname = params[3];
	else
		devname = NULL;

	selected = irq_selector(devname, devices, ndev, true, &device, &index);
	if (!selected) {
		printf("  wrong # args: should be \"irq route cpu ctrl devname\"\n");

		return;
	}

	nctrl = (int32_t)irq_nctrl(device->base);
	if (nctrl <= 1) {
		printf("  Only available for IRQ(A)MP controller with several "
		       "internal controllers!\n");

		return;
	}

	if (ctrl < 0 || ctrl >= nctrl) {
		printf("  Specified internal controller %d does not exist!\n", ctrl);

		return;
	}

	ncpu = (int32_t)target_get_cpu_count();
	if (cpu < 0 || cpu >= ncpu) {
		printf("  Specified CPU %d does not exist!\n", cpu);

		return;
	}

	word = ioread32(device->base + IRQMP_ROUTING_REG);
	if (word & 1) {
		printf("  Unknown error!\n");

		return;
	}

	addr = device->base + IRQMP_ROUTE_REG + 4 * ((uint32_t)cpu / 8);
	word = ioread32(addr);
	word &= ~((uint32_t)0x0f << (28 - 4 * ((uint32_t)cpu % 8)));
	word |= (uint32_t)ctrl << (28 - 4 * ((uint32_t)cpu % 8));
	iowrite32(addr, word);

	printf("  Routed processor %d to internal interrupt controller %d\n", cpu, ctrl);
}


/**
 * @brief irq command
 *
 * @param command the command name, always "irq"
 * @param param_count the number of parameters, the first is the
 * subcommand
 * @param params the parameter list
 *
 * The subcommand 'reg' prints the interrupt controller registers of the
 * selected internal controller, 'force' forces an interrupt line,
 * 'ctrl' shows or selects the internal controller register interface,
 * and 'routing', 'tstamp' and 'wdog' report the IRQ(A)MP routing,
 * timestamp and watchdog extensions. 'route' routes a processor to an
 * internal controller on an IRQ(A)MP controller.
 */

void cli_irq(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	if (param_count < 1) {
		printf("  wrong # args: should be \"irq ctrl|force|reg|route|"
		       "routing|tstamp|wdog ?arguments ..?\"\n");

		return;
	}

	if (strcmp(params[0], "reg") == 0) {
		irq_reg(param_count, params);

		return;
	}

	if (strcmp(params[0], "force") == 0) {
		irq_force(param_count, params);

		return;
	}

	if (strcmp(params[0], "ctrl") == 0) {
		irq_ctrl(param_count, params);

		return;
	}

	if (strcmp(params[0], "routing") == 0) {
		irq_routing(param_count, params);

		return;
	}

	if (strcmp(params[0], "tstamp") == 0) {
		irq_tstamp(param_count, params);

		return;
	}

	if (strcmp(params[0], "wdog") == 0) {
		irq_wdog(param_count, params);

		return;
	}

	if (strcmp(params[0], "route") == 0) {
		irq_route(param_count, params);

		return;
	}

	printf("  bad subcommand \"%s\": must be ctrl, force, reg, "
	       "route, routing, tstamp, or wdog\n", params[0]);
}
