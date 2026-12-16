/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/edcl.c
 *
 * @brief edcl command
 *
 * The 'edcl' verb of the console command line interface: print or set the
 * EDCL (Ethernet debug communication link) IP and MAC address of an
 * Ethernet MAC. The MAC is located through the AMBA plug and play report.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>
#include <greth.h>
#include <target.h>


#define EDCL_MAX_CORES		8

#define EDCL_CONTROL		0x00

#define EDCL_CLIP		0x1c

#define EDCL_MAC_MSB		0x28

#define EDCL_MAC_LSB		0x2c

#define EDCL_CTRL_EA		(1U << 31)

#define EDCL_CTRL_ED		(1U << 14)

#define EDCL_CTRL_DD		(1U << 12)


static bool edcl_devname(const char *token, int32_t *index)
{
	long long value;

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

	value = strtoll(token + 5, NULL, 10);
	(*index) = (int32_t)(uint32_t)value;

	return (*index) <= 64;
}


static bool edcl_part(const char **text, uint64_t *value)
{
	uint32_t d;
	uint32_t base;

	uint64_t v;

	bool any;

	const char *p;


	p = (*text);
	base = 10;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
		base = 8;
	}

	v = 0;
	any = false;

	while ((*p)) {
		if ((*p) >= '0' && (*p) <= '9')
			d = (uint32_t)((*p) - '0');
		else if (base == 16 && (*p) >= 'a' && (*p) <= 'f')
			d = (uint32_t)((*p) - 'a') + 10;
		else if (base == 16 && (*p) >= 'A' && (*p) <= 'F')
			d = (uint32_t)((*p) - 'A') + 10;
		else
			break;

		if (d >= base)
			return false;

		if (v > (UINT64_MAX - d) / base)
			return false;

		v = v * base + d;
		any = true;
		p++;
	}

	if (!any)
		return false;

	(*text)  = p;
	(*value) = v;

	return true;
}


static bool edcl_ip(const char *text, uint32_t *value)
{
	uint32_t i;
	uint32_t n;

	uint64_t v;

	uint64_t part[4];


	n = 0;

	while (1) {
		if (n == 4)
			return false;

		if (!edcl_part(&text, &part[n]))
			return false;

		n++;

		if (!(*text))
			break;

		if ((*text) != '.')
			return false;

		text++;
	}

	switch (n) {
	case 1:
		if (part[0] > 0xffffffffULL)
			return false;

		v = part[0];
		break;
	case 2:
		if (part[0] > 0xff || part[1] > 0xffffff)
			return false;

		v = (part[0] << 24) | part[1];
		break;
	case 3:
		if (part[0] > 0xff || part[1] > 0xff || part[2] > 0xffff)
			return false;

		v = (part[0] << 24) | (part[1] << 16) | part[2];
		break;
	default:
		for (i = 0; i < 4; i++) {
			if (part[i] > 0xff)
				return false;
		}

		v = (part[0] << 24) | (part[1] << 16) | (part[2] << 8) | part[3];
		break;
	}

	(*value) = (uint32_t)v;

	return true;
}


static bool edcl_mac_number(const char *text, uint64_t *value)
{
	uint32_t d;
	uint32_t base;

	uint64_t v;

	bool any;

	const char *p;


	p = text;
	base = 10;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
		base = 8;
	}

	v = 0;
	any = false;

	while ((*p)) {
		if ((*p) >= '0' && (*p) <= '9')
			d = (uint32_t)((*p) - '0');
		else if (base == 16 && (*p) >= 'a' && (*p) <= 'f')
			d = (uint32_t)((*p) - 'a') + 10;
		else if (base == 16 && (*p) >= 'A' && (*p) <= 'F')
			d = (uint32_t)((*p) - 'A') + 10;
		else
			return false;

		if (d >= base)
			return false;

		if (v > (0xffffffffffffULL - d) / base)
			return false;

		v = v * base + d;
		any = true;
		p++;
	}

	if (!any)
		return false;

	(*value) = v;

	return true;
}


static bool edcl_mac_groups(const char *text, uint64_t *value)
{
	char sep;

	uint32_t d;
	uint32_t i;
	uint32_t v;
	uint32_t digits;

	uint64_t mac;


	mac = 0;
	sep = '\0';

	for (i = 0; i < 6; i++) {
		v = 0;
		digits = 0;

		while ((*text)) {
			if ((*text) >= '0' && (*text) <= '9')
				d = (uint32_t)((*text) - '0');
			else if ((*text) >= 'a' && (*text) <= 'f')
				d = (uint32_t)((*text) - 'a') + 10;
			else if ((*text) >= 'A' && (*text) <= 'F')
				d = (uint32_t)((*text) - 'A') + 10;
			else
				break;

			v = v * 16 + d;
			if (v > 0xff)
				return false;

			digits++;
			text++;
		}

		if (!digits)
			return false;

		mac = (mac << 8) | v;

		if (i == 5) {
			if ((*text))
				return false;

			break;
		}

		if ((*text) != ':' && (*text) != '-')
			return false;

		if (!sep)
			sep = (*text);
		else if ((*text) != sep)
			return false;

		text++;
	}

	(*value) = mac;

	return true;
}


