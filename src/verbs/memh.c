/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/memh.c
 *
 * @brief memh command
 *
 * The 'memh' verb of the console command line interface: read device
 * memory as 16-bit half-words, two bytes of a 32-bit word per listing
 * row. The parameters are parsed as for the 'mem' command (verbs/mem.c),
 * which also renders the characters of a row.
 */

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


struct memh_listing {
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

static void memh_print_word(struct memh_listing *listing, uint16_t data)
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
		printf("  %#08x  ", listing->addr);

		listing->addr += 16;
	}

	printf("%04x  ", data);

	listing->chars[listing->index++] = data;
}


/* close the listing with the characters of the row being printed
 *
 * listing: the state of the listing
 */

static void memh_print_last(struct memh_listing *listing)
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

static uint16_t memh_half(const uint32_t *words, uint32_t offset)
{
	if (offset & 0x2)
		return (uint16_t)(words[offset / 4] & 0xFFFF);

	return (uint16_t)(words[offset / 4] >> 16);
}


static void memh(uint32_t start_addr, uint32_t length, const struct mem_options *options, uint32_t cpu)
{
	uint32_t addr;
	uint32_t done;
	uint32_t word;
	uint32_t max_addr;
	uint32_t since_delay;

	struct memh_listing listing;

	uint32_t words[MEM_BLOCK_SIZE / sizeof(uint32_t) + 1];


	since_delay = 0;
	done = 0;

	listing.addr  = start_addr;
	listing.index = 0;

	/* no block size: every half-word reads its containing word */
	if (options->bsize == 0) {
		max_addr = start_addr + length;

		for (addr = start_addr; addr < max_addr; addr += 2) {
			if (options->asi < 0)
				word = ioread32(addr & ~0x3UL);
			else
				mem_read_words_cpu(addr & ~0x3UL, &word, 1, options->asi, cpu);

			memh_print_word(&listing, memh_half(&word, addr & 0x3));
		}

		memh_print_last(&listing);

		return;
	}

	while (done < length) {
		uint32_t chunk;
		uint32_t offset;
		uint32_t aligned;
		uint32_t block_words;

		size_t i;


		addr = start_addr + done;
		chunk = length - done;
		if (chunk > options->bsize)
			chunk = options->bsize;

		aligned = addr & ~0x3UL;
		offset = addr - aligned;
		block_words = (offset + chunk + 3) / 4;

		mem_read_words_cpu(aligned, words, block_words, options->asi, cpu);

		for (i = 0; i < chunk; i += 2)
			memh_print_word(&listing, memh_half(words, offset + i));

		done += chunk;
		since_delay += chunk;
		mem_delay(options, &since_delay);
	}

	memh_print_last(&listing);
}


void cli_memh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t cpu;
	uint32_t addr;
	uint32_t length;

	bool cpu_given;

	struct mem_options options;


	result = mem_parse_options(command, params, &param_count, 2, true, &options);
	if (result < 0)
		return;

	result = mem_read_params(command, params, param_count, &addr, &length, &cpu_given, &cpu);
	if (result < 0)
		return;

	if (options.asi >= 0) {
		if (cpu_given && cpu >= target_get_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}

		dsu_set_asi_reg(cpu, (uint32_t)options.asi);
	}

	if ((int32_t)length <= 0)
		return;

	memh(addr, length, &options, cpu);
}
