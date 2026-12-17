/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    uviemon.c
 *
 * @brief uviemon main routine
 *
 * The main routine running when uviemon is executed: the command line
 * parameters and the console.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <readline/history.h>
#include <readline/readline.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <ahbuart_backend.h>
#include <cli.h>
#include <eth_backend.h>
#include <gdb_server.h>
#include <gdb_target.h>
#include <jtag.h>
#include <lua_script.h>
#include <rmap_backend.h>
#include <target.h>
#include <timelock.h>
#include <uviemon.h>
#include <uviemon_io.h>


/* the cable the JTAG transport opens when --jtag-cable is absent: the
 * same index the switch names explicitly, so a bare invocation follows
 * the one path of --jtag-cable 0
 */

#define JTAG_CABLE_DEFAULT 0

static FILE *autostart_stream;


static void print_usage(const char *prog, struct uviemon_cfg *cfg)
{
	printf("\nUsage: %s [OPTIONS]\n", prog);
	printf("  --help                    This list of all available commands\n");
	printf("  --info                    Version numbers and driver info\n");
	printf("  --jtag-list               List all available FTDI JTAG cables\n");
	printf("  --jtag-cable <num>        Open console using the JTAG cable <num> (default %d)\n",
	       JTAG_CABLE_DEFAULT);
	printf("  --batch <file>            Run the commands in <file> at start-up\n");
	printf("  --execute <command>       Run <command> at start-up\n");
	printf("  --echo                    Echo the commands in a batch file at start-up\n");
#ifdef UVIEMON_D2XX
	printf("  --ftdi [libftdi|d2xx]     Use the libftdi1 transport backend (default)\n");
	printf("  --d2xx                    Use the FTDI D2XX transport backend\n");
#else
	printf("  --ftdi [libftdi]          Use the libftdi1 transport backend (default)\n");
#endif
	printf("  --ftdifreq <div>          Set the FTDI TCK clock divisor, TCK =\n");
	printf("                           60 MHz / (2 * (1 + div)) (default %u)\n", cfg->clk_divisor);
	printf("  --rmap [HOST[:PORT]]      Talk RMAP over the GRESB protocol\n");
	printf("                           (TCP, default %s:%u)\n",
	       RMAP_BACKEND_DEFAULT_HOST, RMAP_BACKEND_DEFAULT_PORT);
	printf("  --eth [<ip>]              Use the Ethernet EDCL debug link\n");
	printf("                           (default %s)\n", ETH_BACKEND_DEFAULT_HOST);
	printf("  --eth-bufsize <kB>        Force the EDCL total buffer size\n");
	printf("                           (1, 2, 4, 8, 16, 32 or 64, default %u)\n",
	       ETH_BACKEND_DEFAULT_BUFSIZE);
	printf("  --ahbuart [<device>]      Use an AHBUART serial debug link\n");
	printf("                           (default %s)\n", AHBUART_BACKEND_DEFAULT_DEVICE);
	printf("  --baud <rate>             Set the AHBUART host baud rate (default %u)\n",
	       AHBUART_BACKEND_DEFAULT_BAUD);
	printf("  --uart-timeout <ms>       Set the AHBUART response timeout (default %u)\n",
	       AHBUART_BACKEND_DEFAULT_TIMEOUT_MS);
	printf("  --gdb [<port>]            Start the GDB remote server at start-up\n");
	printf("                           (TCP, default %u)\n", GDB_SERVER_DEFAULT_PORT);
	printf("  -ni, --no-init            Attach without target initialization\n");
	printf("  -nb, --no-break-on-traps  Do not break on error traps (BZ)\n");
	printf("  -edac, --edac             Enable EDAC in memory controllers that support it\n");
	printf("  -u [<num>], --uart [<num>]\n");
	printf("                            Forward the console I/O of UART <num>\n");
	printf("                            to this console (default 0)\n");
	printf("\n");
}


static void show_info(void)
{
	printf("Debug monitor for LEON SPARC processors.\n\n");
	printf("Source Code: https://github.com/uviespace/UVIEMON\n\n");

	if (backend_get())
		backend_get()->show_info();

	printf("uviemon version: %s\n\n", VERSION);
}


