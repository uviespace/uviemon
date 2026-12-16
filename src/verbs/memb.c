/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/memb.c
 *
 * @brief memb command
 *
 * The 'memb' verb of the console command line interface: read device
 * memory as 8-bit bytes, sixteen bytes of a 32-bit word group per
 * listing row. The parameters are parsed as for the 'mem' command
 * (verbs/mem.c), which also renders the characters of a row.
 */

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


struct memb_listing {
	uint32_t addr;
	uint16_t index;
	uint8_t chars[16];
};


/* print one byte of a listing, the previous row is closed when it is
 * full
 *
 * listing: the state of the listing, updated in place
 * data: the byte to print
 */

static void memb_print_byte(struct memb_listing *listing, uint8_t data)
{
	uint32_t pad;

	char string_output[17];


	if (listing->index == 16) {
		hex_to_string_8(listing->chars, string_output, 16);

		pad = (16 - listing->index) * 3 + 1;
		printf("%*s%s\n", (int)pad, "", string_output);

		listing->index = 0;
	}

	if (listing->index == 0) {
		printf("  %#08x  ", listing->addr);

		listing->addr += 16;
	}

	printf("%02x ", data);

	listing->chars[listing->index++] = data;
}


/* close the listing with the characters of the row being printed
 *
 * listing: the state of the listing
 */

static void memb_print_last(struct memb_listing *listing)
{
	uint32_t pad;

	char string_output[17];


	hex_to_string_8(listing->chars, string_output, listing->index);

	pad = (16 - listing->index) * 3 + 1;
	printf("%*s%s\n", (int)pad, "", string_output);
}


/* the byte at an address within a block of words, the target stores the
 * byte in lane 3 minus addr&3 of the word
 *
 * words: the block
 * offset: the byte offset within the block
 * returns the byte value
 */

static uint8_t memb_byte(const uint32_t *words, uint32_t offset)
{
	return (uint8_t)((words[offset / 4] >> (8 * (3 - (offset & 0x3)))) & 0xFF);
}


static void memb(uint32_t start_addr, uint32_t length, const struct mem_options *options, uint32_t cpu)
{
	uint32_t addr;
	uint32_t done;
	uint32_t word;
	uint32_t max_addr;
	uint32_t since_delay;

	struct memb_listing listing;

	uint32_t words[MEM_BLOCK_SIZE / sizeof(uint32_t) + 1];


	since_delay = 0;
	done = 0;

	listing.addr  = start_addr;
	listing.index = 0;

	/* no block size: every byte reads its containing word */
	if (options->bsize == 0) {
		max_addr = start_addr + length;

		for (addr = start_addr; addr < max_addr; addr++) {
			if (options->asi < 0)
				word = ioread32(addr & ~0x3UL);
			else
				mem_read_words_cpu(addr & ~0x3UL, &word, 1, options->asi, cpu);

			memb_print_byte(&listing, memb_byte(&word, addr & 0x3));
		}

		memb_print_last(&listing);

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

		for (i = 0; i < chunk; i++)
			memb_print_byte(&listing, memb_byte(words, offset + i));

		done += chunk;
		since_delay += chunk;
		mem_delay(options, &since_delay);
	}

	memb_print_last(&listing);
}


void cli_memb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t cpu;
	uint32_t addr;
	uint32_t length;

	bool cpu_given;

	struct mem_options options;


	result = mem_parse_options(command, params, &param_count, 1, true, &options);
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

	memb(addr, length, &options, cpu);
}
