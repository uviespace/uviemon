/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/spwrtr.c
 *
 * @brief spwrtr command
 *
 * The 'spwrtr' verb of the console command line interface: report and
 * configure the GRSPW router of the target. The router is located
 * through the AMBA plug and play report of the target; it is absent on
 * the GR712RC. The register layout and the field positions follow the
 * GRSPW router chapter of the GR740 user's manual.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <target.h>


static void spwrtr_print_rtr_cfg(uint32_t val);

#define SPWRTR_RT_ROW_LEN 108

static const char * const spwrtr_rt_list_opts[] = {
	"-physical", "-logical", "-nh", "--"
};

static const char * const spwrtr_rt_mod_opts[] = {
	"-en", "-hd", "-pr", "-sr", "-pd", "--"
};

#define SPWRTR_RT_LIST_OPT_COUNT (sizeof(spwrtr_rt_list_opts) / sizeof(spwrtr_rt_list_opts[0]))

#define SPWRTR_RT_MOD_OPT_COUNT (sizeof(spwrtr_rt_mod_opts) / sizeof(spwrtr_rt_mod_opts[0]))

static const uint8_t spwrtr_map_col[] = {
	0, 25, 27, 29, 31, 33, 35, 37, 39, 41, 43, 46, 49
};


static void spwrtr_reg_hdr(uint32_t addr, const char *name, uint32_t val)
{
	printf("      0x%08x  %-40s0x%08x\n", addr, name, val);
}


static void spwrtr_header(void)
{
	uint32_t i;
	uint32_t count;
	uint32_t index;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	index = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER ||
		    devs[i].device != AMBAPP_GAISLER_SPWROUTER)
			continue;

		printf("  spwrtr%u    %s  %s\n", index, info_sys_vendor(devs[i].vendor),
		       info_sys_device_name(devs[i].vendor, devs[i].device));
		return;
	}
}


static void spwrtr_field(uint32_t msb, uint32_t lsb, const char *name, uint32_t val, const char *desc)
{
	uint32_t mask;
	uint32_t width;

	char bits[16];
	char range[16];


	width = msb - lsb + 1;
	if (width >= 32)
		mask = 0xffffffff;
	else
		mask = (1U << width) - 1;

	if (msb == lsb) {
		snprintf(bits, sizeof(bits), "%2u", msb);
	} else {
		snprintf(range, sizeof(range), "%u:%u", msb, lsb);
		snprintf(bits, sizeof(bits), "%4s", range);
	}

	printf("      %-7s%-22s0x%-18x%-39s\n", bits, name, (val >> lsb) & mask, desc);
}


static void spwrtr_sep(bool *pending)
{
	if ((*pending))
		printf("\n");

	(*pending) = false;
}


static void spwrtr_print_map(uint32_t addr, const char *name, uint32_t map, bool *pending)
{
	spwrtr_sep(pending);
	spwrtr_reg_hdr(addr, name, map);
	spwrtr_field(12, 12, "pe12", map, "Enable port 12");
	spwrtr_field(11, 11, "pe11", map, "Enable port 11");
	spwrtr_field(10, 10, "pe10", map, "Enable port 10");
	spwrtr_field(9, 9, "pe9", map, "Enable port 9");
	spwrtr_field(8, 8, "pe8", map, "Enable port 8");
	spwrtr_field(7, 7, "pe7", map, "Enable port 7");
	spwrtr_field(6, 6, "pe6", map, "Enable port 6");
	spwrtr_field(5, 5, "pe5", map, "Enable port 5");
	spwrtr_field(4, 4, "pe4", map, "Enable port 4");
	spwrtr_field(3, 3, "pe3", map, "Enable port 3");
	spwrtr_field(2, 2, "pe2", map, "Enable port 2");
	spwrtr_field(1, 1, "pe1", map, "Enable port 1");
	spwrtr_field(0, 0, "pd", map, "Packet distribution");
	(*pending) = true;
}