static bool edcl_mac(const char *text, uint64_t *value)
{
	if (edcl_mac_number(text, value))
		return true;

	return edcl_mac_groups(text, value);
}


static void edcl_arity(void)
{
	greth_print("wrong # args: should be \"edcl  ?ip? ?mac? ?devname?\"\n");
}


static void edcl_bad(const char *token)
{
	greth_print("Bad argument \"%s\" : Argument not valid\n", token);
}


static void edcl_status(int status)
{
	greth_print("%s\n", greth_status_text(status));
}


static const struct greth_core *edcl_core(const struct greth_core *cores, uint32_t count, int32_t index)
{
	uint32_t i;


	for (i = 0; i < count; i++) {
		if ((int32_t)cores[i].index == index)
			return &cores[i];
	}

	return NULL;
}


static void edcl_report(const struct greth_core *core)
{
	uint32_t ip;
	uint32_t control;

	uint64_t mac;


	control = ioread32(core->base + EDCL_CONTROL);
	ip      = ioread32(core->base + EDCL_CLIP);
	mac     = ((uint64_t)(ioread32(core->base + EDCL_MAC_MSB) & 0xffff) << 32) |
		  ioread32(core->base + EDCL_MAC_LSB);

	greth_print("Device index: greth%u\n", core->index);
	greth_print("EDCL ip %u.%u.%u.%u\n", (ip >> 24) & 0xff,
		    (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff);
	greth_print("EDCL mac %02x:%02x:%02x:%02x:%02x:%02x\n",
		    (uint32_t)(mac >> 40) & 0xff, (uint32_t)(mac >> 32) & 0xff,
		    (uint32_t)(mac >> 24) & 0xff, (uint32_t)(mac >> 16) & 0xff,
		    (uint32_t)(mac >> 8) & 0xff, (uint32_t)mac & 0xff);
	greth_print("EDCL buffer size %u kB\n", 1U << ((control >> 28) & 7));
}


/**
 * @brief edcl command
 *
 * @param command the command name, always "edcl"
 * @param param_count the number of parameters
 * @param params the parameter list, the optional IP address, MAC address
 * and Ethernet MAC index
 *
 * The bare command reads the EDCL registers of the selected MAC and prints
 * its IP address, MAC address and buffer size. With an IP address the
 * control register is enabled for a non-zero address and disabled for the
 * address zero, the address is written to the EDCL IP register, and the
 * registers that were read back are printed. An optional MAC address is
 * written to the two MAC registers. The optional greth# selects the MAC.
 */

void cli_edcl(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int32_t index;

	uint32_t ip;
	uint32_t count;
	uint32_t control;

	uint64_t mac;

	bool has_ip;
	bool has_mac;
	bool has_core;

	const struct greth_core *core;

	struct greth_core cores[EDCL_MAX_CORES];


	(void)command;

	greth_print_reset();

	mac      = 0;
	ip       = 0;
	has_ip   = false;
	has_mac  = false;
	has_core = false;

	if (param_count > 3) {
		edcl_arity();
		return;
	}

	if (param_count == 1) {
		if (edcl_devname(params[0], &index)) {
			has_core = true;
		} else if (edcl_ip(params[0], &ip)) {
			has_ip = true;
		} else {
			edcl_arity();
			return;
		}
	} else if (param_count == 2) {
		if (edcl_devname(params[1], &index)) {
			has_core = true;

			if (!edcl_ip(params[0], &ip)) {
				edcl_bad(params[0]);
				return;
			}

			has_ip = true;
		} else {
			if (!edcl_ip(params[0], &ip)) {
				edcl_arity();
				return;
			}

			if (!edcl_mac(params[1], &mac)) {
				edcl_arity();
				return;
			}

			has_ip  = true;
			has_mac = true;
		}
	} else if (param_count == 3) {
		if (!edcl_devname(params[2], &index)) {
			edcl_arity();
			return;
		}

		has_core = true;

		if (!edcl_ip(params[0], &ip)) {
			edcl_bad(params[0]);
			return;
		}

		if (!edcl_mac(params[1], &mac)) {
			edcl_arity();
			return;
		}

		has_ip  = true;
		has_mac = true;
	}

	count = greth_cores(cores, EDCL_MAX_CORES);

	if (has_core) {
		core = edcl_core(cores, count, index);
		if (!core) {
			edcl_status(3);
			return;
		}
	} else {
		if (!count) {
			edcl_status(4);
			return;
		}

		core = &cores[0];
	}

	if (core->gated) {
		edcl_status(2);
		return;
	}

	if (!(ioread32(core->base + EDCL_CONTROL) & EDCL_CTRL_EA)) {
		edcl_status(5);
		return;
	}

	if (has_ip) {
		control = ioread32(core->base + EDCL_CONTROL);
		control |= EDCL_CTRL_DD;

		if (ip)
			control &= ~EDCL_CTRL_ED;
		else
			control |= EDCL_CTRL_ED;

		iowrite32(core->base + EDCL_CONTROL, control);
		iowrite32(core->base + EDCL_CLIP, ip);

		if (has_mac) {
			iowrite32(core->base + EDCL_MAC_MSB, (uint32_t)(mac >> 32) & 0xffff);
			iowrite32(core->base + EDCL_MAC_LSB, (uint32_t)mac);
		}
	}

	edcl_report(core);
}
