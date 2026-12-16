/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/mem.c
 *
 * @brief mem command
 *
 * The 'mem' verb of the console command line interface: read device
 * memory as 32-bit words. The 'memh' (verbs/memh.c) and 'memb'
 * (verbs/memb.c) commands print the same listing in 16-bit half-words
 * and 8-bit bytes and share the parameter parsing and the character
 * rendering of this file.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>


#define MEM_SHOW_WIDTH		4	/* the words printed on one row */

#define MEM_ROW_BYTES		16	/* the bytes of one listing row */

#define MEM_OPTION_SCOPE	"--, -asi, -bsize, or -delay"

#define VMEM_OPTION_SCOPE	"--, -bsize, or -delay"

/* the printed state of a memory listing: the address of the row that is
 * being printed and the words collected in it
 */

struct mem_listing {
	uint32_t addr;
	uint32_t index;
	uint32_t chars[MEM_SHOW_WIDTH];
};

/* one option of the mem family: the matching is done against the whole
 * list so that a prefix is ambiguous, while an option that only changes
 * the value returned to scripts is not parsed and not listed
 */

struct mem_option_desc {
	const char *name;
	bool value;
	bool scope;
};

static const struct mem_option_desc mem_options[] = {
	{"--",      false, true},
	{"-ascii",  false, false},
	{"-asi",    true,  true},
	{"-bsize",  true,  true},
	{"-cstr",   false, false},
	{"-dec",    false, false},
	{"-delay",  true,  true},
	{"-x",      false, false},
};

static const struct mem_option_desc vmem_options[] = {
	{"--",      false, true},
	{"-ascii",  false, false},
	{"-bsize",  true,  true},
	{"-cstr",   false, false},
	{"-dec",    false, false},
	{"-delay",  true,  true},
	{"-x",      false, false},
};


/* print one word of a memory listing, one row every MEM_SHOW_WIDTH
 * words, the previous row is closed with its characters
 *
 * listing: the state of the listing, updated in place
 * word: the word to print
 */

static void mem_print_word(struct mem_listing *listing, uint32_t word)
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
		printf("  %#08x  ", listing->addr);

		listing->addr += 16;
	}

	printf("%08x  ", word);

	listing->chars[listing->index++] = word;
}


/* close the listing with the characters of the row being printed
 *
 * listing: the state of the listing
 */

static void mem_print_last(struct mem_listing *listing)
{
	uint32_t pad;

	char string_output[4 * MEM_SHOW_WIDTH + 1];


	hex_to_string_32(listing->chars, string_output, listing->index);

	pad = (MEM_SHOW_WIDTH - listing->index) * 10 + 2;
	printf("%*s%s\n", (int)pad, "", string_output);
}


/* whether a parameter is looked at as an option: a leading dash that is
 * not followed by a digit, so that a negative number stays positional
 *
 * param: the parameter
 * returns true when the parameter may be an option
 */

static bool mem_option_candidate(const char *param)
{
	if (param[0] != '-')
		return false;

	if (param[1] == '\0')
		return true;

	return !isdigit((uint8_t)param[1]);
}


/* find the option a parameter selects by its unambiguous prefix
 *
 * param: the parameter
 * allow_asi: whether the mem family -asi option is registered
 * desc: the matched option, set on a single match
 * returns 0 on a single match, -1 when no option matches, -2 when the
 *         prefix is ambiguous
 */

static int mem_option_match(const char *param, bool allow_asi, const struct mem_option_desc **desc)
{
	int matches;

	size_t i;
	size_t count;
	size_t length;

	const struct mem_option_desc *match;
	const struct mem_option_desc *table;


	if (allow_asi) {
		table = mem_options;
		count = sizeof(mem_options) / sizeof(mem_options[0]);
	} else {
		table = vmem_options;
		count = sizeof(vmem_options) / sizeof(vmem_options[0]);
	}

	length = strlen(param);

	match = NULL;
	matches = 0;

	for (i = 0; i < count; i++) {
		if (strncmp(table[i].name, param, length) != 0)
			continue;

		match = &table[i];
		matches++;
	}

	if (matches > 1)
		return -2;

	if (matches == 0)
		return -1;

	(*desc) = match;

	return 0;
}


/* parse the value of an option or of a positional as an integer the
 * argument parser accepts
 *
 * param: the parameter
 * value: the parsed value
 * returns 0 on success, -1 after the printed error
 */