static void spwrtr_info_phys(uint32_t port)
{
	uint32_t map;
	uint32_t ctrl;
	uint32_t ctrl2;
	uint32_t status;

	bool pending;

	char name[64];


	ctrl   = ioread32(0xff880800 + 4 * port);
	ctrl2  = ioread32(0xff880980 + 4 * port);
	status = ioread32(0xff880880 + 4 * port);
	map    = ioread32(0xff880000 + 4 * port);

	pending = false;

	spwrtr_header();

	if (port == 0) {
		spwrtr_sep(&pending);
		snprintf(name, sizeof(name), "Port %2u control (configuration)", port);
		spwrtr_reg_hdr(0xff880800 + 4 * port, name, ctrl);
		spwrtr_field(17, 17, "pl", ctrl, "Packet length truncation");
		spwrtr_field(16, 16, "ts", ctrl, "Time-/int-code trunctation");
		spwrtr_field(9, 9, "tr", ctrl, "Timer enable");
		pending = true;
		spwrtr_sep(&pending);
		snprintf(name, sizeof(name), "Port %2u control 2 (configuration)", port);
		spwrtr_reg_hdr(0xff880980 + 4 * port, name, ctrl2);
		spwrtr_field(31, 24, "sm", ctrl2, "Time/int-code truncation mask");
		spwrtr_field(23, 16, "sv", ctrl2, "Time/int-code truncation value");
		spwrtr_field(15, 15, "or", ctrl2, "Overrun timeout enable");
		pending = true;
		spwrtr_sep(&pending);
		snprintf(name, sizeof(name), "Port %2u status (configuration)", port);
		spwrtr_reg_hdr(0xff880880 + 4 * port, name, status);
		spwrtr_field(31, 31, "eo", status, "Early EOP");
		spwrtr_field(30, 30, "ee", status, "Early EEP");
		spwrtr_field(29, 29, "pl", status, "Packet length truncation");
		spwrtr_field(28, 28, "tt", status, "Time-/int code tick trunctation");
		spwrtr_field(27, 27, "pt", status, "Packet type error");
		spwrtr_field(26, 26, "hc", status, "Header CRC error");
		spwrtr_field(25, 25, "pi", status, "Protocol ID error");
		spwrtr_field(24, 24, "ce", status, "Clear error code");
		spwrtr_field(23, 20, "ec", status, "Error code");
		spwrtr_field(18, 18, "ts", status, "Timeout spill");
		spwrtr_field(11, 7, "ip", status, "Input port");
		spwrtr_field(4, 4, "cp", status, "Clear Spw Pnp error code");
		spwrtr_field(3, 0, "pc", status, "Spw PnP error code");
		pending = true;
		return;
	}

	spwrtr_sep(&pending);
	snprintf(name, sizeof(name), "Port %2u control", port);
	spwrtr_reg_hdr(0xff880800 + 4 * port, name, ctrl);
	spwrtr_field(31, 24, "rd", ctrl, "Run-state clock divisor");
	spwrtr_field(21, 21, "st", ctrl, "Static routing enable");
	spwrtr_field(20, 20, "sr", ctrl, "Spill if not ready");
	spwrtr_field(19, 19, "ad", ctrl, "Auto-disconnect");
	spwrtr_field(18, 18, "lr", ctrl, "Link start on request");
	spwrtr_field(17, 17, "pl", ctrl, "Packet length truncation");
	spwrtr_field(16, 16, "ts", ctrl, "Time-/int-code trunctation");
	spwrtr_field(15, 15, "ic", ctrl, "Int-code enable");
	spwrtr_field(14, 14, "et", ctrl, "Enable external time");
	spwrtr_field(13, 13, "np", ctrl, "No portforce");
	spwrtr_field(12, 12, "ps", ctrl, "Port select");
	spwrtr_field(11, 11, "be", ctrl, "FIFO bridge enable");
	spwrtr_field(10, 10, "di", ctrl, "Disable port");
	spwrtr_field(9, 9, "tr", ctrl, "Timer enable");
	spwrtr_field(8, 8, "pr", ctrl, "Priority");
	spwrtr_field(7, 7, "tf", ctrl, "Transmitter FIFO reset");
	spwrtr_field(6, 6, "rs", ctrl, "Receiver spill");
	spwrtr_field(5, 5, "te", ctrl, "Time-code enable");
	spwrtr_field(3, 3, "ce", ctrl, "Configuration port enable");
	spwrtr_field(2, 2, "as", ctrl, "Autostart");
	spwrtr_field(1, 1, "ls", ctrl, "Link start");
	spwrtr_field(0, 0, "ld", ctrl, "Link disabled");
	pending = true;
	spwrtr_sep(&pending);
	snprintf(name, sizeof(name), "Port %2u control 2", port);
	spwrtr_reg_hdr(0xff880980 + 4 * port, name, ctrl2);
	spwrtr_field(31, 24, "sm", ctrl2, "Time/int-code truncation mask");
	spwrtr_field(23, 16, "sv", ctrl2, "Time/int-code truncation value");
	spwrtr_field(15, 15, "or", ctrl2, "Overrun timeout enable");
	spwrtr_field(14, 14, "ur", ctrl2, "Underrun timeout enable");
	spwrtr_field(12, 12, "at", ctrl2, "Int-ack-code transmit enable");
	spwrtr_field(11, 11, "ar", ctrl2, "Int-ack-code receive enable");
	spwrtr_field(10, 10, "it", ctrl2, "Int-code transmit enable");
	spwrtr_field(9, 9, "ir", ctrl2, "Int-code receive enable");
	spwrtr_field(5, 1, "sd", ctrl2, "Static route destination");
	spwrtr_field(0, 0, "sc", ctrl2, "Static route configuration");
	pending = true;
	spwrtr_sep(&pending);
	snprintf(name, sizeof(name), "Port %2u status", port);
	spwrtr_reg_hdr(0xff880880 + 4 * port, name, status);
	spwrtr_field(31, 30, "pt", status, "Port type");
	spwrtr_field(29, 29, "pl", status, "Packet length truncation");
	spwrtr_field(28, 28, "tt", status, "Time-/int code tick trunctation");
	spwrtr_field(27, 27, "rs", status, "RMAP/Spw PnP spill");
	spwrtr_field(26, 26, "sr", status, "Spill if not ready");
	spwrtr_field(22, 22, "lr", status, "Link start on request");
	spwrtr_field(21, 21, "sp", status, "Spill status");
	spwrtr_field(20, 20, "ac", status, "Active status");
	spwrtr_field(18, 18, "ts", status, "Timeout spill");
	spwrtr_field(17, 17, "me", status, "Memory error");
	spwrtr_field(16, 16, "tf", status, "Transmit FIFO full");
	spwrtr_field(15, 15, "re", status, "Receive FIFO empty");
	spwrtr_field(14, 12, "ls", status, "Link state");
	spwrtr_field(11, 7, "ip", status, "Input port");
	spwrtr_field(6, 6, "pr", status, "Port receive busy");
	spwrtr_field(5, 5, "pb", status, "Port transmit busy");
	spwrtr_field(4, 4, "ia", status, "Invalid address");
	spwrtr_field(3, 3, "ce", status, "Credit error");
	spwrtr_field(2, 2, "er", status, "Escape error");
	spwrtr_field(1, 1, "de", status, "Disconnect error");
	spwrtr_field(0, 0, "pe", status, "Parity error");
	pending = true;
	snprintf(name, sizeof(name), "Port %2u routing table map", port);
	spwrtr_print_map(0xff880000 + 4 * port, name, map, &pending);
}


