/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/wash.c
 *
 * @brief wash command
 *
 * The 'wash' verb of the console command line interface: washes a
 * memory area with an optional fill value.
 *
 * When a LEON core is available the wash runs on the CPU: the tiny
 * self-contained program below is loaded into the top of a detected RAM
 * area, the core is started from it with the range and the fill value in
 * its register file, and the host polls the marker word until the range
 * is covered. Without a usable core the command falls back to link-level
 * writes in 256-DWORD chunks.
 */

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <address_map.h>
#include <cli.h>
#include <leon_dsu.h>
#include <target.h>
#include <timelock.h>
#include <uviemon_io.h>


/* the on-target wash program for the GR712RC SDRAM; it is
 * position-independent (every branch is PC-relative) and is loaded at
 * top_of_ram - 0x90
 *
 * the program disables traps on entry, copies the fill value into both
 * 64-bit lanes, clears the pointer low register and enters the wash
 * loop: every 0x2800 iterations the current write pointer is stored to
 * the marker word at top_of_ram - 0x14 and the delay loop is re-armed,
 * then 16 bytes are written per iteration until the pointer reaches
 * the end address; on completion the end address is stored to the
 * marker and the program falls into a trap-0x17 flood which stops the
 * core in error mode. The host detects the stop; when the wash covers
 * the program's own area the core stops even earlier with the
 * "self-overwrite" ending, which marks a full wash complete
 */

static const uint32_t wash_program[32] = {
	0xb1480000, 0xb00e3fdf, 0x818e0000, 0x01000000,
	0x01000000, 0x01000000, 0x9a10000c, 0xa0100000,
	0x80a2a000, 0x02800003, 0x2100000a, 0xd0228000,
	0xa0a42001, 0x04bffffb, 0x01000000, 0xd83a0000,
	0xd83a2008, 0x90022010, 0x80a20009, 0x0abffff9,
	0x80a2a000, 0x02800003, 0x01000000, 0xd0228000,
	0x91d02017, 0x91d02017, 0x91d02017, 0x91d02017,
	0x91d02017, 0x91d02017, 0x91d02017, 0x00000000,
};

/* the last loaded word is the progress-marker placeholder at
 * top_of_ram - 0x14; the program overwrites it with the start address
 * on entry and with the end address on completion
 */
#define WASH_MARKER_WORD 31

/* the wash program and its working area live in the top bytes of the
 * scratch RAM area: the program at top - 0x90, the marker word at
 * top - 0x14, the stack at top - 0x10 and the trap vectors at
 * top - 0x1000, for the GR712RC SDRAM wash from the SRAM top 0x40800000
 */
#define WASH_PROGRAM_OFFS 0x90

#define WASH_WINDOW 0x1000

#define MAX_RAM_BANKS 3

/* the host polls the marker word every 100 ms */
#define WASH_POLL_DELAY_US 100000

/* the wash command options: -delay ms is a per-word delay in
 * milliseconds, -ahbram/-sram/-sdram host the wash program in the named
 * memory area, -run-at gives its address directly, -nocpu forces the
 * link-level write path without starting the core and -nic/-wprot are
 * accepted without effect
 */

enum wash_host {
	WASH_HOST_DEFAULT,
	WASH_HOST_AHB_SRAM,
	WASH_HOST_SRAM,
	WASH_HOST_SDRAM,
	WASH_HOST_ADDR,
};

struct wash_options {
	uint32_t delay;
	uint32_t addr;
	enum wash_host host;
	bool nocpu;
	bool delay_set;
};

static volatile sig_atomic_t wash_abort;
static struct sigaction wash_prev_sigint;


static void wash_sigint(int sig)
{
	(void)sig;

	wash_abort = 1;
}


static void wash_sigint_install(void)
{
	struct sigaction act;


	sigemptyset(&act.sa_mask);
	act.sa_handler = wash_sigint;
	act.sa_flags   = 0;

	sigaction(SIGINT, &act, &wash_prev_sigint);
}


static void wash_sigint_remove(void)
{
	sigaction(SIGINT, &wash_prev_sigint, NULL);
}


