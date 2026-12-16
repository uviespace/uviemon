/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/vmem.c
 *
 * @brief vmem command
 *
 * The 'vmem' verb of the console command line interface: read device
 * memory as 32-bit words. The parameters and the options are taken as
 * for the 'mem' command (verbs/mem.c).
 */

#include <stdlib.h>

#include <cli.h>
#include <mmu_walk.h>
#include <target.h>


#define MEM_SHOW_WIDTH		4	/* the words printed on one row */

struct vmem_listing {
	uint32_t addr;
	uint32_t index;
	uint32_t chars[MEM_SHOW_WIDTH];
};


/* print one word of a listing, the previous row is closed with its
 * characters when it is full
 *
 * listing: the state of the listing, updated in place
 * word: the word to print
 */

static void vmem_print_word(struct vmem_listing *listing, uint32_t word)
{
	uint32_t pad;

	char string_output[4 * MEM_SHOW_WIDTH + 1];


	if (listing->index == MEM_SHOW_WIDTH) {
		hex_to_string_32(listing->chars, string_output, MEM_SHOW_WIDTH);

		pad = (MEM_SHOW_WIDTH - listing->index) * 10 + 2;
		printf("%*s%s\n", (int)pad, "", string_output);

		listing->index = 0;
	}

	if (listing->index == 0) {
		printf("  0x%08x  ", listing->addr);

		listing->addr += 16;
	}

	printf("%08x  ", word);

	listing->chars[listing->index++] = word;
}


/* close the listing with the characters of the row being printed
 *
 * listing: the state of the listing
 */

static void vmem_print_last(struct vmem_listing *listing)
{
	uint32_t pad;

	char string_output[4 * MEM_SHOW_WIDTH + 1];


	hex_to_string_32(listing->chars, string_output, listing->index);

	pad = (MEM_SHOW_WIDTH - listing->index) * 10 + 2;
	printf("%*s%s\n", (int)pad, "", string_output);
}


void cli_vmem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t i;
	uint32_t pa;
	uint32_t cpu;
	uint32_t addr;
	uint32_t done;
	uint32_t words;
	uint32_t length;
	uint32_t block_words;
	uint32_t since_delay;

	bool cpu_given;

	struct mem_options options;

	struct vmem_listing listing;

	uint32_t *buffer;


	result = mem_parse_options(command, params, &param_count, 4, false, &options);
	if (result < 0)
		return;

	result = mem_read_params(command, params, param_count, &addr, &length, &cpu_given, &cpu);
	if (result < 0)
		return;

	if (cpu_given && cpu >= target_get_cpu_count()) {
		printf("  CPU not found!\n");

		return;
	}

	/* the start of the range is rounded down to a word */
	addr &= ~0x3UL;

	/* a range without bytes still shows the state of the translation */
	if ((int32_t)length <= 0) {
		mmu_require_translation(cpu, addr, &pa);

		return;
	}

	words = (length + 3) / 4;
	buffer = malloc(words * sizeof(uint32_t));
	if (buffer == NULL)
		return;

	listing.addr  = addr;
	listing.index = 0;

	if (options.bsize == 0) {
		for (done = 0; done < words; ) {
			uint32_t count;

			bool translated;


			count = words - done;
			if (count > MEM_BLOCK_SIZE / sizeof(uint32_t))
				count = MEM_BLOCK_SIZE / sizeof(uint32_t);

			translated = mmu_require_translation(cpu, addr + 4 * done, &pa);
			if (!translated) {
				free(buffer);

				return;
			}

			mem_read_words(pa, buffer + done, count, -1);

			done += count;
		}

		for (i = 0; i < words; i++)
			vmem_print_word(&listing, buffer[i]);

		vmem_print_last(&listing);
		free(buffer);

		return;
	}

	block_words = options.bsize / 4;
	if (block_words > MEM_BLOCK_SIZE / sizeof(uint32_t))
		block_words = MEM_BLOCK_SIZE / sizeof(uint32_t);

	since_delay = 0;

	for (done = 0; done < words; ) {
		uint32_t count;


		count = words - done;
		if (count > block_words)
			count = block_words;

		if (!mmu_require_translation(cpu, addr + 4 * done, &pa)) {
			free(buffer);

			return;
		}

		mem_read_words(pa, buffer, count, -1);

		for (i = 0; i < count; i++)
			vmem_print_word(&listing, buffer[i]);

		done += count;

		since_delay += 4 * count;
		mem_delay(&options, &since_delay);
	}

	vmem_print_last(&listing);
	free(buffer);
}