static void spwrtr_info_logical(uint32_t port)
{
	uint32_t ractrl;
	uint32_t rtpmap;

	bool pending;

	char name[64];


	ractrl = ioread32(0xff880400 + 4 * port);
	rtpmap = ioread32(0xff880000 + 4 * port);

	pending = false;

	spwrtr_header();

	snprintf(name, sizeof(name), "Logical addr. %3u routing table entry", port);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880400 + 4 * port, name, ractrl);
	spwrtr_field(3, 3, "sr", ractrl, "Spill if not ready");
	spwrtr_field(2, 2, "en", ractrl, "Enable");
	spwrtr_field(1, 1, "pr", ractrl, "Priority");
	spwrtr_field(0, 0, "hd", ractrl, "Header deletion");
	pending = true;
	snprintf(name, sizeof(name), "Logical addr. %3u routing table map", port);
	spwrtr_print_map(0xff880000 + 4 * port, name, rtpmap, &pending);
}


static void spwrtr_info_bare(void)
{
	uint32_t val;

	bool pending;


	pending = false;

	spwrtr_header();

	val = ioread32(0xff880a00);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a00, "Router configuration/status", val);
	spwrtr_print_rtr_cfg(val);
	pending = true;

	val = ioread32(0xff880a04);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a04, "Time-code", val);
	spwrtr_field(9, 9, "re", val, "Reset time-code");
	spwrtr_field(8, 8, "en", val, "Enable time-codes");
	spwrtr_field(7, 6, "cf", val, "Time-control flags");
	spwrtr_field(5, 0, "tc", val, "Time-counter");
	pending = true;

	val = ioread32(0xff880a08);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a08, "Version/Instance ID", val);
	spwrtr_field(31, 24, "ma", val, "Major version");
	spwrtr_field(23, 16, "mi", val, "Minor version");
	spwrtr_field(15, 8, "pa", val, "Patch version");
	spwrtr_field(7, 0, "id", val, "Instance ID");
	pending = true;

	val = ioread32(0xff880a0c);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a0c, "Initialization divisor", val);
	spwrtr_field(7, 0, "id", val, "Initialization clock divisor");
	pending = true;

	val = ioread32(0xff880a10);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a10, "Configuration write enable", val);
	spwrtr_field(0, 0, "we", val, "Configuration write enable");
	pending = true;

	val = ioread32(0xff880a14);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a14, "Timer prescaler", val);
	spwrtr_field(15, 0, "rl", val, "Timer prescaler reload");
	pending = true;

	val = ioread32(0xff880a18);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a18, "Interrupt mask", val);
	spwrtr_field(10, 10, "pe", val, "Spw PnP error");
	spwrtr_field(9, 9, "sr", val, "Spill if not ready");
	spwrtr_field(8, 8, "rs", val, "Run-state entry");
	spwrtr_field(7, 7, "tt", val, "Time/int-code tick truncation");
	spwrtr_field(6, 6, "pl", val, "Packet length trunkation");
	spwrtr_field(5, 5, "ts", val, "Timeout spill");
	spwrtr_field(4, 4, "ac", val, "Aux configuration port error");
	spwrtr_field(3, 3, "re", val, "RMAP error");
	spwrtr_field(2, 2, "ia", val, "Invalid address");
	spwrtr_field(1, 1, "le", val, "Link error");
	pending = true;

	val = ioread32(0xff880a1c);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a1c, "Interrupt port mask", val);

	val = ioread32(0xff880a20);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a20, "Interrupt port pending", val);

	val = ioread32(0xff880a24);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a24, "Int-code generation", val);
	spwrtr_field(20, 20, "ua", val, "Int-code generation un-ack mode");
	spwrtr_field(19, 19, "ah", val, "Int-ack-code handling");
	spwrtr_field(18, 18, "it", val, "Interrupt type");
	spwrtr_field(19, 19, "te", val, "Int-ack-code to int-code enable");
	spwrtr_field(16, 16, "en", val, "Int-code generation enable");
	spwrtr_field(4, 0, "in", val, "Interrupt number");
	pending = true;

	val = ioread32(0xff880a28);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a28, "Int-code dist. ISR 0", val);

	val = ioread32(0xff880a2c);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a2c, "Int-code dist. ISR 1", val);

	val = ioread32(0xff880a30);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a30, "Int-code dist. ISR timer reload", val);

	val = ioread32(0xff880a34);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a34, "Int-code dist. ACK-to-INT timer reload", val);

	val = ioread32(0xff880a38);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a38, "Int-code dist. ISR change timer reload", val);

	val = ioread32(0xff880a40);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a40, "Link running status", val);

	val = ioread32(0xff880a44);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a44, "Capability", val);
	spwrtr_field(22, 20, "pf", val, "Port N-char FIFO size");
	spwrtr_field(18, 16, "rm", val, "RMAP maximum data length");
	spwrtr_field(14, 14, "aa", val, "Async. aux time-code/int-code support");
	spwrtr_field(13, 13, "ax", val, "Aux time-code/int-code support");
	spwrtr_field(12, 12, "dp", val, "Dual-port support");
	spwrtr_field(11, 11, "id", val, "Interrupt dist. support");
	spwrtr_field(10, 10, "sd", val, "SpaceWire-D support");
	spwrtr_field(9, 5, "pc", val, "Port packet counter bits");
	spwrtr_field(4, 0, "cc", val, "Port character counter bits");
	pending = true;

	val = ioread32(0xff880a50);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a50, "Spw PnP device vendor/product id", val);
	spwrtr_field(31, 16, "vi", val, "Spw PnP vendor ID");
	spwrtr_field(15, 0, "pi", val, "Spw PnP product ID");
	pending = true;

	val = ioread32(0xff880a54);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a54, "Spw PnP unit device/product id", val);
	spwrtr_field(31, 16, "vi", val, "Spw PnP unit vendor ID");
	spwrtr_field(15, 0, "pi", val, "Spw PnP unit product ID");
	pending = true;

	val = ioread32(0xff880a58);
	spwrtr_sep(&pending);
	spwrtr_reg_hdr(0xff880a58, "Spw PnP unit serial number", val);
}


