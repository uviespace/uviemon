/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/l2cache.c
 *
 * @brief l2cache command
 *
 * The 'l2cache' command of the console command line interface: show and
 * control the level-2 cache controller of the GR740. The register offsets
 * and bit fields follow the GRLIB IP Core manual (GRIP 2026.2 ch. 98.4).
 * The controller sits at 0xf0000000 and only the GR740 carries it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <address_map.h>
#include <cli.h>
#include <target.h>


#define L2_BASE			0xf0000000

#define L2_CTRL			0x00

#define L2_CTRL_EN		(1UL << 31)

#define L2_CTRL_EDAC		(1UL << 30)

#define L2_CTRL_WP		(1UL << 1)

#define L2_CTRL_HP		(1UL << 0)

#define L2_STAT			0x04

#define L2_STAT_LINE_SIZE	(1UL << 24)

#define L2_STAT_MTRR		0x003f0000

#define L2_STAT_MTRR_SHIFT	16

#define L2_STAT_WAY_SIZE	0x00001ffc

#define L2_STAT_WAY_SIZE_SHIFT	2

#define L2_FMA			0x08

#define L2_FMA_DI		(1UL << 3)

#define L2_FMA_FMODE		0x07

#define L2_FSI			0x0c

#define L2_FSI_FMODE		0x03

#define L2_ERR			0x20

#define L2_ERR_RST		(1UL << 0)

#define L2_ERR_XOR		(1UL << 3)

#define L2_ERR_VALID		(1UL << 20)

#define L2_ERR_UNCORRECTABLE	(1UL << 22)

#define L2_ERR_DATA		(1UL << 23)

#define L2_ERR_TYPE		0x07000000

#define L2_ERR_TYPE_SHIFT	24

#define L2_ERR_ADDR		0x24

#define L2_TCB			0x28

#define L2_TCB_MASK		0x7f

#define L2_DCB			0x2c

#define L2_DCB_MASK		0x0fffffff

#define L2_ACC			0x3c

#define L2_ACC_SPLIT		(1UL << 1)

#define L2_MTRR			0x80

#define L2_MTRR_STRIDE		4

#define L2_MTRR_INDEX_MAX	255

#define L2_DIAG_TAG		0x80000

#define L2_DIAG_DATA		0x200000

#define L2_DIAG_STRIDE		0x20

#define L2_DIAG_WAY_STRIDE	0x80000

#define L2_DIAG_WAYS		4

#define L2_DIAG_TAG_MASK	0xfffffc00

#define L2_DIAG_VALID		0x00000300

#define L2_DIAG_VALID_SHIFT	8

#define L2_DIAG_DIRTY		0x000000c0

#define L2_DIAG_DIRTY_SHIFT	6

#define L2_DIAG_LRU		0x0000001f

#define L2_FMODE_INVAL_WB_ALL	0x07

#define L2_FMODE_WB_ALL		0x06

#define L2_FMODE_INVAL_ALL	0x05

#define L2_FMODE_ALL		0x04

#define L2_FMODE_ONE_LINE	0x03


static bool l2cache_present(void)
{
	if (target_get_connected_cpu_type() != GR740) {
		printf("  Device not found!\n");

		return false;
	}

	return true;
}


static void l2cache_args(const char *synopsis)
{
	printf("  wrong # args: should be \"%s\"\n", synopsis);
}


static int l2cache_integer(const char *text, uint32_t *value)
{
	char *end;


	end = NULL;
	(*value) = (uint32_t)strtoul(text, &end, 0);

	if (end == text || (*end) != '\0') {
		printf("  expected integer but got \"%s\"\n", text);

		return -1;
	}

	return 0;
}


static int l2cache_boolean(const char *text, bool *value)
{
	if (parse_boolean(text, value) < 0) {
		printf("  expected boolean value but got \"%s\"\n", text);

		return -1;
	}

	return 0;
}


static uint32_t l2cache_line_size(void)
{
	if (ioread32(L2_BASE + L2_STAT) & L2_STAT_LINE_SIZE)
		return 64;

	return 32;
}


