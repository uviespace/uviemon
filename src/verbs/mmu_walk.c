/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mmu_walk.c
 *
 * @brief SRMMU virtual address translation helper
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cli.h>
#include <leon_dsu.h>
#include <mmu_walk.h>
#include <target.h>


#define SRMMU_CTRL_ENABLE 0x1

#define SRMMU_ET_MASK 0x3

#define SRMMU_ET_PTD 0x1

#define SRMMU_ET_PTE 0x2

#define SRMMU_PTD_PMASK 0xFFFFFFFCU

#define SRMMU_PTE_PMASK 0xFFFFFF00U

#define SRMMU_PAGE_SIZE 0x1000

#define SRMMU_PAGE_OFFSET_MASK 0xFFF

#define SRMMU_PAGE_SHIFT 4

#define PTE_CACHE (1U << 7)

#define PTE_DIRTY (1U << 6)

#define PTE_REF (1U << 5)

#define MMU_REGION_SHIFT 24

#define MMU_REGION_MASK 0xFF

#define MMU_SEGMENT_SHIFT 18

#define MMU_SEGMENT_MASK 0x3F

#define MMU_PAGE_SHIFT 12

#define MMU_PAGE_MASK 0x3F

#define MMU_TABLE_REGIONS 256

#define MMU_TABLE_SEGMENTS 64

#define MMU_TABLE_PAGES 64

#define MMU_LEVELS 4

static const char * const mmu_level_name[MMU_LEVELS] = {
	"Context",
	"Region",
	"Segment",
	"Page",
};

static const uint32_t mmu_level_shift[MMU_LEVELS] = {
	0,
	MMU_REGION_SHIFT,
	MMU_SEGMENT_SHIFT,
	MMU_PAGE_SHIFT,
};

static const uint32_t mmu_level_mask[MMU_LEVELS] = {
	0,
	MMU_REGION_MASK,
	MMU_SEGMENT_MASK,
	MMU_PAGE_MASK,
};

static const uint32_t mmu_leaf_mask[MMU_LEVELS] = {
	0,
	0x00FFFFFFU,
	0x0003FFFFU,
	0x00000FFFU,
};

static const char * const mmu_options[] = {
	"--",
	"-v",
};

static const char * const mmu_access[] = {
	"r--r--",
	"rw-rw-",
	"r-xr-x",
	"rwxrwx",
	"--x--x",
	"rw----",
	"r-x---",
	"rwx---",
};

struct table_range {
	uint32_t va;
	uint32_t pa;
	uint32_t pte;
	uint32_t pages;
	bool active;
};

struct mmu_walk_row {
	const char *label;
	int32_t index;
	uint32_t addr;
	uint32_t entry;
};


static uint32_t mmu_read(uint32_t cpu, uint32_t offset)
{
	dsu_set_asi_reg(cpu, MMU_ASI);

	return dsu_asi_read(cpu, offset);
}


static void mmu_access_string(uint32_t pte, char *text)
{
	char ch;

	uint32_t code;


	code = (pte >> 2) & 7;

	if (pte & PTE_CACHE)
		ch = 'c';
	else
		ch = '-';

	text[0] = ch;
	memcpy(text + 1, mmu_access[code], 6);
	text[7] = '\0';
}


static void mmu_page_flags(uint32_t pte, char *flags)
{
	char ch;


	if (pte & PTE_DIRTY)
		ch = 'm';
	else
		ch = '-';

	flags[0] = ch;

	if (pte & PTE_REF)
		ch = 'r';
	else
		ch = '-';

	flags[1] = ch;
	flags[2] = '\0';
}


static const char *mmu_entry_type(uint32_t entry)
{
	switch (entry & SRMMU_ET_MASK) {
	case SRMMU_ET_PTD:
		return "PTD";
	case SRMMU_ET_PTE:
		return "PTE";
	default:
		return "INV";
	}
}


static void mmu_walk_line(const char *label, int32_t index, uint32_t addr, uint32_t entry)
{
	printf("  SRMMU  %-8s%4d  0x%08x  %s: 0x%08x\n", label, index, addr,
	       mmu_entry_type(entry), entry);
}