static void wash_program_load(uint32_t prog_addr)
{
	uint32_t i;


	for (i = 0; i < 32; i++)
		iowrite32(prog_addr + 4 * i, wash_program[i]);
}


/* the program and its working area cover the top 0x1000 bytes of a
 * RAM area (the "scratch"); pick the top of the first area the range
 * does not reach into, and fall back to the last area's top so a full
 * wash ends by overwriting the program itself
 */

static uint32_t wash_scratch_top(const struct target_ram_bank *banks,
				 uint32_t count, uint32_t start, uint32_t end)
{
	uint32_t i;
	uint32_t top;


	for (i = 0; i < count; i++) {
		top = banks[i].start + banks[i].size;
		if (start >= top || end <= top - WASH_WINDOW)
			return top;
	}

	return banks[count - 1].start + banks[count - 1].size;
}


/* the bank role of an explicit host selection, or the bank count when
 * the selection is not served by a bank (the default and -run-at)
 */

static uint32_t wash_host_bank(const struct target_ram_bank *banks, uint32_t count, enum wash_host host)
{
	uint32_t i;

	enum ram_bank_kind kind;


	switch (host) {
	case WASH_HOST_AHB_SRAM:
		kind = RAM_BANK_AHB_SRAM;
		break;
	case WASH_HOST_SRAM:
		kind = RAM_BANK_SRAM;
		break;
	case WASH_HOST_SDRAM:
		kind = RAM_BANK_SDRAM;
		break;
	default:
		return count;
	}

	for (i = 0; i < count; i++) {
		if (banks[i].kind == kind)
			return i;
	}

	return count;
}


/* the bank that holds addr, so the program can be reloaded after that
 * bank was scrubbed; the bank count when addr lies outside every bank
 */

static uint32_t wash_bank_holding(const struct target_ram_bank *banks, uint32_t count, uint32_t addr)
{
	uint32_t i;


	for (i = 0; i < count; i++) {
		if (addr >= banks[i].start && addr < banks[i].start + banks[i].size)
			return i;
	}

	return count;
}


static const char *wash_host_note(enum wash_host host)
{
	switch (host) {
	case WASH_HOST_AHB_SRAM:
		return "on-chip FT AHB SRAM";
	case WASH_HOST_SRAM:
		return "SRAM";
	case WASH_HOST_SDRAM:
		return "SDRAM";
	default:
		return "memory";
	}
}


/* resolve an explicit -ahbram/-sram/-sdram/-run-at selection: the
 * program sits at the top of the named bank, or at the exact address
 * of -run-at
 *
 * returns 0 on success, -1 when the requested bank is absent
 */

static int wash_host_explicit(const struct target_ram_bank *banks, uint32_t count,
			      const struct wash_options *opts, uint32_t *top, uint32_t *host)
{
	uint32_t i;


	if (opts->host == WASH_HOST_ADDR) {
		(*top) = opts->addr + WASH_PROGRAM_OFFS;
		(*host) = wash_bank_holding(banks, count, opts->addr);

		return 0;
	}

	i = wash_host_bank(banks, count, opts->host);
	if (i == count) {
		printf("The target has no %s to host the wash.\n", wash_host_note(opts->host));

		return -1;
	}

	(*top)  = banks[i].start + banks[i].size;
	(*host) = i;

	return 0;
}


/* arm, resume and poll one wash on the CPU; the caller has loaded the
 * program and set up the register arguments, so the core writes the
 * range on its own while the host tracks the marker word
 *
 * returns 0 when the range was washed, 1 when the user aborted
 */

