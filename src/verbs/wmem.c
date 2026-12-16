/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/wmem.c
 *
 * @brief wmem command
 *
 * The 'wmem' verb of the console command line interface: write 32-bit
 * words to device memory. The 'wmemh' (verbs/wmemh.c) and 'wmemb'
 * (verbs/wmemb.c) commands write 16-bit half-words and 8-bit bytes and
 * share the parameter parsing and the block writers of this file.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cli.h>
#include <leon_dsu.h>
#include <mmu_walk.h>
#include <target.h>


/* one option of a write family command: the matching is done against
 * the whole list so that a prefix is ambiguous; the -asi option is absent
 * from the virtual write family
 */

struct wmem_option_desc {
	const char *name;
	bool value;
};

static const struct wmem_option_desc wmem_options[] = {
	{"--",     false},
	{"-asi",   true},
	{"-bsize", true},
	{"-delay", true},
	{"-wprot", false},
};

static const struct wmem_option_desc vwmem_options[] = {
	{"--",     false},
	{"-bsize", true},
	{"-delay", true},
	{"-wprot", false},
};

#define WMEM_OPTION_SCOPE	"--, -asi, -bsize, -delay, or -wprot"

#define VWMEM_OPTION_SCOPE	"--, -bsize, -delay, or -wprot"


/* map the next part of an address range that a write family command
 * transfers; a physical address is used as it is, a virtual address is
 * translated page by page so that the transfer never crosses a page
 *
 * addr: the address to map, advanced by the caller
 * words: the words left to transfer, limited to the page
 * start: the address the command was given
 * options: the parsed options
 * pa: the mapped physical address
 *
 * returns true when the range was mapped, false after the printed reason
 */

static bool wmem_map(uint32_t *addr, uint32_t *words, uint32_t start,
		     const struct mem_options *options, uint32_t *pa)
{
	uint32_t room;


	if (!options->virtual) {
		(*pa) = (*addr);

		return true;
	}

	room = mmu_require_write_translation(options->cpu, start, (*addr), pa);
	if (room == 0)
		return false;

	if ((*words) > room / 4)
		(*words) = room / 4;

	if ((*words) == 0)
		(*words) = 1;

	return true;
}


/* read words of a write family command, translating a virtual range page
 * by page
 *
 * addr: the address to read
 * data: the destination buffer
 * words: the number of words to read
 * options: the parsed options
 * start: the address the command was given
 *
 * returns true when the range was read, false after the printed reason
 */

static bool wmem_read_range(uint32_t addr, uint32_t *data, uint32_t words,
			    const struct mem_options *options, uint32_t start)
{
	uint32_t n;
	uint32_t pa;


	while (words) {
		n = words;

		if (!wmem_map(&addr, &n, start, options, &pa))
			return false;

		mem_read_words_cpu(pa, data, n, options->asi, options->cpu);

		addr  += 4 * n;
		data  += n;
		words -= n;
	}

	return true;
}


/* write words of a write family command, translating a virtual range page
 * by page
 *
 * addr: the address to write
 * data: the source buffer
 * words: the number of words to write
 * options: the parsed options
 * start: the address the command was given
 *
 * returns true when the range was written, false after the printed reason
 */

static bool wmem_write_range(uint32_t addr, const uint32_t *data,
			     uint32_t words,
			     const struct mem_options *options, uint32_t start)
{
	uint32_t n;
	uint32_t pa;


	while (words) {
		n = words;

		if (!wmem_map(&addr, &n, start, options, &pa))
			return false;

		mem_write_words_cpu(pa, data, n, options->asi, options->cpu);

		addr  += 4 * n;
		data  += n;
		words -= n;
	}

	return true;
}


/* whether a parameter is looked at as an option: a leading dash that is
 * not followed by a digit, so that a negative value stays positional
 *
 * param: the parameter
 * returns true when the parameter may be an option
 */

static bool wmem_option_candidate(const char *param)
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
 * allow_asi: whether the command offers the -asi option
 * desc: the matched option, set on a single match
 * returns 0 on a single match, -1 when no option matches, -2 when the
 *         prefix is ambiguous
 */