static void spwrtr_print_rtr_cfg(uint32_t val)
{
	spwrtr_field(31, 27, "sp", val, "SpaceWire ports");
	spwrtr_field(26, 22, "ap", val, "AMBA ports");
	spwrtr_field(21, 17, "fp", val, "FIFO ports");
	spwrtr_field(15, 15, "sr", val, "Static routing enable");
	spwrtr_field(14, 14, "pe", val, "SpaceWire Plug-and-Play enable");
	spwrtr_field(13, 13, "ic", val, "ISR change timer enable");
	spwrtr_field(12, 12, "is", val, "Dist. int. code selection routine");
	spwrtr_field(11, 11, "ip", val, "Dist. int. code priority");
	spwrtr_field(10, 10, "ai", val, "Aux dist. int. enable");
	spwrtr_field(9, 9, "at", val, "Aux time-code enable");
	spwrtr_field(8, 8, "ie", val, "Dist. int. code enable");
	spwrtr_field(7, 7, "re", val, "Reset");
	spwrtr_field(6, 6, "ee", val, "Enable extended dist. int.");
	spwrtr_field(5, 5, "aa", val, "Asynchronous auxiliary interface");
	spwrtr_field(4, 4, "sa", val, "Self addressing enable");
	spwrtr_field(3, 3, "tf", val, "Time-code control flag mode");
	spwrtr_field(2, 2, "me", val, "Memory error");
	spwrtr_field(1, 1, "ta", val, "Timers available");
	spwrtr_field(0, 0, "pp", val, "Plug and Play available");
}