static uint32_t l2cache_lines(void)
{
	uint32_t size;


	size = (ioread32(L2_BASE + L2_STAT) & L2_STAT_WAY_SIZE) >> L2_STAT_WAY_SIZE_SHIFT;

	return (size * 1024) / l2cache_line_size();
}


static uint32_t l2cache_mtrr_count(void)
{
	return (ioread32(L2_BASE + L2_STAT) & L2_STAT_MTRR) >> L2_STAT_MTRR_SHIFT;
}


static void l2cache_status(void)
{
	uint32_t acc;
	uint32_t ctrl;
	uint32_t stat;

	const char *state;


	ctrl = ioread32(L2_BASE + L2_CTRL);
	stat = ioread32(L2_BASE + L2_STAT);
	acc  = ioread32(L2_BASE + L2_ACC);

	printf("  0x%08x  %-33s 0x%08x\n", L2_BASE + L2_CTRL, "L2C Control register", ctrl);
	printf("  0x%08x  %-33s 0x%08x\n", L2_BASE + L2_STAT, "L2C Status register", stat);

	if (ctrl & L2_CTRL_EN)
		state = "enabled";
	else
		state = "disabled";

	printf("  Cache:           %-9s\n", state);

	if (ctrl & L2_CTRL_EDAC)
		state = "enabled";
	else
		state = "disabled";

	printf("  EDAC:            %-9s\n", state);

	if (ctrl & L2_CTRL_HP)
		state = "enabled";
	else
		state = "disabled";

	printf("  Hprot:           %-9s\n", state);

	if (ctrl & L2_CTRL_WP)
		state = "enabled";
	else
		state = "disabled";

	printf("  Write-through:   %-9s\n", state);

	if (acc & L2_ACC_SPLIT)
		state = "enabled";
	else
		state = "disabled";

	printf("  AHB SPLIT:       %-9s\n", state);
	printf("  Statistics mode: Not supported\n");
}


static void l2cache_enable(void)
{
	uint32_t ctrl;


	ctrl = ioread32(L2_BASE + L2_CTRL);
	iowrite32(L2_BASE + L2_CTRL, ctrl | L2_CTRL_EN);
}


static void l2cache_disable(void)
{
	uint32_t ctrl;


	ctrl = ioread32(L2_BASE + L2_CTRL);
	iowrite32(L2_BASE + L2_CTRL, ctrl & ~L2_CTRL_EN);
}


static void l2cache_disable_invalidate(void)
{
	iowrite32(L2_BASE + L2_FMA, L2_FMA_DI | L2_FMODE_INVAL_WB_ALL);
}


static void l2cache_option(const char *word, uint32_t bit, const char *name, const char *on, const char *off)
{
	uint32_t ctrl;

	bool set;

	const char *state;


	if (word != NULL) {
		if (l2cache_boolean(word, &set) < 0)
			return;

		ctrl = ioread32(L2_BASE + L2_CTRL);

		if (set)
			ctrl |= bit;
		else
			ctrl &= ~bit;

		iowrite32(L2_BASE + L2_CTRL, ctrl);
	}

	ctrl = ioread32(L2_BASE + L2_CTRL);
	if (ctrl & bit)
		state = on;
	else
		state = off;

	printf("  %s %s\n", name, state);
}


static void l2cache_split(const char *word)
{
	uint32_t acc;

	bool set;


	if (l2cache_boolean(word, &set) < 0)
		return;

	acc = ioread32(L2_BASE + L2_ACC);

	if (set)
		acc |= L2_ACC_SPLIT;
	else
		acc &= ~L2_ACC_SPLIT;

	iowrite32(L2_BASE + L2_ACC, acc);
}


static void l2cache_invalidate(void)
{
	iowrite32(L2_BASE + L2_FMA, L2_FMODE_INVAL_ALL);
	printf("  invalidate all cache lines\n");
}


static void l2cache_flushinvalidate(void)
{
	iowrite32(L2_BASE + L2_FMA, L2_FMODE_INVAL_WB_ALL);
	printf("  flush and invalidate all cache lines (copy-back)\n");
}


static void l2cache_flush_all(void)
{
	iowrite32(L2_BASE + L2_FMA, L2_FMODE_WB_ALL);
	printf("  Flush all, mode: %u\n", L2_FMODE_WB_ALL);
}


