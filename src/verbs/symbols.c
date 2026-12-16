/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/symbols.c
 *
 * @brief symbols command
 *
 * The 'symbols' verb of the console command line interface: load, clear
 * and look up the symbols of an object file. The symbol table is read
 * from the ELF32 file with the field readers shared by the load and the
 * verify command and nothing is written to the target. Every
 * symbol-table entry is kept, and loading another file adds to the loaded
 * set. A load reports 'Loaded N symbols', a lookup prints the address of
 * a name or the name of an address and reports 'Didn't find any symbol'
 * when nothing matches, 'clear' prints the confirmation and 'list'
 * returns without printing a symbol list.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include <cli.h>
#include <elf32.h>


#define SHT_SYMTAB 2

#define STT_OBJECT 1

#define STT_FUNC 2

#define STT_SECTION 3

#define ELFCLASS64 2

#define ELF32_SH_LINK 24

#define ELF32_SYM_SIZE 16

#define ELF32_ST_NAME 0

#define ELF32_ST_VALUE 4

#define ELF32_ST_SIZE 8

#define ELF32_ST_INFO 12

#define ELF32_ST_SHN 14

#define SYMBOL_NAME_LENGTH 64

#define SYMBOL_TABLE_ENTRIES 64

enum symbols_status {
	SYMBOLS_OK,
	SYMBOLS_PARSE_ERROR,
	SYMBOLS_FORMAT_ERROR,
	SYMBOLS_ARCH_ERROR,
};

struct symbol {
	uint32_t address;
	uint32_t size;
	uint8_t type;
	char name[SYMBOL_NAME_LENGTH];
};

static struct symbol *symbol_table;
static size_t symbol_count;
static size_t symbol_capacity;


static void symbols_reset(void)
{
	free(symbol_table);

	symbol_table    = NULL;
	symbol_count    = 0;
	symbol_capacity = 0;
}


static void symbols_append(uint32_t address, uint32_t size, uint8_t type, const char *name)
{
	size_t capacity;

	struct symbol *table;


	if (symbol_count == symbol_capacity) {
		if (symbol_capacity == 0)
			capacity = SYMBOL_TABLE_ENTRIES;
		else
			capacity = symbol_capacity * 2;

		table = realloc(symbol_table, capacity * sizeof(struct symbol));
		if (table == NULL)
			return;

		symbol_table    = table;
		symbol_capacity = capacity;
	}

	symbol_table[symbol_count].address = address;
	symbol_table[symbol_count].size    = size;
	symbol_table[symbol_count].type    = type;
	snprintf(symbol_table[symbol_count].name, SYMBOL_NAME_LENGTH, "%s", name);
	symbol_count++;
}


static bool symbols_section_read(FILE *fp, uint32_t shoff, uint32_t index, uint8_t *shdr)
{
	long offset;


	offset = (long)shoff + (long)index * ELF32_SHDR_SIZE;

	if (fseek(fp, offset, SEEK_SET) != 0)
		return false;

	if (fread(shdr, 1, ELF32_SHDR_SIZE, fp) != ELF32_SHDR_SIZE)
		return false;

	return true;
}


static enum symbols_status symbols_read_table(FILE *fp, uint32_t symoff, uint32_t symsize,
					      uint32_t stroff, uint32_t strsize,
					      int big_endian)
{
	long offset;

	uint32_t i;
	uint32_t size;
	uint32_t type;
	uint32_t address;
	uint32_t entries;
	uint32_t name_off;

	size_t start;

	char name[SYMBOL_NAME_LENGTH];

	uint8_t entry[ELF32_SYM_SIZE];


	start = symbol_count;
	entries = symsize / ELF32_SYM_SIZE;

	for (i = 0; i < entries; i++) {
		offset = (long)symoff + (long)i * ELF32_SYM_SIZE;

		if (fseek(fp, offset, SEEK_SET) != 0)
			goto parse_error;

		if (fread(entry, 1, ELF32_SYM_SIZE, fp) != ELF32_SYM_SIZE)
			goto parse_error;

		name_off = elf32_get_u32(entry + ELF32_ST_NAME, big_endian);
		name[0] = '\0';

		if (name_off < strsize)
			elf32_section_name(fp, stroff, name_off, name, sizeof(name));

		address = elf32_get_u32(entry + ELF32_ST_VALUE, big_endian);
		size    = elf32_get_u32(entry + ELF32_ST_SIZE, big_endian);
		type    = entry[ELF32_ST_INFO] & 0xf;
		symbols_append(address, size, type, name);
	}

	return SYMBOLS_OK;

parse_error:
	symbol_count = start;

	return SYMBOLS_PARSE_ERROR;
}


static enum symbols_status symbols_read_elf(FILE *fp, int64_t file_size)
{
	int found;