static void cfg_init(struct uviemon_cfg *cfg)
{
	cfg->device_index      = JTAG_CABLE_DEFAULT;
	cfg->clk_divisor       = JTAG_CLK_DIVISOR_DEFAULT;
	cfg->backend           = "ftdi";
	cfg->use_rmap          = false;
	cfg->use_eth           = false;
	cfg->use_ahbuart       = false;
	cfg->no_init           = false;
	cfg->no_break_on_traps = false;
	cfg->edac              = false;
	cfg->uart_forward      = false;
	cfg->uart_index        = 0;
	cfg->rmap_port         = RMAP_BACKEND_DEFAULT_PORT;
	cfg->rmap_host[0]      = '\0';
	cfg->eth_bufsize       = ETH_BACKEND_DEFAULT_BUFSIZE;
	cfg->eth_host[0]       = '\0';
	cfg->ahbuart_baud      = AHBUART_BACKEND_DEFAULT_BAUD;
	cfg->ahbuart_timeout   = AHBUART_BACKEND_DEFAULT_TIMEOUT_MS;
	cfg->ahbuart_device[0] = '\0';
	cfg->gdb_start         = false;
	cfg->gdb_port          = -1;
	cfg->show_device_list  = false;
	cfg->show_info         = false;
	cfg->show_help         = false;
	cfg->echo_commands     = false;
	cfg->autostart_file[0] = '\0';
	cfg->execute_cmd[0]    = '\0';
}


static void opt_jtag_cable(struct uviemon_cfg *cfg)
{
	long tmp;

	char *endp;


	errno = 0;
	tmp = strtol(optarg, &endp, 10);
	if (errno != 0 || (*endp) != '\0') {
		fprintf(stderr, "Could not parse device number: %s\n", optarg);

		exit(EXIT_FAILURE);
	}

	cfg->device_index = tmp;
}


static void opt_jtag_list(struct uviemon_cfg *cfg)
{
	cfg->show_device_list = true;
}


static void opt_info(struct uviemon_cfg *cfg)
{
	cfg->show_info = true;
}


static void opt_help(struct uviemon_cfg *cfg)
{
	cfg->show_help = true;
}


static void opt_batch(struct uviemon_cfg *cfg)
{
	snprintf(cfg->autostart_file, sizeof(cfg->autostart_file), "%s", optarg);
}


static void opt_execute(struct uviemon_cfg *cfg)
{
	snprintf(cfg->execute_cmd, sizeof(cfg->execute_cmd), "%s", optarg);
}


static void opt_echo(struct uviemon_cfg *cfg)
{
	cfg->echo_commands = true;
}


static bool valid_backend(const char *backend)
{
#ifdef UVIEMON_D2XX
	return strcmp(backend, "ftdi") == 0 || strcmp(backend, "libftdi") == 0 ||
	       strcmp(backend, "d2xx") == 0;
#else
	return strcmp(backend, "ftdi") == 0 || strcmp(backend, "libftdi") == 0;
#endif
}


/* the transport registry in jtag.c knows the backend only as "ftdi" */

static const char *normalize_backend(const char *backend)
{
	if (strcmp(backend, "libftdi") == 0)
		return "ftdi";

	return backend;
}


static void opt_ftdi(struct uviemon_cfg *cfg)
{
	if (optarg)
		cfg->backend = optarg;
	else
		cfg->backend = "ftdi";

	if (!valid_backend(cfg->backend)) {
#ifdef UVIEMON_D2XX
		fprintf(stderr, "--ftdi only accepts 'libftdi' or 'd2xx' as an argument\n");
#else
		fprintf(stderr, "--ftdi only accepts 'libftdi' as an argument\n");
#endif

		exit(EXIT_FAILURE);
	}

	cfg->backend = normalize_backend(cfg->backend);
}


#ifdef UVIEMON_D2XX
static void opt_d2xx(struct uviemon_cfg *cfg)
{
	cfg->backend = "d2xx";
}


#endif

/* --ftdifreq sets the MPSSE TCK clock divisor of the FTDI cable; the
 * cable counts the 60 MHz master clock down to TCK = 60 MHz / (2 * (1 +
 * div)), so a divisor of 0 is the 30 MHz the serialiser can clock and
 * the largest one the slowest
 */