static void l2cache_flush_mode(uint32_t mode)
{
	uint32_t value;


	value = L2_FMODE_ALL | mode;
	iowrite32(L2_BASE + L2_FMA, value);
	printf("  Flush all, mode: %u\n", value);
}


static void l2cache_flush_mem(uint32_t addr, uint32_t mode)
{
	uint32_t value;


	mode &= L2_FSI_FMODE;
	value = (addr & ~0x1fUL) | mode;
	iowrite32(L2_BASE + L2_FMA, value);
	printf("  Flush mem 0x%08x, mode: %u\n", addr, mode);
}


static void l2cache_flush_direct(uint32_t addr, uint32_t mode)
{
	uint32_t value;


	mode &= L2_FSI_FMODE;
	value = addr | mode;
	iowrite32(L2_BASE + L2_FSI, value);
	printf("  Flush direct 0x%08x, mode: %u\n", addr, mode);
}


static void l2cache_statistics(void)
{
	printf("  Statistics not supported!\n");
	printf("  Use l4stat command instead.\n");
}


static const char *l2cache_access(uint32_t type)
{
	switch (type) {
	case 0:
		return "cache read";
	case 1:
		return "cache write";
	case 2:
		return "mem fetch";
	default:
		return "mem write";
	}
}


static void l2cache_error(void)
{
	uint32_t err;
	uint32_t addr;
	uint32_t type;

	const char *location;
	const char *severity;


	err = ioread32(L2_BASE + L2_ERR);
	if (err & L2_ERR_XOR)
		printf("  Error injection pending\n");

	if (!(err & L2_ERR_VALID)) {
		printf("  No error detected\n");

		return;
	}

	addr = ioread32(L2_BASE + L2_ERR_ADDR);
	type = (err & L2_ERR_TYPE) >> L2_ERR_TYPE_SHIFT;
	if (type == 4) {
		printf("  Write protection error detected at address: 0x%08X "
		       "for mem write\n", addr);
	} else if (type >= 5) {
		printf("  Backend AHB error detected at address: 0x%08X for mem write\n", addr);
	} else {
		if (err & L2_ERR_UNCORRECTABLE)
			severity = "Uncorrectable";
		else
			severity = "Correctable";

		if (err & L2_ERR_DATA)
			location = "data";
		else
			location = "tag";

		printf("  %s error in %s at address: 0x%08X for %s\n",
		       severity, location, addr, l2cache_access(type));
	}
}


static void l2cache_error_reset(void)
{
	uint32_t err;


	err = ioread32(L2_BASE + L2_ERR);
	iowrite32(L2_BASE + L2_ERR, err | L2_ERR_RST);
}


static void l2cache_error_inject(void)
{
	uint32_t err;


	err = ioread32(L2_BASE + L2_ERR);
	iowrite32(L2_BASE + L2_ERR, err | L2_ERR_RST | L2_ERR_XOR);
	iowrite32(L2_BASE + L2_ERR, err | L2_ERR_XOR);
}


static void l2cache_error_dcb(bool write, uint32_t value)
{
	uint32_t addr;


	addr = L2_BASE + L2_DCB;

	if (write)
		iowrite32(addr, value & L2_DCB_MASK);

	printf("  DCB: %08X\n", ioread32(addr));
}


static void l2cache_error_tcb(bool write, uint32_t value)
{
	uint32_t addr;


	addr = L2_BASE + L2_TCB;

	if (write)
		iowrite32(addr, value & L2_TCB_MASK);

	printf("  TCB: %02X\n", ioread32(addr));
}


static void l2cache_mtrr_show(void)
{
	uint32_t i;
	uint32_t end;
	uint32_t count;
	uint32_t index;


	count = l2cache_mtrr_count();

	for (i = 0; i < count; i = end + 1) {
		if ((i + 3) < count)
			end = i + 3;
		else
			end = count - 1;

		printf("  MTTR[%2u-%2u]:", i, end);

		for (index = i; index <= end; index++)
			printf(" %08x", ioread32(L2_BASE + L2_MTRR + index * L2_MTRR_STRIDE));

		printf(" \n");
	}
}