	uint32_t i;
	uint32_t link;
	uint32_t type;
	uint32_t shnum;
	uint32_t shoff;
	uint32_t stroff;
	uint32_t symoff;
	uint32_t machine;
	uint32_t strsize;
	uint32_t symsize;
	uint32_t shentsize;
	uint32_t big_endian;

	uint8_t hdr[ELF32_EHDR_SIZE];
	uint8_t shdr[ELF32_SHDR_SIZE];


	if (fread(hdr, 1, 4, fp) != 4)
		return SYMBOLS_PARSE_ERROR;

	if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F')
		return SYMBOLS_FORMAT_ERROR;

	if (fread(hdr + 4, 1, ELF32_EHDR_SIZE - 4, fp) != ELF32_EHDR_SIZE - 4)
		return SYMBOLS_PARSE_ERROR;

	if (hdr[EI_CLASS] != ELFCLASS32) {
		if (hdr[EI_CLASS] == ELFCLASS64)
			return SYMBOLS_ARCH_ERROR;
		else
			return SYMBOLS_FORMAT_ERROR;
	}

	if (hdr[EI_DATA] != ELFDATA2MSB && hdr[EI_DATA] != ELFDATA2LSB)
		return SYMBOLS_FORMAT_ERROR;

	big_endian = hdr[EI_DATA] == ELFDATA2MSB;
	if (!big_endian)
		return SYMBOLS_ARCH_ERROR;

	machine = elf32_get_u16(hdr + ELF32_E_MACHINE, big_endian);
	if (machine != EM_SPARC && machine != EM_SPARC32PLUS)
		return SYMBOLS_ARCH_ERROR;

	shoff     = elf32_get_u32(hdr + ELF32_E_SHOFF, big_endian);
	shnum     = elf32_get_u16(hdr + ELF32_E_SHNUM, big_endian);
	shentsize = elf32_get_u16(hdr + ELF32_E_SHENTSIZE, big_endian);

	if (shoff == 0 || shnum == 0)
		return SYMBOLS_OK;

	if (shentsize != ELF32_SHDR_SIZE)
		return SYMBOLS_PARSE_ERROR;

	found = 0;

	for (i = 0; i < shnum; i++) {
		if (!symbols_section_read(fp, shoff, i, shdr))
			return SYMBOLS_PARSE_ERROR;

		type = elf32_get_u32(shdr + ELF32_SH_TYPE, big_endian);
		if (type != SHT_SYMTAB)
			continue;

		symoff  = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);
		symsize = elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);
		link    = elf32_get_u32(shdr + ELF32_SH_LINK, big_endian);

		found = 1;
		break;
	}

	if (!found || symsize == 0)
		return SYMBOLS_OK;

	if (link >= shnum)
		return SYMBOLS_PARSE_ERROR;

	if (!symbols_section_read(fp, shoff, link, shdr))
		return SYMBOLS_PARSE_ERROR;

	stroff  = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);
	strsize = elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);

	if (strsize != 0 && (stroff >= file_size || strsize > file_size - stroff))
		return SYMBOLS_PARSE_ERROR;

	return symbols_read_table(fp, symoff, symsize, stroff, strsize, big_endian);
}


static void symbols_load_file(const char *path)
{
	int64_t file_size;

	size_t start;
	size_t loaded;

	enum symbols_status status;

	FILE *fp;


	fp = open_upload_file(path, &file_size);
	if (fp == NULL) {
		printf("  Bad argument \"%s\" : File not found\n", path);

		return;
	}

	start = symbol_count;
	status = symbols_read_elf(fp, file_size);
	fclose(fp);

	switch (status) {
	case SYMBOLS_OK:
		loaded = symbol_count - start;
		printf("  Loaded %u symbols\n", (uint32_t)loaded);
		break;
	case SYMBOLS_PARSE_ERROR:
		printf("  Failed to load symbols: Error parsing the file\n");
		break;
	case SYMBOLS_FORMAT_ERROR:
		printf("  Failed to load symbols: Incorrect format\n");
		break;
	case SYMBOLS_ARCH_ERROR:
		printf("  Failed to load symbols: Unsupported architecture\n");
		break;
	}
}


static bool symbols_cpu_token(const char *param)
{
	const char *cursor;


	if (strncmp(param, "cpu", 3) != 0)
		return false;

	cursor = param + 3;
	if ((*cursor) == '-')
		cursor++;

	if ((*cursor) < '0' || (*cursor) > '9')
		return false;

	while ((*cursor) >= '0' && (*cursor) <= '9')
		cursor++;

	return (*cursor) == '\0';
}