static void opt_ftdifreq(struct uviemon_cfg *cfg)
{
	long tmp;

	char *endp;


	errno = 0;
	tmp = strtol(optarg, &endp, 0);
	if (errno != 0 || endp == optarg || (*endp) != '\0' || tmp < 0 || tmp > 0xFFFF) {
		fprintf(stderr, "The FTDI clock divisor must be between 0 and 65535: %s\n", optarg);

		exit(EXIT_FAILURE);
	}

	cfg->clk_divisor = (uint16_t)tmp;
}


/* --rmap takes an optional <host[:port]> argument; a NULL argument keeps
 * the defaults (<localhost>:1234)
 */

static void opt_rmap(struct uviemon_cfg *cfg, const char *arg)
{
	char *sep;

	char rmap_arg[512];


	cfg->use_rmap = true;

	if (!arg)
		return;

	if (strlen(arg) >= sizeof(rmap_arg)) {
		fprintf(stderr, "RMAP host name is too long: %s\n", arg);

		exit(EXIT_FAILURE);
	}

	strcpy(rmap_arg, arg);

	sep = strchr(rmap_arg, ':');
	if (sep) {
		long tmp;

		char *endp;


		(*sep) = '\0';

		errno = 0;
		tmp = strtol(sep + 1, &endp, 10);
		if (errno != 0 || (*endp) != '\0' || tmp < 1 || tmp > 65535) {
			fprintf(stderr, "Could not parse RMAP port in '%s'.\n", arg);

			exit(EXIT_FAILURE);
		}

		cfg->rmap_port = (uint16_t)tmp;
	}

	snprintf(cfg->rmap_host, sizeof(cfg->rmap_host), "%s", rmap_arg);
}


/* --eth takes an optional target IPv4 address argument; a NULL argument
 * keeps the default (192.168.0.51)
 */

static void opt_eth(struct uviemon_cfg *cfg, const char *arg)
{
	struct in_addr addr;


	cfg->use_eth = true;

	if (!arg)
		return;

	if (inet_pton(AF_INET, arg, &addr) != 1) {
		fprintf(stderr, "Could not parse Ethernet target IP address: %s\n", arg);

		exit(EXIT_FAILURE);
	}

	snprintf(cfg->eth_host, sizeof(cfg->eth_host), "%s", arg);
}


/* --eth-bufsize forces the EDCL total buffer size in kB; it bounds the
 * data payload of one EDCL request (GR740 14.6.4)
 */

static void opt_eth_bufsize(struct uviemon_cfg *cfg)
{
	long tmp;

	char *endp;


	errno = 0;
	tmp = strtol(optarg, &endp, 10);
	if (errno != 0 || endp == optarg || (*endp) != '\0' ||
	    (tmp != 1 && tmp != 2 && tmp != 4 && tmp != 8 && tmp != 16 && tmp != 32 && tmp != 64)) {
		fprintf(stderr, "The EDCL buffer size must be 1, 2, 4, 8, 16, 32 or 64: %s\n", optarg);

		exit(EXIT_FAILURE);
	}

	cfg->eth_bufsize = (uint16_t)tmp;
}


/* --ahbuart takes an optional serial device path and selects the AHBUART
 * debug interface; a NULL argument keeps the default device
 */

static void opt_ahbuart(struct uviemon_cfg *cfg, const char *arg)
{
	cfg->use_ahbuart = true;

	if (!arg)
		return;

	if (strlen(arg) >= sizeof(cfg->ahbuart_device)) {
		fprintf(stderr, "AHBUART device path is too long: %s\n", arg);

		exit(EXIT_FAILURE);
	}

	snprintf(cfg->ahbuart_device, sizeof(cfg->ahbuart_device), "%s", arg);
}


/* --baud selects the AHBUART host baud rate from the supported table */

static void opt_baud(struct uviemon_cfg *cfg)
{
	unsigned long tmp;

	char *endp;


	errno = 0;
	tmp = strtoul(optarg, &endp, 10);
	if (errno != 0 || endp == optarg || (*endp) != '\0' || tmp > UINT32_MAX ||
	    !ahbuart_backend_baud_supported((uint32_t)tmp)) {
		fprintf(stderr, "Unsupported AHBUART baud rate: %s\n", optarg);

		exit(EXIT_FAILURE);
	}

	cfg->ahbuart_baud = (uint32_t)tmp;
}


/* --gdb optionally selects the port of the GDB remote server started at
 * start-up; without an argument the env/default resolution is used
 */

