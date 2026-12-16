/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/disassemble.c
 *
 * @brief disassemble command
 *
 * The 'disassemble' verb of the console command line interface: it
 * lists target memory as SPARC V8 and LEON-REX instructions using the
 * built-in disassembler. An address and an instruction count are
 * disassembled, or a range with -r; without
 * an address the program counter of the selected core is used. The
 * listing line that holds the program counter carries the core index
 * in front. Every line is padded to the widest instruction seen so
 * far: the pages are 128 instructions long and the padding grows with
 * each page but never shrinks. Options come before the address and --
 * ends them; -p is accepted because every read is physical.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>
#include <disasm.h>
#include <leon_dsu.h>
#include <target.h>


#define DISASSEMBLE_DEFAULT_COUNT	16

#define DISASSEMBLE_PAGE_WORDS		128

#define DISASSEMBLE_BUFFER_SIZE		4096

#define DISASSEMBLE_PC_COUNT		16


enum disassemble_option {
	DISASSEMBLE_OPT_END,
	DISASSEMBLE_OPT_RANGE,
	DISASSEMBLE_OPT_PHYSICAL,
};

static const char * const disassemble_options[] = {
	"--",
	"-r",
	"-p",
};


struct disassemble_row {
	uint32_t	address;
	uint32_t	word;
	uint16_t	h1;
	uint16_t	size;
	char		text[DISASM_STRING_MAX];
};

struct disassemble_page {
	size_t			width;
	uint32_t		size;
	uint32_t		count;
	struct disassemble_row	rows[DISASSEMBLE_PAGE_WORDS];
};


