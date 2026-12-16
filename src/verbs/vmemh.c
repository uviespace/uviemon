/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/vmemh.c
 *
 * @brief vmemh command
 *
 * The 'vmemh' verb of the console command line interface: read device
 * memory as 16-bit half-words, eight half-words of a 32-bit word group
 * per listing row. The parameters and the options are taken as for the
 * 'mem' command (verbs/mem.c), which also renders the characters of a
 * row.
 */

#include <cli.h>
#include <mmu_walk.h>
#include <target.h>


struct vmemh_listing {
	uint32_t addr;
	uint16_t index;
	uint16_t chars[8];
};


/* print one half-word of a listing, the previous row is closed when it
 * is full
 *
 * listing: the state of the listing, updated in place
 * data: the half-word to print
 */

static void vmemh_print_word(struct vmemh_listing *listing, uint16_t data)
{
	uint32_t pad;

	char string_output[17];


	if (listing->index == 8) {
		hex_to_string_16(listing->chars, string_output, 8);

		pad = (8 - listing->index) * 6 + 1;
		printf("%*s%s\n", (int)pad, "", string_output);

		listing->index = 0;
	}

	if (listing->index == 0) {
		printf("  0x%08x  ", listing->addr);

		listing->addr += 16;
	}

	printf("%04x  ", data);

	listing->chars[listing->index++] = data;
}


/* close the listing with the characters of the row being printed
 *
 * listing: the state of the listing
 */

static void vmemh_print_last(struct vmemh_listing *listing)
{
	uint32_t pad;

	char string_output[17];


	hex_to_string_16(listing->chars, string_output, listing->index);

	pad = (8 - listing->index) * 6 + 1;
	printf("%*s%s\n", (int)pad, "", string_output);
}


/* the half-word at an address within a block of words, an even address
 * holds the high half of the word and an odd one the low half
 *
 * words: the block
 * offset: the byte offset within the block
 * returns the half-word value
 */

static uint16_t vmemh_half(const uint32_t *words, uint32_t offset)
{
	if (offset & 0x2)
		return (uint16_t)(words[offset / 4] & 0xFFFF);

	return (uint16_t)(words[offset / 4] >> 16);
}


void cli_vmemh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t i;
	uint32_t pa;
	uint32_t cpu;
	uint32_t addr;
	uint32_t done;
	uint32_t word;
	uint32_t count;
	uint32_t length;
	uint32_t since_delay;

	bool cpu_given;
	bool translated;

	struct mem_options options;

	struct vmemh_listing listing;


	since_delay = 0;
	done = 0;

	result = mem_parse_options(command, params, &param_count, 2, false, &options);
	if (result < 0)
		return;

	result = mem_read_params(command, params, param_count, &addr, &length, &cpu_given, &cpu);
	if (result < 0)
		return;

	if (cpu_given && cpu >= target_get_cpu_count()) {
		printf("  CPU not found!\n");

		return;
	}

	/* a range without bytes still shows the state of the translation */
	if ((int32_t)length <= 0) {
		mmu_require_translation(cpu, addr & ~0x3UL, &pa);

		return;
	}

	count = (length + 1) / 2;

	listing.addr  = addr;
	listing.index = 0;

	/* no block size: every half-word reads its containing word */
	if (options.bsize == 0) {
		for (i = 0; i < count; i++) {
			translated = mmu_require_translation(cpu, (addr + i * 2) & ~0x3UL, &pa);
			if (!translated)
				return;

			word = ioread32(pa);

			vmemh_print_word(&listing, vmemh_half(&word, (addr + i * 2) & 0x3));
		}

		vmemh_print_last(&listing);

		return;
	}

	while (done < count) {
		uint32_t chunk;
		uint32_t offset;
		uint32_t aligned;
		uint32_t block_words;

		uint32_t words[MEM_BLOCK_SIZE / sizeof(uint32_t) + 1];


		chunk = count - done;
		if (chunk > options.bsize / 2)
			chunk = options.bsize / 2;

		aligned = (addr + done * 2) & ~0x3UL;
		offset = addr + done * 2 - aligned;
		block_words = (offset + chunk * 2 + 3) / 4;

		if (!mmu_require_translation(cpu, aligned, &pa))
			return;

		mem_read_words(pa, words, block_words, -1);

		for (i = 0; i < chunk; i++)
			vmemh_print_word(&listing, vmemh_half(words, offset + i * 2));

		done += chunk;

		since_delay += chunk * 2;
		mem_delay(&options, &since_delay);
	}

	vmemh_print_last(&listing);
}