static uint32_t mmu_table_base(uint32_t entry)
{
	return (entry & SRMMU_PTD_PMASK) << SRMMU_PAGE_SHIFT;
}


static uint32_t mmu_page_base(uint32_t entry)
{
	return (entry & SRMMU_PTE_PMASK) << SRMMU_PAGE_SHIFT;
}


static int mmu_match_option(const char *arg)
{
	int i;
	int match;
	int matches;

	size_t len;


	match = -1;
	matches = 0;

	len = strlen(arg);

	for (i = 0; i < (int)(sizeof(mmu_options) / sizeof(mmu_options[0])); i++) {
		if (strncmp(mmu_options[i], arg, len) == 0) {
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


static bool mmu_option_candidate(const char *arg)
{
	if (arg[0] != '-')
		return false;

	/* a negative number is a positional argument */
	if (arg[1] >= '0' && arg[1] <= '9')
		return false;

	return true;
}


static void mmu_table_emit(uint32_t va, uint32_t pa, uint32_t pte, uint32_t pages, bool verbose)
{
	char text[4];
	char flags[3];
	char access[8];


	mmu_access_string(pte, access);
	text[0] = '\0';

	if (verbose) {
		mmu_page_flags(pte, flags);
		text[0] = flags[0];
		text[1] = flags[1];
		text[2] = '\0';
	}

	printf("  0x%08x-0x%08x 0x%08x-0x%08x %s%s %u\n", va,
	       va + pages * SRMMU_PAGE_SIZE - 1, pa,
	       pa + pages * SRMMU_PAGE_SIZE - 1, access, text, pages);
}


static void mmu_range_flush(struct table_range *range, bool verbose)
{
	if (!range->active)
		return;

	mmu_table_emit(range->va, range->pa, range->pte, range->pages, verbose);

	range->active = false;
}


static void mmu_range_add(struct table_range *range, uint32_t va, uint32_t pa, uint32_t pte, bool verbose)
{
	if (verbose) {
		mmu_table_emit(va, pa, pte, 1, true);

		return;
	}

	if (range->active) {
		if (va == range->va + range->pages * SRMMU_PAGE_SIZE &&
		    pa == range->pa + range->pages * SRMMU_PAGE_SIZE &&
		    (pte & 0xFC) == (range->pte & 0xFC)) {
			range->pages++;

			return;
		}
	}

	mmu_range_flush(range, false);

	range->va     = va;
	range->pa     = pa;
	range->pte    = pte;
	range->pages  = 1;
	range->active = true;
}


/**
 * @brief translate a virtual address through the SRMMU
 *
 * @param cpu the CPU whose MMU is used
 * @param va the virtual address
 * @param ctx the context to use when ctx_given is set
 * @param ctx_given selects the context register when false
 * @param verbose prints every page-table entry read
 * @param pa the translated physical address
 * @param pte the page-table entry of a valid translation
 *
 * @return the translation status
 */

enum mmu_translate_status mmu_translate(uint32_t cpu, uint32_t va, int32_t ctx, bool ctx_given,
					bool verbose, uint32_t *pa, uint32_t *pte)
{
	int rows;
	int level;

	uint32_t addr;
	uint32_t base;
	uint32_t ctrl;
	uint32_t entry;
	uint32_t index;

	enum mmu_translate_status status;

	struct mmu_walk_row walk[MMU_LEVELS];


	ctrl = mmu_read(cpu, MMU_CTRL_OFFSET);
	if ((ctrl & SRMMU_CTRL_ENABLE) == 0)
		return MMU_TRANSLATE_DISABLED;

	if (!ctx_given)
		ctx = (int32_t)mmu_read(cpu, MMU_CTX_OFFSET);

	base = mmu_read(cpu, MMU_CTAB_PTR_OFFSET) << SRMMU_PAGE_SHIFT;
	rows = 0;
	status = MMU_TRANSLATE_PAST_END;

	for (level = 0; level < MMU_LEVELS; level++) {
		if (level == 0)
			index = (uint32_t)ctx;
		else
			index = (va >> mmu_level_shift[level]) & mmu_level_mask[level];

		addr = base + index * 4;
		entry = ioread32(addr);

		walk[rows].label = mmu_level_name[level];
		walk[rows].index = (int32_t)index;
		walk[rows].addr  = addr;
		walk[rows].entry = entry;
		rows++;

		if ((entry & SRMMU_ET_MASK) == SRMMU_ET_PTE) {
			(*pte) = entry;
			(*pa)  = mmu_page_base(entry) | (va & mmu_leaf_mask[level]);
			status = MMU_TRANSLATE_VALID;

			break;
		}

		if ((entry & SRMMU_ET_MASK) != SRMMU_ET_PTD) {
			status = MMU_TRANSLATE_INVALID;

			break;
		}

		base = mmu_table_base(entry);
	}

	if (verbose && status != MMU_TRANSLATE_PAST_END) {
		for (level = 0; level < rows; level++) {
			mmu_walk_line(walk[level].label, walk[level].index,
				      walk[level].addr, walk[level].entry);
		}
	}

	return status;
}


/**
 * @brief translate an address for the virtual memory read commands
 *
 * The active processor's MMU and context register are used. A disabled
 * MMU prints the reason the read cannot be done; a failed page-table walk
 * prints the read-failure line with the status of the walk.
 *
 * @param va the virtual address
 * @param pa the translated physical address
 *
 * @return true when the address is translated, false when the read shall
 *         stop after the printed reason
 */

bool mmu_require_translation(uint32_t cpu, uint32_t va, uint32_t *pa)
{
	uint32_t pte;

	enum mmu_translate_status status;


	status = mmu_translate(cpu, va, 0, false, false, pa, &pte);
	if (status == MMU_TRANSLATE_DISABLED) {
		printf("  MMU disabled!\n");

		return false;
	}

	if (status == MMU_TRANSLATE_PAST_END) {
		printf("  Read address 0x%x failed (1, Unknown failure!)\n", va);

		return false;
	}

	if (status == MMU_TRANSLATE_INVALID) {
		printf("  Read address 0x%x failed (28, Page fault!)\n", va);

		return false;
	}

	return true;
}


/**
 * @brief translate an address for the virtual memory write commands
 *
 * The MMU and context register of the given processor are used. A disabled
 * MMU prints the reason the write cannot be done, and a failed page-table
 * walk prints the write-failure line with the address the command was
 * given.
 *
 * @param cpu the CPU whose MMU is used
 * @param start the address the command was given
 * @param va the virtual address to translate
 * @param pa the translated physical address
 *
 * @return the bytes of the page that remain from va, or 0 when the write
 *         shall stop after the printed reason
 */

uint32_t mmu_require_write_translation(uint32_t cpu, uint32_t start, uint32_t va, uint32_t *pa)
{
	uint32_t pte;

	enum mmu_translate_status status;


	status = mmu_translate(cpu, va, 0, false, false, pa, &pte);
	if (status == MMU_TRANSLATE_DISABLED) {
		printf("  MMU disabled!\n");

		return 0;
	}

	if (status == MMU_TRANSLATE_PAST_END) {
		printf("  Write address 0x%x failed (1, Unknown failure!)\n", start);

		return 0;
	}

	if (status == MMU_TRANSLATE_INVALID) {
		printf("  Write address 0x%x failed (28, Page fault!)\n", start);

		return 0;
	}

	return SRMMU_PAGE_SIZE - (va & SRMMU_PAGE_OFFSET_MASK);
}


/**
 * @brief print the result line of a translation
 *
 * @param va the virtual address
 * @param status the translation status
 * @param pa the translated physical address
 * @param pte the page-table entry of a valid translation
 */

void mmu_print_translation(uint32_t va, enum mmu_translate_status status, uint32_t pa, uint32_t pte)
{
	char flags[3];
	char access[8];


	if (status == MMU_TRANSLATE_DISABLED) {
		printf("  0x%08x         -> 0x%08x          [Disabled] [--]\n", va, va);

		return;
	}

	if (status == MMU_TRANSLATE_INVALID) {
		printf("  0x%08x         -> %-10s  [Invalid] [--]\n", va, "-");

		return;
	}

	mmu_access_string(pte, access);
	mmu_page_flags(pte, flags);

	printf("  0x%08x         -> 0x%08x          [%s] [%c%c]\n", va, pa,
	       access, flags[0], flags[1]);
}


/**
 * @brief print the mapped pages of an SRMMU context
 *
 * @param cpu the CPU whose MMU is used
 * @param ctx the context to use when ctx_given is set
 * @param ctx_given selects the context register when false
 * @param verbose prints one line per page instead of merged ranges
 */

void mmu_print_table(uint32_t cpu, int32_t ctx, bool ctx_given, bool verbose)
{
	uint32_t pa;
	uint32_t va;
	uint32_t ctab;
	uint32_t ctrl;
	uint32_t page;
	uint32_t entry;
	uint32_t region;
	uint32_t segment;

	struct table_range range;

	uint32_t l1[MMU_TABLE_REGIONS];
	uint32_t l2[MMU_TABLE_SEGMENTS];
	uint32_t l3[MMU_TABLE_PAGES];


	range.active = false;

	ctrl = mmu_read(cpu, MMU_CTRL_OFFSET);
	if ((ctrl & SRMMU_CTRL_ENABLE) == 0) {
		printf("  MMU disabled!\n");

		return;
	}

	if (!ctx_given)
		ctx = (int32_t)mmu_read(cpu, MMU_CTX_OFFSET);

	ctab = mmu_read(cpu, MMU_CTAB_PTR_OFFSET) << SRMMU_PAGE_SHIFT;

	printf("  SRMMU Table %d for CPU%d\n", ctx, cpu);

	if (verbose)
		printf("  VIRTUAL ADDRESS       PHYSICAL ADDRESS      ACCESS     PAGES\n");
	else
		printf("  VIRTUAL ADDRESS       PHYSICAL ADDRESS      ACCESS  PAGES\n");

	entry = ioread32(ctab + (uint32_t)ctx * 4);
	if ((entry & SRMMU_ET_MASK) != SRMMU_ET_PTD)
		return;

	ioread32_buffer(mmu_table_base(entry), l1, MMU_TABLE_REGIONS);

	for (region = 0; region < MMU_TABLE_REGIONS; region++) {
		if ((l1[region] & SRMMU_ET_MASK) != SRMMU_ET_PTD)
			continue;

		ioread32_buffer(mmu_table_base(l1[region]), l2, MMU_TABLE_SEGMENTS);

		for (segment = 0; segment < MMU_TABLE_SEGMENTS; segment++) {
			if ((l2[segment] & SRMMU_ET_MASK) != SRMMU_ET_PTD)
				continue;

			ioread32_buffer(mmu_table_base(l2[segment]), l3, MMU_TABLE_PAGES);

			for (page = 0; page < MMU_TABLE_PAGES; page++) {
				if ((l3[page] & SRMMU_ET_MASK) != SRMMU_ET_PTE)
					continue;

				va = (region << MMU_REGION_SHIFT) |
				     (segment << MMU_SEGMENT_SHIFT) |
				     (page << MMU_PAGE_SHIFT);
				pa = mmu_page_base(l3[page]);

				mmu_range_add(&range, va, pa, l3[page], verbose);
			}
		}
	}

	mmu_range_flush(&range, verbose);
}


/**
 * @brief scan the options shared by the mmu va, walk and table forms
 *
 * @param name the command name used in a diagnostic
 * @param argc the number of parameters
 * @param params the parameter list
 * @param positional the positional parameter indexes
 * @param positional_count the number of positional parameters
 * @param verbose set when -v was given
 *
 * @return 0 on success, -1 after printing a diagnostic
 */

int mmu_scan_options(const char *name, int argc, char (*params)[MAX_PARAM_LENGTH],
		     int *positional, int *positional_count, bool *verbose)
{
	int i;
	int count;
	int match;

	bool end;


	end = false;
	count = 0;
	(*verbose) = false;

	for (i = 0; i < argc; i++) {
		if (end || !mmu_option_candidate(params[i])) {
			positional[count] = i;
			count++;

			continue;
		}

		match = mmu_match_option(params[i]);
		if (match == -1) {
			printf("  bad %s option \"%s\": must be -- or -v\n", name, params[i]);

			return -1;
		}

		if (match == -2) {
			printf("  ambiguous %s option \"%s\": must be -- or -v\n", name, params[i]);

			return -1;
		}

		if (strcmp(mmu_options[match], "--") == 0) {
			end = true;

			continue;
		}

		(*verbose) = true;
	}

	(*positional_count) = count;

	return 0;
}


/**
 * @brief run the va or walk form shared by mmu and the standalone verbs
 *
 * @param name the usage name of the command
 * @param argc the number of parameters
 * @param params the parameter list
 * @param walk selects the walk form, which always prints the walk
 */

void mmu_translate_command(const char *name, int argc, char (*params)[MAX_PARAM_LENGTH], bool walk)
{
	int count;
	int result;

	int32_t ctx;
	int32_t index;

	uint32_t pa;
	uint32_t va;
	uint32_t cpu;
	uint32_t pte;
	uint32_t cpu_index;

	bool verbose;
	bool ctx_given;

	enum mmu_translate_status status;

	int positional[MAX_PARAMETERS];


	result = mmu_scan_options(name, argc, params, positional, &count, &verbose);
	if (result != 0)
		return;

	if (count == 0) {
		printf("  wrong # args: should be \"%s ?options? vaddr ?ctx? ?cpu#?\"\n", name);

		return;
	}

	cpu = target_get_active_cpu();

	if (parse_cpu_selector(params[positional[count - 1]], &cpu_index)) {
		count--;
		if (count == 0) {
			printf("  wrong # args: should be \"%s ?options? "
			       "vaddr ?ctx? ?cpu#?\"\n", name);

			return;
		}

		if (cpu_index >= target_get_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}

		cpu = cpu_index;
	}

	if (parse_address(params[positional[0]], &va) != 0)
		return;

	ctx_given = false;
	ctx = 0;

	if (count >= 2) {
		if (parse_integer32(params[positional[1]], &index) != 0) {
			printf("  Bad argument \"%s\" : Argument is not a "
			       "valid integer\n", params[positional[1]]);

			return;
		}

		if (index >= 0) {
			ctx = index;
			ctx_given = true;
		}
	}

	if (count > 2) {
		printf("  wrong # args: should be \"%s ?options? vaddr ?ctx? ?cpu#?\"\n", name);

		return;
	}

	status = mmu_translate(cpu, va, ctx, ctx_given, walk || verbose, &pa, &pte);
	if (status == MMU_TRANSLATE_PAST_END) {
		printf("  Unknown failure!\n");

		return;
	}

	if (walk) {
		if (status == MMU_TRANSLATE_DISABLED) {
			printf("  MMU disabled!\n");

			return;
		}

		mmu_print_translation(va, status, pa, pte);

		return;
	}

	if (status == MMU_TRANSLATE_DISABLED && verbose)
		return;

	mmu_print_translation(va, status, pa, pte);
}


/**
 * @brief run the table form shared by mmu
 *
 * @param name the usage name of the command
 * @param argc the number of parameters
 * @param params the parameter list
 */

void mmu_table_command(const char *name, int argc, char (*params)[MAX_PARAM_LENGTH])
{
	int count;
	int result;

	int32_t ctx;
	int32_t index;

	uint32_t cpu;
	uint32_t cpu_index;

	bool verbose;
	bool ctx_given;

	int positional[MAX_PARAMETERS];


	result = mmu_scan_options(name, argc, params, positional, &count, &verbose);
	if (result != 0)
		return;

	cpu = target_get_active_cpu();

	if (count > 0)
		result = parse_cpu_selector(params[positional[count - 1]], &cpu_index);

	if (result) {
		count--;

		if (cpu_index >= target_get_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}

		cpu = cpu_index;
	}

	ctx_given = false;
	ctx = 0;

	if (count == 1) {
		if (parse_integer32(params[positional[0]], &index) != 0) {
			printf("  wrong # args: should be \"%s ?options? ?ctx? ?cpu#?\"\n", name);

			return;
		}

		if (index >= 0) {
			ctx = index;
			ctx_given = true;
		}
	} else if (count > 1) {
		printf("  wrong # args: should be \"%s ?options? ?ctx? ?cpu#?\"\n", name);

		return;
	}

	mmu_print_table(cpu, ctx, ctx_given, verbose);
}