static void opt_gdb(struct uviemon_cfg *cfg, const char *arg)
{
	long port;

	char *endp;


	cfg->gdb_start = true;

	if (!arg) {
		cfg->gdb_port = -1;

		return;
	}

	errno = 0;
	port = strtol(arg, &endp, 10);
	if (errno != 0 || endp == arg || (*endp) != '\0' ||
	    !gdb_server_port_valid((int)port)) {
		fprintf(stderr, "The GDB port must be between %u and %u: %s\n",
			GDB_SERVER_MIN_PORT, GDB_SERVER_MAX_PORT, arg);

		exit(EXIT_FAILURE);
	}

	cfg->gdb_port = (int)port;
}


/* --uart-timeout sets the per-word response timeout of the AHBUART link */

static void opt_uart_timeout(struct uviemon_cfg *cfg)
{
	unsigned long tmp;

	char *endp;


	errno = 0;
	tmp = strtoul(optarg, &endp, 10);
	if (errno != 0 || endp == optarg || (*endp) != '\0' || tmp == 0 ||
	    tmp > UINT32_MAX) {
		fprintf(stderr, "Invalid AHBUART timeout: %s\n", optarg);

		exit(EXIT_FAILURE);
	}

	cfg->ahbuart_timeout = (uint32_t)tmp;
}


/* -ni skips the destructive target initialization at attach: plug n'
 * play is read and the devices are detected, but the memory and register
 * state are left alone
 */

static void opt_no_init(struct uviemon_cfg *cfg)
{
	cfg->no_init = true;
}


/* -nb keeps the cores out of debug mode on error traps: the
 * break-on-error-traps bit (BZ) of the DSU control register is not set
 */

static void opt_no_break_on_traps(struct uviemon_cfg *cfg)
{
	cfg->no_break_on_traps = true;
}


/* -edac enables the BCH EDAC of the memory controllers that have it */

static void opt_edac(struct uviemon_cfg *cfg)
{
	cfg->edac = true;
}


/* -u takes an optional APBUART index in bus scan order and forwards its
 * console I/O to this console; a NULL argument selects the first UART
 */

static void opt_uart(struct uviemon_cfg *cfg, const char *arg)
{
	unsigned long tmp;

	char *endp;


	cfg->uart_forward = true;

	if (!arg)
		return;

	errno = 0;
	tmp = strtoul(arg, &endp, 10);
	if (errno != 0 || endp == arg || (*endp) != '\0' || tmp > UINT32_MAX) {
		fprintf(stderr, "Could not parse UART device number: %s\n", arg);

		exit(EXIT_FAILURE);
	}

	cfg->uart_index = (uint32_t)tmp;
}