static int wash_run_region(uint32_t cpu, const struct target_wash_args *args)
{
	uint32_t i;
	uint32_t ptr;
	uint32_t total;

	bool shown;
	bool aborted;


	total = args->end - args->start;

	aborted = false;
	shown = false;

	target_wash_run(cpu, args);

	while (1) {
		if (wash_abort || timelock_expired()) {
			aborted = true;
			break;
		}

		/* the host polls only the marker word (kept at prog + 0x7c)
		 * and the DSU break/step register, never the DSU control
		 * register while the core runs
		 */
		ptr = ioread32(args->marker);
		/* the range is covered once the marker word reached the end
		 * address; a full wash stops earlier when the core
		 * overwrote the program at the top of the range (the
		 * self-overwrite ending) and the break-now bit of the
		 * running cpu re-asserts while the marker still lags below
		 * the end
		 */
		if (ptr >= args->end || (dsu_get_break_step(cpu) & (1 << cpu)))
			break;

		/* keep a not-yet-armed marker (the placeholder 0) from
		 * underflowing the progress line
		 */
		if (ptr < args->start)
			ptr = args->start;

		/* the in-place progress line is opened once, when the first
		 * amount is known
		 */
		if (!shown) {
			print_progress_begin();
			shown = true;
		}

		print_progress(args->start, "", ptr - args->start, total);

		usleep(WASH_POLL_DELAY_US);
	}

	if (aborted) {
		/* halt the core, read the address the wash stopped at and
		 * restore the idle state
		 */
		dsu_set_cpu_halt_mode(cpu);
		for (i = 0; i < 100 && !dsu_get_cpu_in_debug_mode(cpu); i++)
			usleep(1000);

		ptr = dsu_get_output_reg_single(cpu, 0, 0);
		target_set_cpu_idle(cpu);

		/* move past the in-place progress line before reporting */
		if (shown)
			print_progress_end();

		printf("  Wash failed @ %#x!\n", ptr);

		return 1;
	}

	/* the range is covered; the self-overwrite ending leaves only the
	 * program's own bytes at the top of the range unwritten, which
	 * the final 100% line reports as the completed wash
	 */
	if (!shown)
		print_progress_begin();

	print_progress(args->start, "", total, total);
	print_progress_end();

	return 0;
}


/* wash every detected RAM area on the CPU in the canonical order of the
 * target's bank list (SRAM, SDRAM, on-chip FT AHB SRAM); the program is
 * loaded into the top of the SRAM bank when the target has one, otherwise
 * into the top of the last cacheable area
 * (the GR712RC on-chip FT AHB SRAM at 0xa0000000 is not cached, GR712RC
 * UM 1.7.1). The -ahbram switch hosts the program in the on-chip FT AHB
 * SRAM instead. The hosting area is scrubbed in its canonical position;
 * when it is not the last area the program it just overwrote is loaded
 * again for the legs that follow
 *
 * the -ahbram switch hosts the program in the on-chip FT AHB SRAM
 * returns 0 when every area was washed, 1 when aborted
 */

static int wash_cpu_all(struct target_ram_bank *banks, uint32_t count,
			uint32_t value, const struct wash_options *opts)
{
	int aborted;

	uint32_t i;
	uint32_t cpu;
	uint32_t top;
	uint32_t host;
	uint32_t prog;

	struct target_wash_args args;


	aborted = 0;

	cpu = target_get_active_cpu();

	if (opts->host == WASH_HOST_DEFAULT) {
		/* the loop runs from the hosting area, so it must be served
		 * by the L1 caches: host the program at the SRAM bank when
		 * the target has one, and fall back to the last cacheable
		 * bank
		 */
		host = count;
		for (i = 0; i < count; i++) {
			if (banks[i].kind == RAM_BANK_SRAM) {
				host = i;
				break;
			}
		}

		if (host == count) {
			host = count - 1;
			while (host > 0 && !banks[host].cacheable)
				host--;
		}

		top = banks[host].start + banks[host].size;
	} else if (wash_host_explicit(banks, count, opts, &top, &host) < 0) {
		return 1;
	}

	prog = top - WASH_PROGRAM_OFFS;

	wash_program_load(prog);

	args.prog_addr = prog;
	args.marker    = prog + 4 * WASH_MARKER_WORD;
	args.sp        = top - 0x10;
	args.tbr       = top - WASH_WINDOW;
	args.value     = value;

	wash_abort = 0;
	wash_sigint_install();

	for (i = 0; i < count; i++) {
		args.start = banks[i].start;
		args.end   = banks[i].start + banks[i].size;

		if (wash_run_region(cpu, &args)) {
			aborted = 1;
			break;
		}

		/* the hosting scrub overwrote the program; load it again for
		 * the legs that follow when the host is not the last area
		 */
		if (i == host && i + 1 < count)
			wash_program_load(prog);
	}

	wash_sigint_remove();

	return aborted;
}