static int disassemble_match_option(const char *arg)
{
	int i;
	int match;
	int matches;

	size_t len;


	match = -1;
	matches = 0;

	len = strlen(arg);

	for (i = 0; i < (int)(sizeof(disassemble_options) /
			      sizeof(disassemble_options[0])); i++) {
		if (strncmp(disassemble_options[i], arg, len) == 0) {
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


static bool disassemble_cpu_selector(const char *token, long *cpu)
{
	char *end;


	if (strncmp(token, "cpu", 3) != 0)
		return false;

	(*cpu) = strtol(token + 3, &end, 10);

	if (end == token + 3 || (*end) != '\0')
		return false;

	return true;
}


static bool disassemble_address(const char *token, uint32_t *address)
{
	uint64_t value;


	if (parse_integer(token, &value) != 0 || value > UINT32_MAX)
		return false;

	(*address) = (uint32_t)value;

	return true;
}


static bool disassemble_length(const char *token, int32_t *length)
{
	if (parse_integer32(token, length) != 0)
		return false;

	return true;
}


static void disassemble_read(uint32_t address, uint8_t *buffer, uint32_t length)
{
	uint32_t byte;
	uint32_t count;
	uint32_t index;
	uint32_t start;
	uint32_t value;
	uint32_t offset;

	uint32_t words[DISASSEMBLE_BUFFER_SIZE / 4 + 1];


	if (length == 0)
		return;

	start = address & 0xfffffffc;
	offset = address - start;
	count = (offset + length + 3) / 4;
	ioread32_buffer(start, words, (uint16_t)count);

	for (byte = 0; byte < length; byte++) {
		index = offset + byte;
		value = words[index >> 2];

		buffer[byte] = (uint8_t)(value >> (24 - 8 * (index & 3)));
	}
}


static int disassemble_decode(uint32_t cursor, const uint8_t *data,
			      uint32_t available, struct disassemble_row *row, uint32_t *next)
{
	int size;

	uint32_t i;
	uint32_t h0;
	uint32_t h1;
	uint32_t h2;
	uint32_t word;
	uint32_t length;


	row->address = cursor & 0xfffffffe;

	h0 = ((uint32_t)data[0] << 8) | data[1];

	if ((cursor & 1) == 0) {
		if (available > 3) {
			word = (h0 << 16) | ((uint32_t)data[2] << 8) | data[3];
			disasm_string(word, cursor, row->text, DISASM_STRING_MAX);
			row->word = word;
			row->h1   = 0;
			row->size = 4;

			(*next) = cursor + 4;

			if ((word & 0xc1e83000) == 0x81e01000 || (word & 0xc1e83000) == 0x80001000)
				(*next) |= 1;

			return 4;
		}

		size = 4;
	} else {
		h1 = 0;
		h2 = 0;

		if (available > 3)
			h1 = ((uint32_t)data[2] << 8) | data[3];

		if (available > 5)
			h2 = ((uint32_t)data[4] << 8) | data[5];

		size = disasm_rex(h0, h1, h2, cursor, row->text, DISASM_STRING_MAX);

		row->word = (h0 << 16) | h1;
		row->h1   = (uint16_t)h2;

		if ((uint32_t)size <= available) {
			row->size = (uint16_t)size;

			if ((h0 & 0xc3ff) == 0x83c7)
				(*next) = (cursor + (uint32_t)size + 2) & 0xfffffffc;
			else
				(*next) = cursor + (uint32_t)size;

			return size;
		}
	}

	if (available > 3)
		row->word = (h0 << 16) | (((uint32_t)data[2] << 8) | data[3]);
	else
		row->word = h0 << 16;

	row->h1   = 0;
	row->size = 0;

	length = (uint32_t)snprintf(row->text, DISASM_STRING_MAX, "incomplete opcode: 0x");

	for (i = 0; i < available && length < DISASM_STRING_MAX - 1; i++) {
		length += (uint32_t)snprintf(row->text + length,
					     DISASM_STRING_MAX - length,
					     "%02x", data[i]);
	}

	return size;
}


static void disassemble_fill(uint32_t *cursor, uint32_t stop, uint32_t count, struct disassemble_page *page)
{
	int size;

	uint32_t need;
	uint32_t next;
	uint32_t length;
	uint32_t consumed;
	uint32_t available;
	uint32_t remaining;
	uint32_t read_start;
	uint32_t read_length;

	uint8_t buffer[DISASSEMBLE_BUFFER_SIZE];


	memset(buffer, 0, sizeof(buffer));
	available = 0;
	page->count = 0;

	while (page->count < count && (*cursor) < stop) {
		remaining = count - page->count;
		read_start = (*cursor) & 0xfffffffe;
		need = DISASSEMBLE_BUFFER_SIZE - available;
		if (remaining * 4 < need)
			need = remaining * 4;

		if ((uint64_t)stop <= (uint64_t)read_start + need)
			need = stop - read_start;

		read_length = (need + 3) & 0xfffffffc;
		disassemble_read(read_start, buffer, read_length);
		available += read_length;

		consumed = 0;

		while (page->count < count && consumed < available) {
			size = disassemble_decode((*cursor),
						  buffer + consumed,
						  available - consumed,
						  &page->rows[page->count],
						  &next);
			if ((uint32_t)size > available - consumed)
				break;

			length = (uint32_t)strlen(page->rows[page->count].text);
			if ((size_t)length > page->width)
				page->width = length;

			if (page->rows[page->count].size > page->size)
				page->size = page->rows[page->count].size;

			page->count++;
			consumed += (uint32_t)size;
			(*cursor) = next;
		}

		if (consumed < available)
			memmove(buffer, buffer + consumed, available - consumed);

		available -= consumed;
	}
}


static void disassemble_print(const struct disassemble_page *page,
			      uint32_t cpu, const uint32_t *pcs, uint32_t cpu_count)
{
	int pad;
	int digits;

	uint32_t c;
	uint32_t i;
	uint32_t match;

	uint64_t value;

	const struct disassemble_row *row;


	for (i = 0; i < page->count; i++) {
		row = &page->rows[i];
		match = cpu_count;

		for (c = 0; c < cpu_count; c++) {
			if (pcs[c] == row->address)
				match = c;
		}

		if (cpu < cpu_count && pcs[cpu] == row->address)
			match = cpu;

		if (match < cpu_count)
			printf("%4u=> ", match);
		else
			printf("       ");

		if (row->size == 0) {
			printf("0x%08x: %s\n", row->address, row->text);
			continue;
		}

		digits = row->size * 2;

		if (row->size == 2)
			value = row->word >> 16;
		else if (row->size == 6)
			value = ((uint64_t)row->word << 16) | row->h1;
		else
			value = row->word;

		pad = (int)(page->size - row->size) * 2;

		printf("0x%08x: %0*llx%*s  %-*s\n", row->address, digits,
		       (unsigned long long)value, pad, "", (int)page->width, row->text);
	}
}


static void disassemble(uint32_t address, uint32_t count, uint32_t stop, uint32_t cpu)
{
	uint32_t i;
	uint32_t cpus;
	uint32_t done;
	uint32_t rows;
	uint32_t cursor;

	struct disassemble_page page;

	uint32_t pcs[DISASSEMBLE_PC_COUNT];


	cursor = address;
	done = 0;

	page.width = 0;
	page.size  = 0;

	while (done < count && cursor < stop) {
		rows = count - done;
		if (rows > DISASSEMBLE_PAGE_WORDS)
			rows = DISASSEMBLE_PAGE_WORDS;

		cpus = target_get_cpu_count();
		if (cpus > DISASSEMBLE_PC_COUNT)
			cpus = DISASSEMBLE_PC_COUNT;

		for (i = 0; i < cpus; i++)
			pcs[i] = dsu_get_reg_pc(i);

		disassemble_fill(&cursor, stop, rows, &page);
		disassemble_print(&page, cpu, pcs, cpus);

		if (page.count == 0)
			break;

		done += page.count;
	}
}


/**
 * @brief disassemble command
 *
 * @param command the command name, always "disassemble"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * The command prints the instructions of a memory range with the
 * built-in disassembler. The options come before the address: -p selects
 * physical addressing, which is the only mode, and -r start stop
 * disassembles the range between the two addresses and ignores the
 * address and length arguments. Otherwise an address and an optional
 * instruction count are given; without an address the program counter
 * of the selected core is used. The listing line at the program counter
 * carries the core index. The last parameter of every form is an
 * optional cpu selector.
 */

void cli_disassemble(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int last;
	int first;
	int match;

	long cpu_index;

	int32_t length;

	uint32_t cpu;
	uint32_t stop;
	uint32_t count;
	uint32_t start;

	bool range;
	bool selected;


	cpu = target_get_active_cpu();

	range = false;
	first = 0;

	while (first < param_count && params[first][0] == '-') {
		match = disassemble_match_option(params[first]);
		if (match == -1) {
			printf("  bad Disassemble options \"%s\": must be --, -r, or -p\n", params[first]);
			return;
		}

		if (match == -2) {
			printf("  ambiguous Disassemble options \"%s\": "
			       "must be --, -r, or -p\n", params[first]);
			return;
		}

		if (match == DISASSEMBLE_OPT_END) {
			first++;
			break;
		}

		if (match == DISASSEMBLE_OPT_PHYSICAL) {
			/* every read is physical, so the option changes
			 * nothing
			 */
			first++;
			continue;
		}

		if (first + 2 >= param_count ||
		    params[first + 1][0] == '-' ||
		    params[first + 2][0] == '-') {
			printf("  wrong # args: should be \"%s -r start stop\"\n", command);
			return;
		}

		if (!disassemble_address(params[first + 1], &start)) {
			printf("  wrong # args: should be \"%s -r start stop\"\n", command);
			return;
		}

		if (!disassemble_address(params[first + 2], &stop)) {
			printf("  wrong # args: should be \"%s -r start stop\"\n", command);
			return;
		}

		range = true;
		first += 3;
	}

	/* the last parameter of every form is an optional cpu selector */
	last = param_count;
	cpu_index = cpu;

	selected = last > first && disassemble_cpu_selector(params[last - 1], &cpu_index);
	if (selected) {
		last--;

		if (cpu_index < 0) {
			printf("  CPU not found!\n");
			return;
		}

		if ((uint64_t)cpu_index >= target_get_cpu_count()) {
			printf("  CPU not found!\n");
			return;
		}
	}

	cpu = (uint32_t)cpu_index;

	if (range) {
		if (stop > start)
			disassemble(start, 0x7fffffff, stop, cpu);
		else
			printf("  wrong # args: should be \"%s -r start stop\"\n", command);

		return;
	}

	if (last - first > 2) {
		printf("  wrong # args: should be \"%s ?address? ?length?\"\n", command);
		return;
	}

	if (last - first == 0) {
		disassemble(dsu_get_reg_pc(cpu), DISASSEMBLE_DEFAULT_COUNT, UINT32_MAX, cpu);
		return;
	}

	if (!disassemble_address(params[first], &start)) {
		printf("  wrong # args: should be \"%s ?address? ?length?\"\n", command);
		return;
	}

	count = DISASSEMBLE_DEFAULT_COUNT;

	if (last - first == 2) {
		if (!disassemble_length(params[first + 1], &length)) {
			printf("  wrong # args: should be \"%s ?address? ?length?\"\n", command);
			return;
		}

		if (length < 0) {
			uint32_t words;


			words = (uint32_t)(-(int64_t)length);
			if (start < words * 4) {
				count = (start >> 2) + 1;
				start = 0;
			} else {
				count = words;
				start = start - (words * 4 - 4);
			}
		} else {
			count = (uint32_t)length;
		}
	}

	disassemble(start, count, UINT32_MAX, cpu);
}