static void l2cache_mtrr(uint32_t index, bool write, uint32_t value)
{
	uint32_t addr;


	addr = L2_BASE + L2_MTRR + index * L2_MTRR_STRIDE;

	if (write)
		iowrite32(addr, value);

	printf("  MTTR[%u]: %08x\n", index, ioread32(addr));
}


static void l2cache_lookup(uint32_t addr)
{
	uint32_t tag;
	uint32_t way;
	uint32_t word;
	uint32_t index;
	uint32_t lines;
	uint32_t offset;
	uint32_t line_size;


	line_size = l2cache_line_size();
	lines     = l2cache_lines();
	if (lines == 0)
		lines = 1;

	index  = (addr / line_size) % lines;
	offset = addr % line_size;
	tag    = addr & L2_DIAG_TAG_MASK;

	for (way = 0; way < L2_DIAG_WAYS; way++) {
		word = ioread32(L2_BASE + L2_DIAG_TAG + index * L2_DIAG_STRIDE + way * 4);
		if ((word & L2_DIAG_TAG_MASK) != tag)
			continue;

		if (!((word & L2_DIAG_VALID) >> L2_DIAG_VALID_SHIFT))
			continue;

		printf("  Cache hit for Address: 0x%08X\n", addr);
		printf("  Way-%u tag: 0x%08X, index: %u, offset: 0x%02X "
		       "Valid: %u, Dirty: %u, LRU: %u\n",
		       way + 1, word & L2_DIAG_TAG_MASK, index, offset,
		       (word & L2_DIAG_VALID) >> L2_DIAG_VALID_SHIFT,
		       (word & L2_DIAG_DIRTY) >> L2_DIAG_DIRTY_SHIFT,
		       word & L2_DIAG_LRU);

		return;
	}

	printf("  Cache miss for Address: 0x%08X\n", addr);
}


static void l2cache_show_tag(uint32_t count, uint32_t start)
{
	uint32_t i;
	uint32_t way;
	uint32_t addr;
	uint32_t word;
	uint32_t index;


	printf("  Index Address    |LRU | V D TAG      | V D TAG      | "
	       "V D TAG      | V D TAG      |\n");

	for (i = 0; i < count; i++) {
		index = start + i;
		addr = L2_BASE + L2_DIAG_TAG + index * L2_DIAG_STRIDE;
		word = ioread32(addr);

		printf("  %5u 0x%08X | %2u |", index, addr, word & L2_DIAG_LRU);

		for (way = 0; way < L2_DIAG_WAYS; way++) {
			word = ioread32(addr + way * 4);

			printf(" %u %u %08X |",
			       (word & L2_DIAG_VALID) >> L2_DIAG_VALID_SHIFT,
			       (word & L2_DIAG_DIRTY) >> L2_DIAG_DIRTY_SHIFT,
			       word & L2_DIAG_TAG_MASK);
		}

		printf("\n");
	}
}


static void l2cache_show_data(uint32_t way, uint32_t count, uint32_t start)
{
	uint32_t i;
	uint32_t addr;
	uint32_t word;
	uint32_t index;


	printf("  Cache data in way-%u\n", way);

	for (i = 0; i < count; i++) {
		index = start + i;
		addr = L2_BASE + L2_DIAG_DATA +
			(way - 1) * L2_DIAG_WAY_STRIDE +
			index * L2_DIAG_STRIDE;

		printf("  0x%08X ", addr);

		for (word = 0; word < 8; word++)
			printf(" %08X", ioread32(addr + word * 4));

		printf(" \n");
	}
}