/* wash one range on the CPU; the program is loaded into the top of the
 * first RAM area the range does not reach into (for example the SRAM top
 * when the SDRAM window is washed), so a partial wash
 * completes normally with the program left behind. The -ahbram, -sram,
 * -sdram and -run-at options host the program elsewhere
 *
 * returns 0 when the range was washed, 1 when aborted
 */

static int wash_cpu_range(struct target_ram_bank *banks, uint32_t count, uint32_t start,
			  uint32_t end, uint32_t value, const struct wash_options *opts)
{
	int aborted;

	uint32_t cpu;
	uint32_t top;
	uint32_t host;
	uint32_t prog;

	struct target_wash_args args;


	aborted = 0;

	cpu = target_get_active_cpu();

	if (opts->host == WASH_HOST_DEFAULT) {
		top = wash_scratch_top(banks, count, start, end);
	} else if (wash_host_explicit(banks, count, opts, &top, &host) < 0) {
		return 1;
	}

	prog = top - WASH_PROGRAM_OFFS;

	wash_program_load(prog);

	args.prog_addr = prog;
	args.start     = start;
	args.end       = end;
	args.marker    = prog + 4 * WASH_MARKER_WORD;
	args.sp        = top - 0x10;
	args.tbr       = top - WASH_WINDOW;
	args.value     = value;

	wash_abort = 0;
	wash_sigint_install();

	if (wash_run_region(cpu, &args))
		aborted = 1;

	wash_sigint_remove();

	return aborted;
}


static bool wash_cpu_available(void)
{
	return dsu_get_cpu_state(target_get_active_cpu()) == 0;
}


/* the on-target program writes 16 bytes per iteration and stops at the
 * stop address, so only ranges that decompose into whole 16-byte steps
 * run on the CPU; anything else falls back to link-level writes
 */

static bool cpu_wash_eligible(uint32_t start, uint32_t stop)
{
	return start % 16 == 0 && stop % 16 == 0 && stop - start >= 16;
}


/* the length form uses an exclusive end address, so the end must stay
 * inside the 32-bit address space as well as cover whole 16-byte steps
 */

static bool cpu_wash_length_eligible(uint32_t start, uint32_t length)
{
	return start % 16 == 0 && length >= 16 && length % 16 == 0 && length <= UINT32_MAX - start;
}


static int wash_host_set(struct wash_options *opts, enum wash_host host)
{
	if (opts->host != WASH_HOST_DEFAULT) {
		printf("Only one of -ahbram, -sram, -sdram and -run-at may be given.\n");

		return -1;
	}

	opts->host = host;

	return 0;
}


static void wash_drop_params(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], int *count, int at, int n)
{
	int j;


	for (j = at; j < (*count) - n; j++)
		strcpy(params[j], params[j + n]);

	(*count) -= n;
}


/* parse a +length argument: a byte count with an optional k (KiB) or
 * M (MiB) suffix, in decimal or with a 0x prefix
 *
 * returns 0 on success, -1 on a malformed, zero or excessive length
 */

static int wash_parse_length(const char *text, uint32_t *length)
{
	int base;

	unsigned long value;

	uint32_t scale;

	char *end;

	const char *p;


	if (text[0] != '+')
		return -1;

	p = text + 1;
	base = 10;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	}

	if ((*p) == '+' || (*p) == '-')
		return -1;

	errno = 0;
	value = strtoul(p, &end, base);
	if (errno != 0 || end == p || value == 0 || value > UINT32_MAX)
		return -1;

	scale = 1;

	if ((*end) == 'k' || (*end) == 'K') {
		scale = 1024;
		end++;
	} else if ((*end) == 'M' || (*end) == 'm') {
		scale = 1024 * 1024;
		end++;
	}

	if ((*end) != '\0' || value > UINT32_MAX / scale)
		return -1;

	(*length) = (uint32_t)value * scale;

	return 0;
}


