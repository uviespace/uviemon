/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    uviemon.h
 *
 * @brief uviemon main routine
 *
 * The main routine running when uviemon is executed: the command line
 * parameters and the console.
 */

#ifndef UVIEMON_H
#define UVIEMON_H

#include <stdbool.h>
#include <stdint.h>


#define VERSION "0.1.0" /* Define some version number */

struct uviemon_cfg {
	long device_index;
	uint16_t clk_divisor;
	const char *backend;
	bool use_rmap;
	bool use_eth;
	bool use_ahbuart;
	bool no_init;
	bool no_break_on_traps;
	bool edac;
	bool uart_forward;
	uint32_t uart_index;
	uint16_t rmap_port;
	char rmap_host[512];
	uint16_t eth_bufsize;
	char eth_host[64];
	uint32_t ahbuart_baud;
	uint32_t ahbuart_timeout;
	char ahbuart_device[256];
	bool gdb_start;
	int gdb_port;
	bool show_device_list;
	bool show_info;
	bool show_help;
	bool echo_commands;
	char autostart_file[512];
	char execute_cmd[512];
};

void console(struct uviemon_cfg *cfg);

int main(int argc, char *argv[]);

#endif /* UVIEMON_H */