static int mem_parse_value(const char *param, uint64_t *value)
{
	int result;


	result = parse_integer(param, value);
	if (result == -2) {
		printf("  integer value too large to represent\n");

		return -1;
	}

	if (result != 0) {
		printf("  expected integer but got \"%s\"\n", param);

		return -1;
	}

	return 0;
}


/* recognize the trailing cpu selector of the mem family; the index is
 * not range-checked, the caller compares it against the detected CPUs
 *
 * param: the parameter
 * index: the selected processor, set when the parameter is a
 *        selector
 * returns true when the parameter is a cpu selector
 */

static bool mem_cpu_selector(const char *param, int32_t *index)
{
	long value;

	char *end;


	if (strncmp(param, "cpu", 3) != 0)
		return false;

	value = strtol(param + 3, &end, 10);

	if (end == param + 3 || (*end) != '\0')
		return false;

	(*index) = (int32_t)(uint32_t)value;

	return (*index) < 0x41;
}


/* print the usage line of a mem family command
 *
 * command: the command name
 */

static void mem_usage(const char *command)
{
	printf("  wrong # args: should be \"%s  ?options? addr ?len? ?cpu#?\"\n", command);
}


static void mem(uint32_t start_addr, uint32_t length, const struct mem_options *options, uint32_t cpu)
{
	uint32_t done;
	uint32_t words;
	uint32_t block_words;
	uint32_t since_delay;

	struct mem_listing listing;


	/* read length is in bytes */
	words = (length + 3) / 4;

	start_addr &= ~0x3UL;

	listing.addr  = start_addr;
	listing.index = 0;

	/* without a block size the whole range is read in one go */
	if (options->bsize == 0) {
		size_t i;

		uint32_t arr[words];


		/* use incremental reads */
		if (options->asi < 0)
			ioread32_progress(start_addr, arr, (uint16_t)words, words > 256);
		else
			mem_read_words_cpu(start_addr, arr, words, options->asi, cpu);

		for (i = 0; i < words; i++)
			mem_print_word(&listing, arr[i]);

		mem_print_last(&listing);

		return;
	}

	block_words = options->bsize / 4;
	/* a block never reads more than one block of the debug link */
	if (block_words > MEM_BLOCK_SIZE / sizeof(uint32_t))
		block_words = MEM_BLOCK_SIZE / sizeof(uint32_t);

	since_delay = 0;

	for (done = 0; done < words; ) {
		uint32_t count;

		size_t i;

		uint32_t arr[MEM_BLOCK_SIZE / sizeof(uint32_t)];


		count = words - done;
		if (count > block_words)
			count = block_words;

		/* a block is read and printed before the next one is read */
		mem_read_words_cpu(start_addr + 4 * done, arr, count, options->asi, cpu);

		for (i = 0; i < count; i++)
			mem_print_word(&listing, arr[i]);

		done += count;
		since_delay += 4 * count;
		mem_delay(options, &since_delay);
	}

	mem_print_last(&listing);
}


void hex_to_string_8(const uint8_t * const data, char *output, size_t size)
{
	char value;

	size_t i;


	for (i = 0; i < size; i++) {
		value = (char)data[i];
		if (value >= 32 && value <= 126)
			output[i] = value;
		else
			output[i] = '.';
	}

	output[i] = '\0';
}


void hex_to_string_16(const uint16_t * const data, char *output, size_t size)
{
	size_t i;
	size_t j;

	char value[2];


	for (i = 0; i < size; i++) {
		value[0] = (char)((data[i] >> 8) & 0xFF);
		value[1] = (char)(data[i] & 0xFF);

		for (j = 0; j < 2; j++) {
			if (value[j] >= 32 && value[j] <= 126)
				output[i * 2 + j] = value[j];
			else
				output[i * 2 + j] = '.';
		}
	}

	output[i * 2] = '\0';
}


void hex_to_string_32(const uint32_t * const data, char *output, size_t size)
{
	size_t i;
	size_t j;

	char value[4];


	for (i = 0; i < size; i++) {
		value[0] = (char)((data[i] >> 24) & 0xFF);
		value[1] = (char)((data[i] >> 16) & 0xFF);
		value[2] = (char)((data[i] >> 8) & 0xFF);
		value[3] = (char)(data[i] & 0xFF);

		for (j = 0; j < 4; j++) {
			if (value[j] >= 32 && value[j] <= 126)
				output[i * 4 + j] = value[j];
			else
				output[i * 4 + j] = '.';
		}
	}

	output[i * 4] = '\0';
}