/* take the options off the parameter list: -delay is a per-word delay in
 * milliseconds, so it requires -nocpu because the on-target program
 * writes its words as fast as the core retires them; -ahbram, -sram and
 * -sdram host the wash program in the named memory bank, -run-at gives
 * its address directly, -nocpu forces the link-level write path without
 * starting the core, -nic would disable the instruction cache while
 * washing and -wprot would clear the memory write protection; neither
 * register is reachable through the debug link, so both are accepted and
 * have no effect
 *
 * params is the parameter list, count the number of parameters updated
 * in place and opts the parsed options
 *
 * returns 0 when the options were taken, -1 when one was malformed
 */

static int wash_parse_options(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
			      int *count, struct wash_options *opts)
{
	int i;


	for (i = 0; i < (*count); i++) {
		if (params[i][0] != '-')
			continue;

		if (strcmp(params[i], "-ahbram") == 0) {
			if (wash_host_set(opts, WASH_HOST_AHB_SRAM) < 0)
				return -1;
		} else if (strcmp(params[i], "-sram") == 0) {
			if (wash_host_set(opts, WASH_HOST_SRAM) < 0)
				return -1;
		} else if (strcmp(params[i], "-sdram") == 0) {
			if (wash_host_set(opts, WASH_HOST_SDRAM) < 0)
				return -1;
		} else if (strcmp(params[i], "-run-at") == 0) {
			if (i + 1 >= (*count)) {
				printf("The -run-at option needs an address.\n");

				return -1;
			}

			if (wash_host_set(opts, WASH_HOST_ADDR) < 0)
				return -1;

			opts->addr = parse_parameter(params[i + 1]);
			if (opts->addr == 0 && errno != 0) {
				printf("The -run-at parameter must be a "
				       "positive integer address.\n");

				return -1;
			}

			wash_drop_params(params, count, i, 2);
			i--;

			continue;
		} else if (strcmp(params[i], "-nocpu") == 0) {
			opts->nocpu = true;
		} else if (strcmp(params[i], "-nic") == 0 || strcmp(params[i], "-wprot") == 0) {
			/* accepted, no effect on this implementation */
		} else if (strcmp(params[i], "-delay") == 0) {
			if (i + 1 >= (*count)) {
				printf("The -delay option needs a delay in milliseconds.\n");

				return -1;
			}

			errno = 0;
			opts->delay = (uint32_t)strtoul(params[i + 1], NULL, 0);
			if (opts->delay == 0 && errno != 0) {
				printf("The -delay parameter must be a positive integer.\n");

				return -1;
			}

			opts->delay_set = true;
			wash_drop_params(params, count, i, 2);
			i--;

			continue;
		} else {
			printf("wash: unknown option %s.\n", params[i]);

			return -1;
		}

		wash_drop_params(params, count, i, 1);
		i--;
	}

	if (opts->delay_set && !opts->nocpu) {
		printf("The -delay option requires -nocpu.\n");

		return -1;
	}

	return 0;
}


