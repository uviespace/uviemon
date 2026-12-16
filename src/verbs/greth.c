/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/greth.c
 *
 * @brief GRETH management interface and console output helpers
 *
 * The shared device lookup, MDIO transfer and console output of the mdio
 * and wmdio commands. The core list is built from the AMBA plug and play
 * report; the management interface uses the MDIO register at offset 0x10
 * of the core.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <ambapp.h>
#include <clkgate.h>
#include <greth.h>
#include <info_sys.h>
#include <target.h>


static bool greth_print_at_line_start = true;


static uint64_t greth_clock_ms(void)
{
	struct timespec ts;


	clock_gettime(CLOCK_MONOTONIC, &ts);

	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}


static int greth_mdio_wait(uint32_t base, uint64_t start, int32_t timeout_ms, uint16_t *value)
{
	uint32_t mdio;

	uint64_t elapsed;


	while (1) {
		mdio = ioread32(base + GRETH_MDIO_REG);
		elapsed = greth_clock_ms() - start;
		if (timeout_ms > 0 && (int64_t)elapsed >= timeout_ms)
			return 9;

		if (mdio & GRETH_MDIO_BUSY)
			continue;

		if (mdio & GRETH_MDIO_LF)
			return 7;

		if (mdio & GRETH_MDIO_NV)
			return 8;

		if (value)
			(*value) = (uint16_t)(mdio >> 16);

		return 0;
	}
}


static void greth_mdio_command(uint32_t base, uint32_t phy, uint32_t reg, const uint16_t *value)
{
	uint32_t command;


	if (value)
		command = ((uint32_t)(*value) << 16) | 1;
	else
		command = 2;

	command |= ((phy << 11) & 0xffff) | ((reg & 0x1f) << 6);

	iowrite32(base + GRETH_MDIO_REG, command);
}


static const struct ambapp_dev *greth_clkgate(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;


	for (i = 0; i < n; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device == AMBAPP_GAISLER_CLKGATE)
			return &devs[i];
	}

	return NULL;
}


/**
 * @brief clear the console line state
 *
 * Called at command entry so that a partial line left by a previous
 * command does not continue into the new one.
 */

void greth_print_reset(void)
{
	greth_print_at_line_start = true;
}


/**
 * @brief write to the console with the two-space line prefix
 *
 * @param format the printf-style format string
 *
 * The two-space prefix is emitted lazily before the first character of
 * every non-empty line. A blank line gets no prefix, and a write that
 * starts mid-line continues that line without a fresh prefix.
 */

void greth_print(const char *format, ...)
{
	size_t i;
	size_t length;

	va_list ap;

	char buffer[1024];


	va_start(ap, format);
	length = (size_t)vsnprintf(buffer, sizeof(buffer), format, ap);
	va_end(ap);

	if (length >= sizeof(buffer))
		length = sizeof(buffer) - 1;

	for (i = 0; i < length; i++) {
		if (greth_print_at_line_start && buffer[i] != '\n') {
			fputs("  ", stdout);
			greth_print_at_line_start = false;
		}

		putchar(buffer[i]);

		if (buffer[i] == '\n')
			greth_print_at_line_start = true;
	}
}


/**
 * @brief collect the GRETH cores of the target
 *
 * @param cores the destination array
 * @param max the number of entries the array holds
 * @return the number of cores stored
 *
 * The cores are the Gaisler ETHMAC records of the plug and play report,
 * named greth<N> and based at their APB configuration interface. The
 * gated flag records a closed clock gate on a unit whose version lists
 * per-core gates; a version 0 unit is ignored.
 */

uint32_t greth_cores(struct greth_core *cores, uint32_t max)
{
	uint32_t e;
	uint32_t i;
	uint32_t n;
	uint32_t count;

	bool gated;

	const struct ambapp_dev *dev;
	const struct ambapp_dev *unit;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];
	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);
	unit = greth_clkgate(devs, n);

	count = 0;

	for (i = 0; i < e && count < max; i++) {
		dev = &devs[entries[i].i];
		if (dev->vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (dev->device != AMBAPP_GAISLER_ETHMAC)
			continue;

		gated = false;

		if (unit && unit->ver >= 1)
			gated = !clkgate_core_enabled_at(unit, "GRETH", entries[i].num);

		snprintf(cores[count].name, sizeof(cores[count].name), "%s", entries[i].name);
		cores[count].base  = info_sys_apb_base(devs, n, &entries[i]);
		cores[count].index = entries[i].num;
		cores[count].gated = gated;
		count++;
	}

	return count;
}