void cli_l2cache(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t way;
	uint32_t addr;
	uint32_t count;
	uint32_t index;
	uint32_t start;
	uint32_t value;

	bool set;

	const char *word;


	(void)command;

	if (param_count == 0) {
		if (!l2cache_present())
			return;

		l2cache_status();

		return;
	}

	if (strcmp(params[0], "status") == 0) {
		if (param_count != 1) {
			l2cache_args("l2cache status");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_status();

		return;
	}

	if (strcmp(params[0], "enable") == 0) {
		if (param_count != 1) {
			l2cache_args("l2cache enable");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_enable();

		return;
	}

	if (strcmp(params[0], "disable") == 0) {
		if (param_count == 2 && strcmp(params[1], "flushinvalidate") == 0) {
			if (!l2cache_present())
				return;

			l2cache_disable_invalidate();

			return;
		}

		if (param_count != 1) {
			l2cache_args("l2cache disable");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_disable();

		return;
	}

	if (strcmp(params[0], "ft") == 0) {
		if (param_count > 2) {
			l2cache_args("l2cache ft ?boolean?");

			return;
		}

		if (!l2cache_present())
			return;

		if (param_count == 2)
			word = params[1];
		else
			word = NULL;

		l2cache_option(word, L2_CTRL_EDAC, "EDAC", "enabled", "disabled");

		return;
	}

	if (strcmp(params[0], "wt") == 0) {
		if (param_count > 2) {
			l2cache_args("l2cache wt ?boolean?");

			return;
		}

		if (!l2cache_present())
			return;

		if (param_count == 2)
			word = params[1];
		else
			word = NULL;

		l2cache_option(word, L2_CTRL_WP, "Write-through", "enabled", "disabled");

		return;
	}

	if (strcmp(params[0], "hprot") == 0) {
		if (param_count > 2) {
			l2cache_args("l2cache hprot ?boolean?");

			return;
		}

		if (!l2cache_present())
			return;

		if (param_count == 2)
			word = params[1];
		else
			word = NULL;

		l2cache_option(word, L2_CTRL_HP, "Hprot", "enabled", "disabled");

		return;
	}

	if (strcmp(params[0], "split") == 0) {
		if (param_count != 2) {
			l2cache_args("l2cache split ?boolean?");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_split(params[1]);

		return;
	}

	if (strcmp(params[0], "invalidate") == 0) {
		if (param_count != 1) {
			l2cache_args("l2cache invalidate");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_invalidate();

		return;
	}

	if (strcmp(params[0], "flushinvalidate") == 0) {
		if (param_count != 1) {
			l2cache_args("l2cache flushinvalidate");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_flushinvalidate();

		return;
	}

	if (strcmp(params[0], "flush") == 0) {
		if (param_count == 1) {
			if (!l2cache_present())
				return;

			l2cache_flush_all();

			return;
		}

		if (strcmp(params[1], "all") == 0) {
			if (param_count > 3) {
				l2cache_args("l2cache flush all ?mode?");

				return;
			}

			value = 1;

			if (param_count == 3 && l2cache_integer(params[2], &value) < 0)
				return;

			if (!l2cache_present())
				return;

			l2cache_flush_mode(value);

			return;
		}

		if (strcmp(params[1], "mem") == 0) {
			if (param_count < 3 || param_count > 4) {
				l2cache_args("l2cache flush mem addr ?mode?");

				return;
			}

			if (l2cache_integer(params[2], &addr) < 0)
				return;

			value = L2_FMODE_ONE_LINE;

			if (param_count == 4 && l2cache_integer(params[3], &value) < 0)
				return;

			if (!l2cache_present())
				return;

			l2cache_flush_mem(addr, value);

			return;
		}

		if (strcmp(params[1], "direct") == 0) {
			if (param_count < 3 || param_count > 4) {
				l2cache_args("l2cache flush direct addr ?mode?");

				return;
			}

			if (l2cache_integer(params[2], &addr) < 0)
				return;

			value = L2_FMODE_ONE_LINE;

			if (param_count == 4 && l2cache_integer(params[3], &value) < 0)
				return;

			if (!l2cache_present())
				return;

			l2cache_flush_direct(addr, value);

			return;
		}

		l2cache_args("l2cache flush");

		return;
	}

	if (strcmp(params[0], "hit") == 0) {
		if (param_count != 1) {
			l2cache_args("l2cache hit");

			return;
		}

		if (!l2cache_present())
			return;

		l2cache_statistics();

		return;
	}

	if (strcmp(params[0], "smode") == 0) {
		if (param_count > 2) {
			l2cache_args("l2cache smode ?mode?");

			return;
		}

		if (param_count == 2 && l2cache_boolean(params[1], &set) < 0)
			return;

		if (!l2cache_present())
			return;

		l2cache_statistics();

		return;
	}

	if (strcmp(params[0], "error") == 0) {
		if (param_count == 1) {
			if (!l2cache_present())
				return;

			l2cache_error();

			return;
		}

		if (strcmp(params[1], "reset") == 0) {
			if (param_count != 2) {
				l2cache_args("l2cache error reset");

				return;
			}

			if (!l2cache_present())
				return;

			l2cache_error_reset();

			return;
		}

		if (strcmp(params[1], "inject") == 0) {
			if (param_count != 2) {
				l2cache_args("l2cache error inject");

				return;
			}

			if (!l2cache_present())
				return;

			l2cache_error_inject();

			return;
		}

		if (strcmp(params[1], "dcb") == 0) {
			if (param_count > 3) {
				l2cache_args("l2cache error dcb ?value?");

				return;
			}

			value = 0;

			if (param_count == 3 && l2cache_integer(params[2], &value) < 0)
				return;

			if (!l2cache_present())
				return;

			l2cache_error_dcb(param_count == 3, value);

			return;
		}

		if (strcmp(params[1], "tcb") == 0) {
			if (param_count > 3) {
				l2cache_args("l2cache error tcb ?value?");

				return;
			}

			value = 0;

			if (param_count == 3 && l2cache_integer(params[2], &value) < 0)
				return;

			if (!l2cache_present())
				return;

			l2cache_error_tcb(param_count == 3, value);

			return;
		}

		l2cache_args("l2cache error");

		return;
	}

	if (strcmp(params[0], "mtrr") == 0) {
		if (param_count > 3) {
			l2cache_args("l2cache mtrr ?index? ?data?");

			return;
		}

		if (param_count == 1) {
			if (!l2cache_present())
				return;

			l2cache_mtrr_show();

			return;
		}

		if (l2cache_integer(params[1], &index) < 0)
			return;

		value = 0;

		if (param_count == 3 && l2cache_integer(params[2], &value) < 0)
			return;

		if (!l2cache_present())
			return;

		if (index > L2_MTRR_INDEX_MAX) {
			printf("  Index %u is out of range\n", index);

			return;
		}

		if (index >= l2cache_mtrr_count()) {
			printf("  MTRR register %u is not implemented\n", index);

			return;
		}

		l2cache_mtrr(index, param_count == 3, value);

		return;
	}

	if (strcmp(params[0], "lookup") == 0) {
		if (param_count > 2) {
			l2cache_args("l2cache lookup address");

			return;
		}

		addr = 0;

		if (param_count == 2 && l2cache_integer(params[1], &addr) < 0)
			return;

		if (!l2cache_present())
			return;

		l2cache_lookup(addr);

		return;
	}

	if (strcmp(params[0], "show") == 0) {
		if (param_count < 2) {
			l2cache_args("l2cache show subcommand ?arguments ..?");

			return;
		}

		if (strcmp(params[1], "data") == 0) {
			if (param_count > 5) {
				l2cache_args("l2cache show data ?way? ?count? ?start?");

				return;
			}

			way   = 1;
			count = 0;
			start = 0;

			if (param_count >= 3 && l2cache_integer(params[2], &way) < 0)
				return;

			if (!l2cache_present())
				return;

			if (way < 1 || way > L2_DIAG_WAYS) {
				printf("  Way-%u out of range!\n", way);

				return;
			}

			count = l2cache_lines();

			if (param_count >= 4 && l2cache_integer(params[3], &count) < 0)
				return;

			if (param_count == 5 && l2cache_integer(params[4], &start) < 0)
				return;

			l2cache_show_data(way, count, start);

			return;
		}

		if (strcmp(params[1], "tag") == 0) {
			if (param_count > 4) {
				l2cache_args("l2cache show tag  ?count? ?start?");

				return;
			}

			count = 0;
			start = 0;

			if (param_count >= 3 && l2cache_integer(params[2], &count) < 0)
				return;

			if (!l2cache_present())
				return;

			if (param_count < 3)
				count = l2cache_lines();

			if (param_count == 4 && l2cache_integer(params[3], &start) < 0)
				return;

			l2cache_show_tag(count, start);

			return;
		}

		printf("  bad subcommand \"%s\": must be tag or data\n", params[1]);

		return;
	}

	l2cache_args("l2cache");
}