/* take the options off the parameter list: the read is split in blocks of
 * -bsize bytes, -delay waits between the listing rows and -asi selects an
 * alternate space through the DSU
 *
 * @param command the command name, used in the error messages
 * @param params the parameter list
 * @param count the number of parameters, updated in place
 * @param step the element size of the command in bytes
 * @param allow_asi whether the -asi option is registered
 * @param options the parsed options
 * @return 0 when the options were taken, -1 when one was malformed
 */

int mem_parse_options(const char *command, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		      int *count, uint32_t step, bool allow_asi, struct mem_options *options)
{
	int i;
	int out;

	uint32_t v32;

	uint64_t value;

	bool end;
	bool last_positional;

	const char *scope;

	const struct mem_option_desc *desc;


	options->bsize   = 0;
	options->delay   = 0;
	options->asi     = -1;
	options->virtual = false;

	if (allow_asi)
		scope = MEM_OPTION_SCOPE;
	else
		scope = VMEM_OPTION_SCOPE;

	last_positional = false;
	end = false;
	out = 0;

	for (i = 0; i < (*count); i++) {
		if (!end && mem_option_candidate(params[i])) {
			switch (mem_option_match(params[i], allow_asi, &desc)) {
			case -2:
				printf("  ambiguous %s option \"%s\": must be "
				       "%s\n", command, params[i], scope);

				return -1;
			case -1:
				printf("  bad %s option \"%s\": must be %s\n",
				       command, params[i], scope);

				return -1;
			}

			if (!desc->scope) {
				printf("  bad %s option \"%s\": must be %s\n",
				       command, params[i], scope);

				return -1;
			}

			if (strcmp(desc->name, "--") == 0) {
				end = true;
				last_positional = false;

				continue;
			}

			if (!desc->value) {
				last_positional = false;

				continue;
			}

			if (i + 1 >= (*count)) {
				/* a value that is missing after a positional
				 * reports that positional as the
				 * bad option
				 */
				if (last_positional) {
					printf("  bad %s option \"%s\": must "
					       "be %s\n", command,
					       params[i - 1], scope);
				} else {
					printf("  Bad argument \"%s\" : "
					       "Argument is not a valid "
					       "integer\n", params[i]);
				}

				return -1;
			}

			if (mem_parse_value(params[i + 1], &value) < 0)
				return -1;

			v32 = (uint32_t)value;

			if (strcmp(desc->name, "-bsize") == 0) {
				options->bsize = v32;
			} else if (strcmp(desc->name, "-delay") == 0) {
				options->delay = (int32_t)v32;
			} else if (v32 > 0xff) {
				printf("  Bad argument \"%s\" : Argument value "
				       "out of range\n", params[i]);

				return -1;
			} else {
				options->asi = (int32_t)v32;
			}

			i++;
			last_positional = false;

			continue;
		}

		if (out != i)
			strcpy(params[out], params[i]);

		last_positional = true;
		out++;
	}

	(*count) = out;

	/* the delay works on the element size unless a block was given */
	if (options->delay != 0 && options->bsize == 0)
		options->bsize = step;

	if (options->bsize > MEM_BLOCK_SIZE)
		options->bsize = MEM_BLOCK_SIZE;

	if (options->bsize != 0)
		options->bsize = (options->bsize + step - 1) / step * step;

	return 0;
}


/**
 * @brief read a range of words through the DSU ASI window of a processor
 *
 * the ASI window address is the diagnostic access offset of the given
 * processor plus the low 20 address bits
 *
 * @param addr the address to read
 * @param data the destination buffer
 * @param words the number of words to read
 * @param asi the alternate space identifier, negative for normal memory
 * @param cpu the processor whose diagnostic access window is used
 */

void mem_read_words_cpu(uint32_t addr, uint32_t *data, uint32_t words, int32_t asi, uint32_t cpu)
{
	uint32_t base;
	uint32_t chunk;
	uint32_t offset;


	base = 0;

	if (asi >= 0)
		base = (uint32_t)DSU_BASE(cpu) + DSU_ASI_ACCESS;

	while (words) {
		chunk = words;
		if (chunk > 0xffff)
			chunk = 0xffff;

		if (asi < 0) {
			ioread32_buffer(addr, data, (uint16_t)chunk);
		} else {
			offset = addr & 0xFFFFF;

			if (chunk > (0x100000 - offset) / 4)
				chunk = (0x100000 - offset) / 4;

			ioread32_buffer(base + offset, data, (uint16_t)chunk);
		}

		addr  += 4 * chunk;
		data  += chunk;
		words -= chunk;
	}
}