/**
 * @brief report whether a token has the core selector shape
 *
 * @param token the token to test
 * @return true for greth<N> and mdio<N>, with an optional sign and at
 * least one decimal digit
 */

bool greth_core_token(const char *token)
{
	const char *p;


	if (!strncmp(token, "greth", 5))
		p = token + 5;
	else if (!strncmp(token, "mdio", 4))
		p = token + 4;
	else
		return false;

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


/**
 * @brief look up a core by its exact rendered name
 *
 * @param cores the collected cores
 * @param count the number of collected cores
 * @param name the exact name to match
 * @return the matching core, or NULL
 */

const struct greth_core *greth_lookup(const struct greth_core *cores, uint32_t count, const char *name)
{
	uint32_t i;


	if (!name)
		return NULL;

	for (i = 0; i < count; i++) {
		if (!strcmp(cores[i].name, name))
			return &cores[i];
	}

	return NULL;
}


/**
 * @brief resolve the console text of a status code
 *
 * @param status the status code
 * @return the message of the code, or the generic unknown-error text
 */

const char *greth_status_text(int status)
{
	static const char * const text[] = {
		"",
		"Unknown error occurred",
		"Device not available",
		"Device not found",
		"No core found",
		"Device does not support EDCL",
		"The network address specified is invalid",
		"Functional management link was not detected",
		"Received invalid data",
	};


	if (status > 0 && status <= 8)
		return text[status];

	if (status == 0)
		return text[0];

	return text[1];
}


/**
 * @brief read one PHY register
 *
 * @param base the core base address
 * @param phy the PHY address
 * @param reg the register address
 * @param value the destination of the register value
 * @param timeout_ms the deadline of the whole transfer
 * @return 0 on success, 7 when the management link is absent, 8 on an
 * invalid response, 9 on a timeout
 *
 * The acquire wait drains a pending command, the read command is issued,
 * and the second wait returns the data. A status of 9 or 10 from the
 * first wait skips the command and the second wait.
 */

int greth_mdio_read(uint32_t base, uint32_t phy, uint32_t reg, uint16_t *value, int32_t timeout_ms)
{
	int status;

	uint64_t start;


	if (!base)
		return 7;

	start = greth_clock_ms();
	status = greth_mdio_wait(base, start, timeout_ms, NULL);
	if (status != 9 && status != 10) {
		greth_mdio_command(base, phy, reg, NULL);
		status = greth_mdio_wait(base, start, timeout_ms, value);
	}

	return status;
}


/**
 * @brief write one PHY register
 *
 * @param base the core base address
 * @param phy the PHY address
 * @param reg the register address
 * @param value the register value
 * @param timeout_ms the deadline of the whole transfer
 * @return 0 on success, 7 when the management link is absent, 8 on an
 * invalid response, 9 on a timeout
 *
 * The sequence is the read sequence with the value handed to the command
 * builder and no value output on the second wait.
 */

int greth_mdio_write(uint32_t base, uint32_t phy, uint32_t reg, uint16_t value, int32_t timeout_ms)
{
	int status;

	uint64_t start;


	if (!base)
		return 7;

	start = greth_clock_ms();
	status = greth_mdio_wait(base, start, timeout_ms, NULL);
	if (status != 9 && status != 10) {
		greth_mdio_command(base, phy, reg, &value);
		status = greth_mdio_wait(base, start, timeout_ms, NULL);
	}

	return status;
}


/**
 * @brief decode the MAC speed mode of a core
 *
 * @param base the core base address
 * @param mbps the destination of the speed in Mbit/s
 * @param duplex the destination of the duplex flag, 1 is full
 * @return 0 on success, 7 when the core has no usable base address
 *
 * Speed is bits 8:7 of the control register indexing {10, 100, 1000, 0},
 * duplex is bit 4.
 */

int greth_mac_speed(uint32_t base, uint32_t *mbps, uint32_t *duplex)
{
	uint32_t control;

	static const uint32_t speed[4] = {10, 100, 1000, 0};


	if (!base) {
		(*mbps)   = 0;
		(*duplex) = 0;
		return 7;
	}

	control = ioread32(base);

	(*mbps)   = speed[(control >> 7) & 3];
	(*duplex) = (control >> 4) & 1;

	return 0;
}