static void parse_options(struct uviemon_cfg *cfg, int argc, char **argv)
{
	int i;
	int opt;

	bool ahbuart_bare;
	bool eth_bare;
	bool ftdi_bare;
	bool gdb_bare;
	bool rmap_bare;
	bool uart_bare;

	enum {
		OPT_JTAG_LIST = 1,
		OPT_INFO,
		OPT_HELP,
		OPT_JTAG_CABLE,
		OPT_BATCH,
		OPT_EXECUTE,
		OPT_ECHO,
		OPT_FTDI,
#ifdef UVIEMON_D2XX
		OPT_D2XX,
#endif
		OPT_FTDIFREQ,
		OPT_RMAP,
		OPT_ETH,
		OPT_ETH_BUFSIZE,
		OPT_AHBUART,
		OPT_BAUD,
		OPT_UART_TIMEOUT,
		OPT_GDB,
		OPT_NO_INIT,
		OPT_NO_BREAK_ON_TRAPS,
		OPT_EDAC,
		OPT_UART,
	};

	const struct option long_options[] = {
		{"jtag-list",         no_argument,       NULL, OPT_JTAG_LIST},
		{"info",              no_argument,       NULL, OPT_INFO},
		{"help",              no_argument,       NULL, OPT_HELP},
		{"jtag-cable",        required_argument, NULL, OPT_JTAG_CABLE},
		{"batch",             required_argument, NULL, OPT_BATCH},
		{"execute",           required_argument, NULL, OPT_EXECUTE},
		{"echo",              no_argument,       NULL, OPT_ECHO},

		{"ftdi",              optional_argument, NULL, OPT_FTDI},
#ifdef UVIEMON_D2XX
		{"d2xx",              no_argument,       NULL, OPT_D2XX},
#endif
		{"ftdifreq",          required_argument, NULL, OPT_FTDIFREQ},

		{"rmap",              optional_argument, NULL, OPT_RMAP},
		{"eth",               optional_argument, NULL, OPT_ETH},
		{"eth-bufsize",       required_argument, NULL, OPT_ETH_BUFSIZE},
		{"ahbuart",           optional_argument, NULL, OPT_AHBUART},
		{"baud",              required_argument, NULL, OPT_BAUD},
		{"uart-timeout",      required_argument, NULL, OPT_UART_TIMEOUT},
		{"gdb",               optional_argument, NULL, OPT_GDB},

		{"no-init",           no_argument,       NULL, OPT_NO_INIT},
		{"no-break-on-traps", no_argument,       NULL, OPT_NO_BREAK_ON_TRAPS},
		{"edac",              no_argument,       NULL, OPT_EDAC},
		{"uart",              optional_argument, NULL, OPT_UART},
		{NULL, 0, NULL, 0}
	};


	ahbuart_bare = false;
	ftdi_bare    = false;
	gdb_bare     = false;
	rmap_bare    = false;
	eth_bare     = false;
	uart_bare    = false;

	/* rewrite the short switches to their long forms before the getopt
	 * scan, since uviemon takes long options only
	 */
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-ni") == 0)
			argv[i] = "--no-init";
		else if (strcmp(argv[i], "-nb") == 0)
			argv[i] = "--no-break-on-traps";
		else if (strcmp(argv[i], "-edac") == 0)
			argv[i] = "--edac";
		else if (strcmp(argv[i], "-u") == 0)
			argv[i] = "--uart";
	}

	/* no short options: uviemon takes double-dash long options only */
	while ((opt = getopt_long(argc, argv, "", long_options, NULL)) != -1) {
		switch (opt) {
		case OPT_JTAG_LIST:
			opt_jtag_list(cfg);
			break;
		case OPT_INFO:
			opt_info(cfg);
			break;
		case OPT_HELP:
			opt_help(cfg);
			break;
		case OPT_JTAG_CABLE:
			opt_jtag_cable(cfg);
			break;
		case OPT_BATCH:
			opt_batch(cfg);
			break;
		case OPT_EXECUTE:
			opt_execute(cfg);
			break;
		case OPT_ECHO:
			opt_echo(cfg);
			break;
		case OPT_FTDI:
			if (!optarg)
				ftdi_bare = true;

			opt_ftdi(cfg);
			break;
#ifdef UVIEMON_D2XX
		case OPT_D2XX:
			opt_d2xx(cfg);
			break;
#endif
		case OPT_FTDIFREQ:
			opt_ftdifreq(cfg);
			break;
		case OPT_RMAP:
			if (!optarg)
				rmap_bare = true;

			opt_rmap(cfg, optarg);
			break;
		case OPT_ETH:
			if (!optarg)
				eth_bare = true;

			opt_eth(cfg, optarg);
			break;
		case OPT_ETH_BUFSIZE:
			opt_eth_bufsize(cfg);
			break;
		case OPT_AHBUART:
			if (!optarg)
				ahbuart_bare = true;

			opt_ahbuart(cfg, optarg);
			break;
		case OPT_BAUD:
			opt_baud(cfg);
			break;
		case OPT_UART_TIMEOUT:
			opt_uart_timeout(cfg);
			break;
		case OPT_GDB:
			if (!optarg)
				gdb_bare = true;

			opt_gdb(cfg, optarg);
			break;
		case OPT_NO_INIT:
			opt_no_init(cfg);
			break;
		case OPT_NO_BREAK_ON_TRAPS:
			opt_no_break_on_traps(cfg);
			break;
		case OPT_EDAC:
			opt_edac(cfg);
			break;
		case OPT_UART:
			if (!optarg)
				uart_bare = true;

			opt_uart(cfg, optarg);
			break;
		default:
			print_usage(argv[0], cfg);
			exit(EXIT_FAILURE);
		}
	}

	/* GNU getopt links only '='-separated optional arguments, so a bare
	 * --ftdi followed by a driver name takes that name as its argument
	 */
	if (ftdi_bare && optind < argc && valid_backend(argv[optind]))
		cfg->backend = normalize_backend(argv[optind++]);

	/* a bare --rmap followed by a non-option argument takes it as the
	 * host[:port] string, otherwise the defaults are used
	 */
	if (rmap_bare && optind < argc && argv[optind][0] != '-')
		opt_rmap(cfg, argv[optind++]);

	/* a bare --eth followed by a non-option argument takes it as the
	 * target IP address, otherwise the default is used
	 */
	if (eth_bare && optind < argc && argv[optind][0] != '-')
		opt_eth(cfg, argv[optind++]);

	/* a bare --ahbuart followed by a non-option argument takes it as the
	 * serial device path, otherwise the default device is used
	 */
	if (ahbuart_bare && optind < argc && argv[optind][0] != '-')
		opt_ahbuart(cfg, argv[optind++]);

	/* a bare --gdb followed by a non-option argument takes it as the
	 * port, otherwise the environment/default port is used
	 */
	if (gdb_bare && optind < argc && argv[optind][0] != '-')
		opt_gdb(cfg, argv[optind++]);

	/* a bare --uart followed by a non-option argument takes it as the
	 * UART index, otherwise the first UART is selected
	 */
	if (uart_bare && optind < argc && argv[optind][0] != '-')
		opt_uart(cfg, argv[optind++]);
}


