/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/timer.c
 *
 * @brief timer command
 *
 * The 'timer' verb of the console command line interface: display the
 * registers of a GRLIB modular timer unit (GPTIMER) or of a timer unit
 * with latches (GRTIMER). The device carries a 16- or 8-bit prescaler,
 * a configuration register that holds the number of 32-bit timers and
 * one counter, reload and control register per timer. The device is
 * located through the AMBA plug and play report of the target, and the
 * register layout follows the GRLIB IP Core user's manual v2026.2
 * (GPTIMER and GRTIMER chapters).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_reg.h>
#include <info_sys.h>
#include <target.h>


#define TIMER_SCALER_VALUE	0x00

#define TIMER_SCALER_RELOAD	0x04

#define TIMER_CONFIG		0x08

#define TIMER_BASE		0x10

#define TIMER_STRIDE		0x10

#define TIMER_VALUE		0x00

#define TIMER_RELOAD		0x04

#define TIMER_CTRL		0x08

#define TIMER_CONFIG_COUNT	0x00000007

#define TIMER_CTRL_ENABLED	0x00000001

#define TIMER_CTRL_IRQENABLED	0x00000008

#define TIMER_CTRL_IRQPENDING	0x00000010

#define TIMER_CTRL_CHAINED	0x00000020


static const char *timer_label(uint16_t device)
{
	if (device == AMBAPP_GAISLER_GPTIMER)
		return "GPTimer";

	return "GRTimer";
}


/* instance name of the device: the 'gptimer' or 'grtimer' prefix followed
 * by its instance number, as listed by 'info sys'
 */

static bool timer_find(const char *name, struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t count;
	uint32_t gptimer;
	uint32_t grtimer;

	char instance[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	gptimer = 0;
	grtimer = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_GPTIMER) {
			snprintf(instance, sizeof(instance), "gptimer%u", gptimer);
			gptimer++;
		} else if (devs[i].device == AMBAPP_GAISLER_GRTIMER) {
			snprintf(instance, sizeof(instance), "grtimer%u", grtimer);
			grtimer++;
		} else {
			continue;
		}

		if (strcmp(name, instance) == 0) {
			(*dev) = devs[i];

			return true;
		}
	}

	return false;
}


/* control register flags, in the order the report prints them */

static void timer_ctrl(uint32_t ctrl)
{
	printf("    Ctrl  : 0x%08x [ ", ctrl);

	if (ctrl & TIMER_CTRL_ENABLED)
		printf("enabled ");

	if (ctrl & TIMER_CTRL_IRQENABLED)
		printf("IRQenabled ");

	if (ctrl & TIMER_CTRL_IRQPENDING)
		printf("IRQpending ");

	if (ctrl & TIMER_CTRL_CHAINED)
		printf("chained ");

	printf("]\n");
}


static void timer_print(const struct ambapp_dev *dev)
{
	uint32_t i;
	uint32_t base;
	uint32_t count;
	uint32_t value;
	uint32_t config;
	uint32_t offset;
	uint32_t reload;


	base = dev->base;

	printf("  %s device at 0x%08x\n", timer_label(dev->device), base);

	value  = ioread32(base + TIMER_SCALER_VALUE);
	reload = ioread32(base + TIMER_SCALER_RELOAD);
	config = ioread32(base + TIMER_CONFIG);

	printf("  Scaler value : 0x%08x (%10u)\n", value, value);
	printf("  Scaler reload: 0x%08x (%10u)\n", reload, reload);
	printf("  Config       : 0x%08x\n", config);

	count = config & TIMER_CONFIG_COUNT;

	for (i = 0; i < count; i++) {
		offset = TIMER_BASE + i * TIMER_STRIDE;

		value  = ioread32(base + offset + TIMER_VALUE);
		reload = ioread32(base + offset + TIMER_RELOAD);

		printf("  Timer %i\n", (int)i);
		printf("    Value : 0x%08x (%10u)\n", value, value);
		printf("    Reload: 0x%08x (%10u)\n", reload, reload);

		timer_ctrl(ioread32(base + offset + TIMER_CTRL));
	}
}


static bool timer_first(struct ambapp_dev *dev, char *instance, size_t size)
{
	uint32_t i;
	uint32_t count;
	uint32_t gptimer;
	uint32_t grtimer;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	gptimer = 0;
	grtimer = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_GPTIMER) {
			snprintf(instance, size, "gptimer%u", gptimer);
			gptimer++;
		} else if (devs[i].device == AMBAPP_GAISLER_GRTIMER) {
			snprintf(instance, size, "grtimer%u", grtimer);
			grtimer++;
		} else {
			continue;
		}

		(*dev) = devs[i];

		return true;
	}

	return false;
}


static bool timer_print_first(void)
{
	struct ambapp_dev dev;

	char instance[32];


	if (!timer_first(&dev, instance, sizeof(instance)))
		return false;

	timer_print(&dev);

	return true;
}


/**
 * @brief timer command
 *
 * @param command the command name, always "timer"
 * @param param_count the number of parameters
 * @param params the parameter list, the optional device name
 *
 * Without a parameter the first timer device of the report is printed,
 * optionally the device named by an 'info sys' instance name (gptimerN or
 * grtimerN) is printed instead. The 'reg' subcommand prints the register
 * report of the selected device, or of the first timer device when no
 * devname is given. An argument that names no timer instance is answered
 * with the wrong-arguments message.
 */

void cli_timer(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	struct ambapp_dev dev;

	char instance[32];

	const char *selector[1];


	if (param_count > 0 && strcmp(params[0], "reg") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s reg ?devname#?\"\n", command);

			return;
		}

		if (param_count == 2) {
			if (!timer_find(params[1], &dev)) {
				printf("  wrong # args: should be \"%s reg ?devname?\"\n", command);

				return;
			}

			selector[0] = params[1];
		} else {
			if (!timer_first(&dev, instance, sizeof(instance))) {
				printf("  Device not found!\n");

				return;
			}

			selector[0] = instance;
		}

		info_reg(selector, 1, true, false, false, false);

		return;
	}

	if (param_count > 1) {
		printf("  wrong # args: should be \"%s ?devname?\"\n", command);

		return;
	}

	if (param_count == 0) {
		if (!timer_print_first())
			printf("  Device not found!\n");

		return;
	}

	if (!timer_find(params[0], &dev)) {
		printf("  wrong # args: should be \"%s ?devname?\"\n", command);

		return;
	}

	timer_print(&dev);
}