void cli_washc(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t c;
	uint32_t i;
	uint32_t end;
	uint32_t top;
	uint32_t host;
	uint32_t stop;
	uint32_t count;
	uint32_t start;
	uint32_t length;
	uint32_t value_index;
	uint32_t length_index;

	bool cpu_ok;
	bool has_length;

	struct wash_options opts;

	struct target_ram_bank banks[MAX_RAM_BANKS];


	memset(&opts, 0, sizeof(opts));

	if (wash_parse_options(params, &param_count, &opts) < 0)
		return;

	if (opts.host == WASH_HOST_ADDR && param_count < 2) {
		printf("The -run-at option needs a start address and a stop address or length.\n");

		return;
	}

	count = target_get_ram_banks(banks, MAX_RAM_BANKS);

	/* without parameters every detected RAM area is washed with 0
	 * by default
	 */
	if (param_count == 0) {
		if (!count) {
			printf("No RAM detected to wash.\n");

			return;
		}

		if (!opts.nocpu && wash_cpu_available()) {
			if (wash_cpu_all(banks, count, 0, &opts))
				return;

			printf("  Finished washing!\n");
			return;
		}

		/* no usable core: wash through the debug link instead */
		for (i = 0; i < count; i++)
			wash(banks[i].size / 4, banks[i].start, 0, opts.delay);

		printf("  Finished washing!\n");

		return;
	}

	has_length = false;
	length = 0;

	if (params[0][0] == '+' && opts.host != WASH_HOST_ADDR) {
		if (opts.host == WASH_HOST_DEFAULT) {
			printf("A single +length needs -ahbram, -sram or -sdram.\n");

			return;
		}

		if (param_count > 2) {
			printf("  wrong # args: should be \"wash ?start stop|+length? ?value?\"\n");

			return;
		}

		if (wash_host_explicit(banks, count, &opts, &top, &host) < 0)
			return;

		start = banks[host].start;

		length_index = 0;
		value_index  = 1;

		has_length = true;
	} else {
		if (param_count < 2 || param_count > 3) {
			printf("  wrong # args: should be \"wash ?start stop|+length? ?value?\"\n");

			return;
		}

		if ((start = parse_parameter(params[0])) == 0 && errno != 0) {
			printf("Parameter 1 start address must be a positive integer.\n");

			return;
		}

		length_index = 1;
		value_index  = 2;

		if (params[1][0] == '+') {
			has_length = true;
		} else {
			stop = parse_parameter(params[1]);
			if (stop == 0 && errno != 0) {
				printf("Parameter 2 stop address must be a positive integer.\n");

				return;
			}
		}
	}

	if (has_length) {
		if (wash_parse_length(params[length_index], &length) < 0) {
			printf("The +length argument must be a positive integer "
			       "with an optional k or M suffix.\n");

			return;
		}

		if (length - 1 > UINT32_MAX - start) {
			printf("The +length argument exceeds the address space.\n");

			return;
		}

		stop = start + length - 1;
	} else if (stop < start) {
		printf("Stop address must not be smaller than the start address.\n");

		return;
	}

	if (param_count > value_index) {
		if ((c = parse_parameter(params[value_index])) == 0 && errno != 0) {
			printf("Parameter %u value must be a positive integer.\n", value_index + 1);

			return;
		}
	} else {
		c = 0;
	}

	if (has_length) {
		end = start + length;

		cpu_ok = cpu_wash_length_eligible(start, length);
	} else {
		end = stop;

		cpu_ok = cpu_wash_eligible(start, stop);
	}

	/* the range is washed on the CPU when it decomposes into whole
	 * 16-byte steps (the on-target program stops at the stop address,
	 * so only whole steps complete); otherwise the link-level write path with its
	 * inclusive range is used
	 */
	if (count > 0 && !opts.nocpu && wash_cpu_available() && cpu_ok) {
		if (wash_cpu_range(banks, count, start, end, c, &opts))
			return;

		printf("  Finished washing!\n");
		return;
	}

	/* wash the range from start to stop (inclusive) */
	wash((stop - start) / 4 + 1, start, c, opts.delay);

	printf("  Finished washing!\n");
}


void wash(uint32_t size, uint32_t addr, uint32_t c, uint32_t delay)
{
	uint32_t total;
	uint32_t written;
	uint32_t chunk_size;

	size_t i;

	uint32_t chunk[256];


	written = 0;
	total = size * 4;

	/* the link-level wash keeps the progress display of the core wash:
	 * one progress row from 0B to the range size
	 */
	print_progress_begin();
	print_progress(addr, "", 0, total);

	while (written < size) {
		chunk_size = size - written;
		if (chunk_size > 256)
			chunk_size = 256;

		for (i = 0; i < chunk_size; i++)
			chunk[i] = c;

		/* wash in 256-DWORD chunks so a large area needs no big buffer */
		iowrite32_progress(addr + 4 * written, chunk, (uint16_t)chunk_size, false);
		written += chunk_size;

		if (delay > 0)
			usleep(delay * 1000);
	}

	print_progress(addr, "", total, total);
	print_progress_end();
}