static int autostart_open(struct uviemon_cfg *cfg)
{
	struct stat st;


	if (!cfg->autostart_file[0])
		return 0;

	autostart_stream = fopen(cfg->autostart_file, "r");
	if (!autostart_stream) {
		fprintf(stderr, "Could not open batch file '%s': %s\n",
			cfg->autostart_file, strerror(errno));

		return -1;
	}

	if (fstat(fileno(autostart_stream), &st) == 0 && S_ISDIR(st.st_mode)) {
		fprintf(stderr, "Could not read batch file '%s': Is a directory\n", cfg->autostart_file);
		fclose(autostart_stream);
		autostart_stream = NULL;

		return -1;
	}

	return 0;
}


static int run_autostart(void)
{
	int parse_result;


	if (!autostart_stream)
		return 0;

	parse_result = uvie_run_command_stream(autostart_stream);
	fclose(autostart_stream);
	autostart_stream = NULL;

	/* the autostart file contained an "exit/quit" command, so we will exit.
	 * do not touch the interactive history file here: a batch session
	 * never adds entries, so writing it would wipe the saved history
	 */
	if (parse_result == -1)
		return -1;

	return 0;
}


static int forward_event_hook(void)
{
	if (timelock_expired())
		rl_done = 1;

	gdb_service_poll();

	if (forward_poll() == 0)
		return 0;

	rl_on_new_line();
	rl_redisplay();

	return 0;
}


/* record the deadline; the console, the command dispatch and the run
 * loop poll it on their normal paths, so no signal interrupts a debug
 * link operation
 */

static void timelock_install(void)
{
	uint32_t seconds;


	seconds = timelock_seconds("/tmp");
	if (!seconds)
		return;

	timelock_start(seconds);

	printf("Time limit: %u seconds.\n", seconds);
}


static void timelock_disarm(void)
{
	timelock_stop();
}


void console(struct uviemon_cfg *cfg)
{
	int parse_result;

	char *raw_input;


	parse_result = 0;

	uvie_set_command_echo(cfg->echo_commands);

	/* the limit may already have passed while the target was opened */
	if (timelock_expired())
		return;

	/* the execute string and the autostart file run before the input
	 * loop, so standard input is free for a script until the loop
	 * takes it over
	 */
	uvie_set_standard_input_owned(false);

	if (cfg->execute_cmd[0] && parse_input(cfg->execute_cmd) == -1)
		return;

	if (timelock_expired())
		return;

	if (run_autostart() == -1)
		return;

	if (timelock_expired())
		return;

	uvie_set_standard_input_owned(true);

	using_history();
	read_history(".uviemon_history"); /* load the history file */
	rl_bind_key('\t', rl_complete);	  /* tab completion for readline */
	rl_event_hook = forward_event_hook;

	while (parse_result != -1) {
		raw_input = readline("uviemon> "); /* read input from the user */

		if (timelock_expired()) {
			free(raw_input);
			break;
		}

		if (!raw_input)
			break;

		if ((*raw_input)) {
			add_history(raw_input);
			/* remember the session line by line, so a killed or
			 * closed console still keeps its history
			 */
			write_history(".uviemon_history");
		}

		/* a pasted block of several lines runs them in order, the
		 * same way a batch file does
		 */
		parse_result = parse_input(raw_input);
		if (parse_result != -1) {
			forward_poll();
			gdb_service_poll();
		}

		free(raw_input);

		if (timelock_expired())
			break;
	}
}