static bool spwrtr_parse_port(const char *arg, long *out)
{
	long val;

	char *end;


	errno = 0;
	val = strtol(arg, &end, 0);

	if (errno != 0 || end == arg || (*end) != '\0')
		return false;

	(*out) = val;

	return true;
}


static bool spwrtr_find_device(const char *devname)
{
	uint32_t i;
	uint32_t count;
	uint32_t index;

	char name[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	index = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_SPWROUTER)
			continue;

		if (devname == NULL)
			return true;

		snprintf(name, sizeof(name), "spwrtr%u", index);

		if (strcmp(devname, name) == 0)
			return true;

		index++;
	}

	return false;
}


static bool spwrtr_is_prefix(const char *arg, const char *word)
{
	size_t len;


	len = strlen(arg);
	if (len > strlen(word))
		return false;

	return strncmp(arg, word, len) == 0;
}


static int spwrtr_match_opt(const char *arg, const char * const *opts, int count)
{
	int i;
	int match;
	int matches;

	size_t len;


	match = -1;
	matches = 0;

	len = strlen(arg);

	for (i = 0; i < count; i++) {
		if (strncmp(opts[i], arg, len) == 0) {
			match = i;
			matches++;
		}
	}

	if (matches == 0)
		return -1;

	if (matches > 1)
		return -2;

	return match;
}