static int wmem_option_match(const char *param, bool allow_asi, const struct wmem_option_desc **desc)
{
	int matches;

	size_t i;
	size_t count;
	size_t length;

	const struct wmem_option_desc *match;
	const struct wmem_option_desc *table;


	if (allow_asi)
		table = wmem_options;
	else
		table = vwmem_options;

	if (allow_asi)
		count = sizeof(wmem_options) / sizeof(wmem_options[0]);
	else
		count = sizeof(vwmem_options) / sizeof(vwmem_options[0]);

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


/* parse the value of an option as an integer the argument parser
 * accepts
 *
 * text: the value
 * value: the parsed value
 * returns 0 on success, -1 after the printed error
 */

static int wmem_option_value(const char *text, uint64_t *value)
{
	int result;


	result = parse_integer(text, value);
	if (result == -2) {
		printf("  integer value too large to represent\n");

		return -1;
	}

	if (result != 0) {
		printf("  expected integer but got \"%s\"\n", text);

		return -1;
	}

	return 0;
}


/* the address a wmem family command writes to, a command of the family
 * needs an address and at least one value
 *
 * @param command the command name, used in the error messages
 * @param args the positional arguments of the command
 * @param params the command parameters
 * @param param_count the number of parameters
 * @param exact whether exactly one value may follow the address
 * @param addr the address to write, taken from the first parameter
 *
 * @return 0 when the parameters were parsed, -1 otherwise
 */

int wmem_parse_addr(const char *command, const char *args,
		    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int param_count, bool exact, uint32_t *addr)
{
	if (param_count < 1) {
		printf("  wrong # args: should be \"%s  ?options? %s\"\n", command, args);

		return -1;
	}

	if (parse_address(params[0], addr) != 0)
		return -1;

	if (param_count < 2 || (exact && param_count > 2)) {
		printf("  wrong # args: should be \"%s  ?options? %s\"\n", command, args);

		return -1;
	}

	return 0;
}


/* take the optional trailing CPU selector off a write family command;
 * the selector is checked after the address and the values, so those
 * errors are reported first
 *
 * @param params the command parameters
 * @param param_count the number of parameters, updated in place
 * @param options the parsed options, updated with the selector
 */

void wmem_parse_cpu(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int *param_count, struct mem_options *options)
{
	uint32_t cpu;


	options->cpu       = target_get_active_cpu();
	options->cpu_given = false;

	if ((*param_count) == 0)
		return;

	if (!parse_cpu_selector(params[(*param_count) - 1], &cpu))
		return;

	options->cpu       = cpu;
	options->cpu_given = true;
	(*param_count)--;
}


/* check the CPU selector of a write family command; the selector is
 * resolved by the virtual family and by a physical write through -asi,
 * while a plain physical write ignores it
 *
 * @param options the parsed options
 *
 * @return true when the selected processor exists, false after the
 *         printed reason
 */

bool wmem_check_cpu(const struct mem_options *options)
{
	if (!options->cpu_given)
		return true;

	if (!options->virtual && options->asi < 0)
		return true;

	if (options->cpu < target_get_cpu_count())
		return true;

	printf("  CPU not found!\n");

	return false;
}


/* the values a wmem family command writes, one per consecutive address;
 * each value is parsed as an integer and keeps the low bits that fit the
 * command width, so an oversized or negative value is truncated
 *
 * @param params the command parameters
 * @param param_count the number of parameters
 * @param mask the ones of the command width
 * @param values the values, taken from the parameters after the address
 *
 * @return 0 when the values were parsed, -1 otherwise
 */

int wmem_parse_values(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		      int param_count, uint32_t mask, uint32_t *values)
{
	int result;

	uint64_t value;

	size_t i;


	for (i = 0; i < (size_t)param_count - 1; i++) {
		result = parse_integer(params[i + 1], &value);
		if (result == -2) {
			printf("  integer value too large to represent\n");

			return -1;
		}

		if (result != 0) {
			printf("  expected integer but got \"%s\"\n", params[i + 1]);

			return -1;
		}

		values[i] = (uint32_t)value & mask;
	}

	return 0;
}


/* take the write options off the parameter list: -bsize groups the
 * values in blocks of bytes, -delay waits between the blocks, -wprot is
 * accepted without effect and -asi selects an alternate space through
 * the DSU. The virtual write family takes the same options except -asi.
 *
 * @param params the parameter list
 * @param count the number of parameters, updated in place
 * @param step the element size of the command in bytes
 * @param allow_asi whether the command offers the -asi option
 * @param options the parsed options
 * @param wprot set when -wprot was given
 *
 * @return 0 when the options were taken, -1 when one was malformed
 */

int wmem_parse_options(const char *command,
		       char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		       int *count, uint32_t step, bool allow_asi,
		       struct mem_options *options, bool *wprot)
{
	int i;
	int out;

	uint64_t value;

	bool end;
	bool last_positional;

	const char *scope;

	const struct wmem_option_desc *desc;


	options->bsize     = 0;
	options->delay     = 0;
	options->asi       = -1;
	options->virtual   = false;
	options->cpu_given = false;

	(*wprot) = false;

	if (allow_asi)
		scope = WMEM_OPTION_SCOPE;
	else
		scope = VWMEM_OPTION_SCOPE;

	last_positional = false;
	end = false;
	out = 0;

	for (i = 0; i < (*count); i++) {
		if (!end && wmem_option_candidate(params[i])) {
			switch (wmem_option_match(params[i], allow_asi, &desc)) {
			case -2:
				printf("  ambiguous %s option \"%s\": must be %s\n",
				       command, params[i], scope);

				return -1;
			case -1:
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
				if (strcmp(desc->name, "-wprot") == 0)
					(*wprot) = true;

				last_positional = false;

				continue;
			}

			if (i + 1 >= (*count)) {
				/* a value that is missing after a positional
				 * reports that positional as the
				 * bad option
				 */
				if (last_positional) {
					printf("  bad %s option \"%s\": must be %s\n",
					       command, params[i - 1], scope);
				} else {
					printf("  Bad argument \"%s\" : Argument is not a valid "
					       "integer\n", params[i]);
				}

				return -1;
			}

			if (wmem_option_value(params[i + 1], &value) < 0)
				return -1;

			if (strcmp(desc->name, "-bsize") == 0) {
				options->bsize = (uint32_t)((value + step - 1) / step * step);
			} else if (strcmp(desc->name, "-delay") == 0) {
				options->delay = (int32_t)value;
			} else {
				if (value > 0xff) {
					printf("  Bad argument \"%s\" : "
					       "Argument value out of range\n",
					       params[i]);

					return -1;
				}

				options->asi = (int32_t)value;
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

	return 0;
}


/**
 * @brief write 32-bit words in blocks and wait between the blocks
 *
 * @param addr the address to write
 * @param data the words to write
 * @param count the number of words
 * @param options the block size, delay and alternate space
 */

void wmem_write_words(uint32_t addr, const uint32_t *data, uint32_t count, const struct mem_options *options)
{
	uint32_t i;
	uint32_t n;
	uint32_t block;

	bool written;


	if (options->bsize)
		block = options->bsize / 4;
	else
		block = count;

	for (i = 0; i < count; i += n) {
		n = count - i;
		if (n > block)
			n = block;

		written = wmem_write_range(addr + i * 4, data + i, n, options, addr);
		if (!written)
			return;

		if (options->delay > 0 && i + n < count)
			usleep((useconds_t)options->delay * 1000);
	}
}


/**
 * @brief write 16-bit half-words, merging each group into its words
 *
 * the half-words of a group are merged into the words that cover the
 * group, and those words are written together
 *
 * @param addr the address to write
 * @param data the half-words to write
 * @param count the number of half-words
 * @param options the block size, delay and alternate space
 */

void wmem_write_halves(uint32_t addr, const uint16_t *data, uint32_t count, const struct mem_options *options)
{
	uint32_t i;
	uint32_t j;
	uint32_t n;
	uint32_t last;
	uint32_t block;
	uint32_t first;
	uint32_t words;
	uint32_t half_addr;

	uint32_t buf[MAX_PARAMETERS];


	if (options->bsize)
		block = options->bsize / 2;
	else
		block = 1;

	for (i = 0; i < count; i += n) {
		n = count - i;
		if (n > block)
			n = block;

		first = (addr + 2 * i) & ~0x3UL;
		last = (addr + 2 * (i + n - 1)) & ~0x3UL;
		words = (last - first) / 4 + 1;

		if (!wmem_read_range(first, buf, words, options, addr))
			return;

		for (j = 0; j < n; j++) {
			half_addr = addr + 2 * (i + j);
			if (half_addr & 0x2) {
				buf[(half_addr - first) / 4] =
					(buf[(half_addr - first) / 4] &
					 0xFFFF0000UL) | data[i + j];
			} else {
				buf[(half_addr - first) / 4] =
					(buf[(half_addr - first) / 4] &
					 0x0000FFFFUL) |
					((uint32_t)data[i + j] << 16);
			}
		}

		if (!wmem_write_range(first, buf, words, options, addr))
			return;

		if (options->delay > 0 && i + n < count)
			usleep((useconds_t)options->delay * 1000);
	}
}


/**
 * @brief write 8-bit bytes, merging each group into its words
 *
 * the bytes of a group are merged into the words that cover the group,
 * and those words are written together
 *
 * @param addr the address to write
 * @param data the bytes to write
 * @param count the number of bytes
 * @param options the block size, delay and alternate space
 */

void wmem_write_bytes(uint32_t addr, const uint8_t *data, uint32_t count, const struct mem_options *options)
{
	uint32_t i;
	uint32_t j;
	uint32_t n;
	uint32_t lane;
	uint32_t last;
	uint32_t block;
	uint32_t first;
	uint32_t words;
	uint32_t byte_addr;

	uint32_t buf[MAX_PARAMETERS];


	if (options->bsize)
		block = options->bsize;
	else
		block = 1;

	for (i = 0; i < count; i += n) {
		n = count - i;
		if (n > block)
			n = block;

		first = (addr + i) & ~0x3UL;
		last = (addr + i + n - 1) & ~0x3UL;
		words = (last - first) / 4 + 1;

		if (!wmem_read_range(first, buf, words, options, addr))
			return;

		for (j = 0; j < n; j++) {
			byte_addr = addr + i + j;
			lane = 3 - (byte_addr & 0x3);

			buf[(byte_addr - first) / 4] =
				(buf[(byte_addr - first) / 4] &
				 ~(0xFFUL << (8 * lane))) |
				((uint32_t)data[i + j] << (8 * lane));
		}

		if (!wmem_write_range(first, buf, words, options, addr))
			return;

		if (options->delay > 0 && i + n < count)
			usleep((useconds_t)options->delay * 1000);
	}
}


/**
 * @brief write a NUL-terminated string as one block
 *
 * the string bytes are merged into the words that hold them; only the
 * partial words at the two ends of the string are read back, the fully
 * covered words in between are written without a read
 *
 * @param addr the address to write
 * @param str the string to write
 * @param options the alternate space, the block options have no effect
 */

void wmem_write_string(uint32_t addr, const char *str, const struct mem_options *options)
{
	uint32_t i;
	uint32_t end;
	uint32_t idx;
	uint32_t len;
	uint32_t byte;
	uint32_t lane;
	uint32_t last;
	uint32_t first;
	uint32_t nwords;

	bool read;

	uint32_t words[MAX_PARAM_LENGTH / 4 + 2];


	len = (uint32_t)strlen(str) + 1;
	first = addr & ~0x3UL;
	end = addr + len - 1;
	last = end & ~0x3UL;
	nwords = (last - first) / 4 + 1;

	memset(words, 0, nwords * sizeof(words[0]));

	if (first == last) {
		if ((addr & 0x3) != 0 || (end & 0x3) != 0x3) {
			if (!wmem_read_range(first, words, 1, options, addr))
				return;
		}
	} else {
		if ((addr & 0x3) != 0) {
			if (!wmem_read_range(first, words, 1, options, addr))
				return;
		}

		if ((end & 0x3) != 0x3) {
			read = wmem_read_range(last, &words[nwords - 1], 1, options, addr);
			if (!read)
				return;
		}
	}

	for (i = 0; i < len; i++) {
		byte = addr + i;
		idx = (byte - first) / 4;
		lane = 3 - (byte & 0x3);

		words[idx] = (words[idx] & ~(0xFFU << (8 * lane))) |
			     ((uint32_t)(uint8_t)str[i] << (8 * lane));
	}

	wmem_write_range(first, words, nwords, options, addr);
}


void cli_wmem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t addr;

	bool wprot;

	struct mem_options options;

	uint32_t data[MAX_PARAMETERS - 1];


	result = wmem_parse_options(command, params, &param_count, 4, true, &options, &wprot);
	if (result != 0)
		return;

	wmem_parse_cpu(params, &param_count, &options);

	result = wmem_parse_addr(command, "addr data... ?cpu#?", params, param_count, false, &addr);
	if (result != 0)
		return;

	if (wmem_parse_values(params, param_count, UINT32_MAX, data) != 0)
		return;

	if (!wmem_check_cpu(&options))
		return;

	if (options.asi >= 0)
		dsu_set_asi_reg(options.cpu, (uint32_t)options.asi);

	wmem_write_words(addr, data, (uint32_t)(param_count - 1), &options);
}