int main(int argc, char *argv[])
{
	int exit_status;

	uint32_t count;

	jtag_status status;

	struct uviemon_cfg cfg;


	exit_status = 0;

	printf("\n  ** uviemon v%s **\n\n", VERSION);

	cfg_init(&cfg);
	parse_options(&cfg, argc, argv);

	/* --help is answered here, ahead of the backend selection and the
	 * device probe: a usage request must not open a cable or touch
	 * the target. An unknown option prints the usage from the option
	 * scan itself, before either of those runs
	 */
	if (cfg.show_help) {
		print_usage(argv[0], &cfg);
		return 0;
	}

	if (cfg.use_rmap) {
		rmap_backend_configure(cfg.rmap_host, cfg.rmap_port);
		debug_interface_set(&rmap_debug_interface);
	} else if (cfg.use_eth) {
		eth_backend_configure(cfg.eth_host, cfg.eth_bufsize);
		debug_interface_set(&eth_debug_interface);
	} else if (cfg.use_ahbuart) {
		ahbuart_backend_configure(cfg.ahbuart_device, cfg.ahbuart_baud,
					  cfg.ahbuart_timeout);
		debug_interface_set(&ahbuart_debug_interface);
	} else {
		backend_set(backend_by_name(cfg.backend));
		debug_interface_set(&jtag_debug_interface);
	}

	if (cfg.show_device_list) {
		backend_get()->list_devices();
		return 0;
	}

	if (cfg.show_info) {
		show_info();
		return 0;
	}

	if (argc < 2) {
		fprintf(stderr, "No command specified.\n\n");
		print_usage(argv[0], &cfg);

		return 1;
	}

	if (autostart_open(&cfg) == -1)
		return 1;

	/* the RMAP, Ethernet and AHBUART backends have no cable index; the
	 * JTAG device count check only applies to the FTDI transports
	 */
	if (!cfg.use_rmap && !cfg.use_eth && !cfg.use_ahbuart) {
		count = backend_get()->devices_count();
		if (cfg.device_index < 0 || cfg.device_index >= (long)count) {
			if (count == 0) {
				fprintf(stderr, "No devices found.\n");
			} else {
				fprintf(stderr, "Device index must be between 0 and %u.\n",
					(uint32_t)(count - 1));
			}

			return 1;
		}
	}

	target_set_no_init(cfg.no_init);
	target_set_no_break_on_traps(cfg.no_break_on_traps);
	target_set_edac(cfg.edac);

	/* the MPSSE clock divisor is taken while the cable is configured,
	 * so it has to be set before the device is opened
	 */
	if (!cfg.use_rmap && !cfg.use_eth && !cfg.use_ahbuart)
		jtag_set_clock_divisor(cfg.clk_divisor);

	timelock_install();

	if (cfg.use_rmap || cfg.use_eth || cfg.use_ahbuart)
		status = target_open(0);
	else
		status = target_open((uint32_t)cfg.device_index);

	if (status != JTAG_STATUS_OK) {
		fprintf(stderr, "Unable to use device %ld. Aborting...\n", cfg.device_index);

		return 1;
	}

	if (cfg.uart_forward && !forward_select(cfg.uart_index)) {
		fprintf(stderr, "UART %u not found. Aborting...\n", cfg.uart_index);

		return 1;
	}

	if (cfg.gdb_start) {
		char error_text[256];
		int ret;


		ret = gdb_service_start(cfg.gdb_port);
		if (ret != GDB_SERVER_OK) {
			fprintf(stderr, "Could not start GDB server: %s\n",
				gdb_service_error_text(ret, error_text, sizeof(error_text)));
			gdb_service_shutdown();
			target_close();

			return 1;
		}

		printf("  Started GDB service on port %d.\n", gdb_service_get_port());
	}

	printf("Ready.\n\n");

	console(&cfg);

	if (autostart_stream) {
		fclose(autostart_stream);
		autostart_stream = NULL;
	}

	timelock_disarm();

#ifdef UVIEMON_LUA
	if (lua_script_failed())
		exit_status = 1;
#endif

	gdb_service_shutdown();

	target_close();

	return exit_status;
}