/**
 * @brief read a range of words through the DSU ASI window of the active
 *        processor
 *
 * @param addr the address to read
 * @param data the destination buffer
 * @param words the number of words to read
 * @param asi the alternate space identifier, negative for normal memory
 */

void mem_read_words(uint32_t addr, uint32_t *data, uint32_t words, int32_t asi)
{
	mem_read_words_cpu(addr, data, words, asi, target_get_active_cpu());
}


/**
 * @brief write a range of words to memory or through the DSU ASI window
 *        of a processor
 *
 * the ASI window address is the diagnostic access offset of the given
 * processor plus the low 20 address bits
 *
 * @param addr the address to write
 * @param data the source buffer
 * @param words the number of words to write
 * @param asi the alternate space identifier, negative for normal memory
 * @param cpu the processor whose diagnostic access window is used
 */

void mem_write_words_cpu(uint32_t addr, const uint32_t *data, uint32_t words, int32_t asi, uint32_t cpu)
{
	uint32_t base;
	uint32_t chunk;
	uint32_t offset;


	base = 0;

	if (asi >= 0)
		base = (uint32_t)DSU_BASE(cpu) + DSU_ASI_ACCESS;

	while (words) {
		chunk = words;
		if (chunk > 0xffff)
			chunk = 0xffff;

		if (asi < 0) {
			iowrite32_buffer(addr, (uint32_t *)data, (uint16_t)chunk);
		} else {
			offset = addr & 0xFFFFF;

			if (chunk > (0x100000 - offset) / 4)
				chunk = (0x100000 - offset) / 4;

			iowrite32_buffer(base + offset, (uint32_t *)data, (uint16_t)chunk);
		}

		addr  += 4 * chunk;
		data  += chunk;
		words -= chunk;
	}
}


/**
 * @brief write a range of words through the DSU ASI window of the active
 *        processor
 *
 * @param addr the address to write
 * @param data the source buffer
 * @param words the number of words to write
 * @param asi the alternate space identifier, negative for normal memory
 */

void mem_write_words(uint32_t addr, const uint32_t *data, uint32_t words, int32_t asi)
{
	mem_write_words_cpu(addr, data, words, asi, target_get_active_cpu());
}


/**
 * @brief wait between the listing rows of a mem family command
 *
 * @param options the parsed options
 * @param bytes the bytes collected since the last wait, updated in place
 */

void mem_delay(const struct mem_options *options, uint32_t *bytes)
{
	if (options->delay <= 0)
		return;

	if ((*bytes) < MEM_ROW_BYTES)
		return;

	usleep((useconds_t)options->delay * 1000);
	(*bytes) = 0;
}


/* the address, the read length and the optional processor of a mem family
 * command: the length is in bytes and 64 bytes when it was left out, a
 * trailing cpu selector is peeled off the parameters
 *
 * @param command the command name, used in the error messages
 * @param params the command parameters
 * @param param_count the number of parameters
 * @param addr the address to read, taken from the first parameter
 * @param length the read length in bytes, the second parameter when it
 * was given and 64 bytes otherwise
 * @param cpu_given set when a cpu selector was peeled off
 * @param cpu the selected processor, the active one when no selector was
 * given
 *
 * @return 0 when the parameters were parsed, -1 otherwise
 */

int mem_read_params(const char *command, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int param_count, uint32_t *addr, uint32_t *length,
		    bool *cpu_given, uint32_t *cpu)
{
	int32_t index;

	uint64_t value;


	(*cpu_given) = false;
	(*cpu) = target_get_active_cpu();

	/* a trailing cpu selector leaves the positional list */
	if (param_count > 0) {
		if (mem_cpu_selector(params[param_count - 1], &index)) {
			(*cpu_given) = true;
			(*cpu) = (uint32_t)index;
			param_count--;
		}
	}

	if (param_count < 1) {
		mem_usage(command);

		return -1;
	}

	if (parse_address(params[0], addr) != 0)
		return -1;

	if (param_count >= 2) {
		if (mem_parse_value(params[1], &value) < 0)
			return -1;

		(*length) = (uint32_t)value;
	} else {
		(*length) = MEM_DEFAULT_LENGTH;
	}

	if (param_count > 2) {
		mem_usage(command);

		return -1;
	}

	return 0;
}


void cli_mem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t cpu;
	uint32_t addr;
	uint32_t length;

	bool cpu_given;

	struct mem_options options;


	result = mem_parse_options(command, params, &param_count, 4, true, &options);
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

	mem(addr, length, &options, cpu);
}