static void spwrtr_rt_header(void)
{
	printf("  PORT EN HD PR PD TYPE   PORT ENABLE MAP\n");
}


static void spwrtr_rt_print_row(uint32_t port, int physical, const char *type,
				uint32_t en, uint32_t hd, uint32_t pr, uint32_t map)
{
	int n;
	int bit;

	char row[SPWRTR_RT_ROW_LEN + 1];
	char tmp[16];


	memset(row, ' ', SPWRTR_RT_ROW_LEN);
	row[SPWRTR_RT_ROW_LEN] = '\0';

	n = snprintf(tmp, sizeof(tmp), "%5u:", port);
	memcpy(row, tmp, n);

	if (physical) {
		n = snprintf(tmp, sizeof(tmp), "%11u", map & 1);
		memcpy(row + 6, tmp, n);
	} else {
		n = snprintf(tmp, sizeof(tmp), " %u  %u  %u  %u", en, hd, pr, map & 1);
		memcpy(row + 6, tmp, n);
	}

	n = snprintf(tmp, sizeof(tmp), "%-6s", type);
	memcpy(row + 19, tmp, n);

	for (bit = 1; bit <= 12; bit++) {
		if (map & (1u << bit)) {
			n = snprintf(tmp, sizeof(tmp), "%d", bit);
			memcpy(row + spwrtr_map_col[bit], tmp, n);
		}
	}

	printf("%s\n", row);
}


static void spwrtr_rt_list(int physical, int logical, int noheader, long start, long end)
{
	uint32_t map;
	uint32_t ctrl;
	uint32_t port;

	const char *port_type;

	uint32_t regs[512];


	if (!noheader)
		spwrtr_rt_header();

	ioread32_buffer(0xff880000, regs, 512);

	for (port = 1; port <= 255; port++) {
		if ((long)port < start || (long)port > end)
			continue;

		map = regs[port];

		if (port <= 12) {
			if (!physical)
				continue;

			if (port <= 8)
				port_type = "SPW";
			else
				port_type = "AMBA";

			spwrtr_rt_print_row(port, 1, port_type, 0, 0, 0, map);
			continue;
		}

		if (port < 32)
			continue;

		if (!logical)
			continue;

		ctrl = regs[256 + port];
		spwrtr_rt_print_row(port, 0, "LOGIC", (ctrl >> 2) & 1, ctrl & 1,
				    (ctrl >> 1) & 1, map);
	}
}