static const struct symbol *symbols_find_address(uint32_t address)
{
	size_t i;


	for (i = 0; i < symbol_count; i++) {
		if (symbol_table[i].size == 0)
			continue;

		if (address < symbol_table[i].address)
			continue;

		if (address - symbol_table[i].address >= symbol_table[i].size)
			continue;

		return &symbol_table[i];
	}

	for (i = 0; i < symbol_count; i++) {
		if (symbol_table[i].size != 0)
			continue;

		if (symbol_table[i].address != address)
			continue;

		if (symbol_table[i].type == STT_SECTION || symbol_table[i].name[0] == '\0')
			return NULL;

		return &symbol_table[i];
	}

	return NULL;
}


static const struct symbol *symbols_find_name(const char *name)
{
	size_t i;


	for (i = 0; i < symbol_count; i++) {
		if (symbol_table[i].type == STT_SECTION)
			continue;

		if (symbol_table[i].name[0] == '\0')
			continue;

		if (strcmp(symbol_table[i].name, name) == 0)
			return &symbol_table[i];
	}

	return NULL;
}


static void symbols_lookup(char *param)
{
	uint32_t address;

	bool numeric;

	const struct symbol *symbol;


	address = parse_parameter(param);
	numeric = errno == 0;
	if (numeric)
		symbol = symbols_find_address(address);
	else
		symbol = symbols_find_name(param);

	if (symbol == NULL) {
		printf("  Didn't find any symbol\n");

		return;
	}

	if (numeric)
		printf("  Found symbol %s\n", symbol->name);
	else
		printf("  Found address 0x%08x\n", symbol->address);
}


/**
 * @brief check whether a symbol table has been loaded
 *
 * @return true when at least one symbol is loaded
 */

bool symbols_loaded(void)
{
	return symbol_count != 0;
}


/**
 * @brief resolve a symbol name to its address
 *
 * @param name the symbol name to look up
 * @param address receives the symbol address when the name is found
 *
 * @return true when the loaded table holds the name, false otherwise
 */

bool symbols_resolve(const char *name, uint32_t *address)
{
	const struct symbol *symbol;


	symbol = symbols_find_name(name);
	if (symbol == NULL)
		return false;

	(*address) = symbol->address;

	return true;
}


/**
 * @brief read the next entry of the loaded symbol table
 *
 * @param cursor the iteration position, zero for the first call, updated in
 * place
 * @param name receives the name of the entry
 * @param address receives the address of the entry
 * @param type receives the ELF symbol type
 *
 * @return true when an entry was read, false at the end of the table
 */

bool symbols_next(size_t *cursor, const char **name, uint32_t *address, uint8_t *type)
{
	if ((*cursor) >= symbol_count)
		return false;

	if (name != NULL)
		(*name) = symbol_table[(*cursor)].name;

	if (address != NULL)
		(*address) = symbol_table[(*cursor)].address;

	if (type != NULL)
		(*type) = symbol_table[(*cursor)].type;

	(*cursor)++;

	return true;
}


/**
 * @brief symbols command
 *
 * @param command the command name, always "symbols"
 * @param param_count the number of parameters
 * @param params the parameter list: the file name and the optional cpu#,
 * or one of the subcommands with its argument
 *
 * The bare command reports the usage message, 'clear' empties the symbol
 * table and prints the confirmation, 'list' returns without output and
 * 'lookup' searches the table for an address or a symbol name.
 * Everything else names a file whose symbol table is read. uviemon keeps
 * one table for the whole target, so the optional cpu# is accepted but
 * changes nothing.
 */

void cli_symbols(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int index;


	(void)command;

	if (param_count < 1) {
		printf("  wrong # args: should be \"symbols  ?options? filename ?cpu#...?\"\n");

		return;
	}

	if (strcmp(params[0], "clear") == 0) {
		for (index = 1; index < param_count; index++) {
			if (symbols_cpu_token(params[index]))
				continue;

			printf("  wrong # args: should be \"symbols clear ?cpu#...?\"\n");

			return;
		}

		symbols_reset();
		printf("  Symbols cleared!\n");
		return;
	}

	if (strcmp(params[0], "list") == 0) {
		for (index = 1; index < param_count; index++) {
			if (symbols_cpu_token(params[index]))
				continue;

			printf("  wrong # args: should be \"symbols list ?options? ?cpu#...?\"\n");

			return;
		}

		return;
	}

	if (strcmp(params[0], "lookup") == 0) {
		if (param_count != 2 && param_count != 3) {
			printf("  wrong # args: should be \"symbols symbol ?cpu#? \"\n");

			return;
		}

		symbols_lookup(params[1]);
		return;
	}

	for (index = 1; index < param_count; index++) {
		if (symbols_cpu_token(params[index]))
			continue;

		printf("  wrong # args: should be \"symbols  ?options? filename ?cpu#...?\"\n");

		return;
	}

	symbols_load_file(params[0]);
}