static void spwrtr_rt_modify(uint32_t port, int add, int en, int hd, int pr,
			     int sr, int pd, const long *dst, int ndst)
{
	int i;

	uint32_t map;
	uint32_t ctrl;
	uint32_t mask;


	map = ioread32(0xff880000 + 4 * port);

	if (pd)
		mask = 1u;
	else
		mask = 0u;

	for (i = 0; i < ndst; i++) {
		if (dst[i] >= 0 && dst[i] < 32)
			mask |= 1u << dst[i];
	}

	if (add)
		map |= mask;
	else
		map &= ~mask;

	iowrite32(0xff880000 + 4 * port, map);

	ctrl = 0;

	if (port >= 32) {
		ctrl = ioread32(0xff880400 + 4 * port);

		if (en)
			mask = 0x4u;
		else
			mask = 0u;

		if (hd)
			mask |= 0x1u;
		else
			mask |= 0u;

		if (pr)
			mask |= 0x2u;
		else
			mask |= 0u;

		if (sr)
			mask |= 0x8u;
		else
			mask |= 0u;

		if (add)
			ctrl |= mask;
		else
			ctrl &= ~mask;
	}

	iowrite32(0xff880400 + 4 * port, ctrl);
}


static void spwrtr_info_cmd(int argc, char (*argv)[MAX_PARAM_LENGTH])
{
	long port;

	const char *devname;


	devname = NULL;

	if (argc > 0 && spwrtr_find_device(argv[argc - 1])) {
		devname = argv[argc - 1];
		argc--;
	}

	if (!spwrtr_find_device(devname)) {
		printf("  Device not found!\n");

		return;
	}

	if (argc > 1) {
		printf("  wrong # args: should be \"spwrtr info ?port? ?devname?\"\n");

		return;
	}

	if (argc == 0) {
		spwrtr_info_bare();
		return;
	}

	if (!spwrtr_parse_port(argv[0], &port)) {
		printf("  expected integer but got \"%s\"\n", argv[0]);

		return;
	}

	if (port == -1) {
		spwrtr_info_bare();
		return;
	}

	if (port < 0 || port > 255) {
		printf("  Invalid port index!\n");

		return;
	}

	if (port >= 13 && port <= 31)
		return;

	if (port <= 12)
		spwrtr_info_phys((uint32_t)port);
	else
		spwrtr_info_logical((uint32_t)port);
}


static void spwrtr_rt_modify_cmd(int add, int argc, char (*argv)[MAX_PARAM_LENGTH])
{
	int i;
	int j;
	int en;
	int hd;
	int pd;
	int pr;
	int sr;
	int ndst;

	long port;

	long dst[MAX_PARAMETERS];


	en = 0;
	hd = 0;
	pr = 0;
	sr = 0;
	pd = 0;

	ndst = 0;
	i = 0;

	while (i < argc) {
		int match;

		const char *arg;


		arg = argv[i];
		if (arg[0] != '-')
			break;

		match = spwrtr_match_opt(arg, spwrtr_rt_mod_opts, SPWRTR_RT_MOD_OPT_COUNT);
		if (match == -1) {
			printf("  bad watchpoint options \"%s\": must be -en, "
			       "-hd, -pr, -sr, -pd, or --\n", arg);

			return;
		}

		if (match == -2) {
			printf("  ambiguous watchpoint options \"%s\": must be "
			       "-en, -hd, -pr, -sr, -pd, or --\n", arg);

			return;
		}

		if (strcmp(spwrtr_rt_mod_opts[match], "--") == 0) {
			i++;
			break;
		}

		if (strcmp(spwrtr_rt_mod_opts[match], "-en") == 0)
			en = 1;
		else if (strcmp(spwrtr_rt_mod_opts[match], "-hd") == 0)
			hd = 1;
		else if (strcmp(spwrtr_rt_mod_opts[match], "-pr") == 0)
			pr = 1;
		else if (strcmp(spwrtr_rt_mod_opts[match], "-sr") == 0)
			sr = 1;
		else
			pd = 1;

		i++;
	}

	if (i < argc && spwrtr_find_device(argv[argc - 1]))
		argc--;

	if (argc - i < 1) {
		if (add) {
			printf("  wrong # args: should be \"spwrtr rt add "
			       "?options? port ?dst...? ?devname?\"\n");
		} else {
			printf("  wrong # args: should be \"spwrtr rt remove "
			       "?options? port ?dst...? ?devname?\"\n");
		}

		return;
	}

	if (!spwrtr_parse_port(argv[i], &port)) {
		printf("  expected integer but got \"%s\"\n", argv[i]);

		return;
	}

	for (j = i + 1; j < argc; j++) {
		if (!spwrtr_parse_port(argv[j], &dst[ndst])) {
			printf("  expected integer but got \"%s\"\n", argv[j]);

			return;
		}

		ndst++;
	}

	if (port < 0 || port > 255)
		return;

	spwrtr_rt_modify((uint32_t)port, add, en, hd, pr, sr, pd, dst, ndst);
}


static void spwrtr_rt_list_cmd(int argc, char (*argv)[MAX_PARAM_LENGTH])
{
	int i;
	int nports;
	int logical;
	int noheader;
	int physical;

	long end;
	long start;

	long ports[2];


	nports = 0;
	physical = 1;
	logical = 1;
	noheader = 0;

	i = 0;

	while (i < argc) {
		int match;

		const char *arg;


		arg = argv[i];
		if (arg[0] != '-')
			break;

		match = spwrtr_match_opt(arg, spwrtr_rt_list_opts, SPWRTR_RT_LIST_OPT_COUNT);
		if (match == -1) {
			printf("  bad watchpoint options \"%s\": must be "
			       "-physical, -logical, -nh, or --\n", arg);

			return;
		}

		if (match == -2) {
			printf("  ambiguous watchpoint options \"%s\": must be "
			       "-physical, -logical, -nh, or --\n", arg);

			return;
		}

		if (strcmp(spwrtr_rt_list_opts[match], "--") == 0) {
			i++;
			break;
		}

		if (strcmp(spwrtr_rt_list_opts[match], "-physical") == 0) {
			physical = 1;
			logical  = 0;
		} else if (strcmp(spwrtr_rt_list_opts[match], "-logical") == 0) {
			physical = 0;
			logical  = 1;
		} else {
			noheader = 1;
		}

		i++;
	}

	if (i < argc && spwrtr_find_device(argv[argc - 1]))
		argc--;

	if (argc - i > 2) {
		printf("  wrong # args: should be \"spwrtr rt ?options? "
		       "?port? ?endport? ?devname?\"\n");

		return;
	}

	for (; i < argc; i++) {
		if (!spwrtr_parse_port(argv[i], &ports[nports])) {
			printf("  expected integer but got \"%s\"\n", argv[i]);

			return;
		}

		nports++;
	}

	if (nports == 0) {
		start = 1;
		end   = 255;
	} else {
		start = ports[0];

		if (nports == 2)
			end = ports[1];
		else
			end = ports[0];
	}

	spwrtr_rt_list(physical, logical, noheader, start, end);
}


static void spwrtr_rt_cmd(int argc, char (*argv)[MAX_PARAM_LENGTH])
{
	if (!spwrtr_find_device(NULL)) {
		printf("  Device not found!\n");

		return;
	}

	if (argc >= 1 && argv[0][0] != '-') {
		if (spwrtr_is_prefix(argv[0], "add")) {
			spwrtr_rt_modify_cmd(1, argc - 1, argv + 1);
			return;
		}

		if (spwrtr_is_prefix(argv[0], "remove")) {
			spwrtr_rt_modify_cmd(0, argc - 1, argv + 1);
			return;
		}
	}

	spwrtr_rt_list_cmd(argc, argv);
}


void cli_spwrtr(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	(void)command;

	if (param_count < 1) {
		printf("  wrong # args: should be \"spwrtr subcommand ?arguments ..?\"\n");

		return;
	}

	if (spwrtr_is_prefix(params[0], "rt")) {
		spwrtr_rt_cmd(param_count - 1, params + 1);
		return;
	}

	if (spwrtr_is_prefix(params[0], "info")) {
		spwrtr_info_cmd(param_count - 1, params + 1);
		return;
	}

	printf("  bad subcommand \"%s\": must be rt or info\n", params[0]);
}
