/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/verify.c
 *
 * @brief verify command
 *
 * The 'verify' verb of the console command line interface: compares a
 * file against the target memory, using the ELF32 helpers of
 * include/elf32.h. An ELF file is compared section-wise at
 * the link addresses of its loadable sections, a binary file (or an ELF
 * file with -binary) is compared as one block at the target address.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <address_map.h>
#include <cli.h>
#include <elf32.h>
#include <target.h>
#include <uviemon_io.h>


#define VERIFY_BLOCK_SIZE 4096

#define VERIFY_DELAY_BLOCK_SIZE 4

/* the options the verify command shares with the load family: -binary
 * forces the raw-binary interpretation, -max stops the comparison after
 * the given number of errors, -delay is a delay between read blocks in
 * milliseconds (a non-zero delay forces 4-byte blocks unless -bsize
 * selects another block size), -bsize is the read block size in bytes
 * and -nmcr keeps the memory controllers as they are
 */

struct verify_options {
	bool binary;
	bool nmcr;
	uint32_t max_errors;
	uint32_t delay;
	uint32_t bsize;
};

/* the state of one verification run: the number of errors found, the
 * limit set by -max and the start of the transfer timer that feeds the
 * closing summary
 */

struct verify_state {
	int64_t errors;
	int64_t limit;
	int64_t total;
	int64_t checked;
	bool aborted;
	struct timespec start;
};

/* the read block size: -bsize selects it, a non-zero -delay falls back
 * to 4-byte blocks when no block size is given, and a block never
 * exceeds the transfer buffer
 *
 * opts holds the verify options; the block size in bytes is returned
 */

static size_t verify_block_size(const struct verify_options *opts)
{
	uint32_t block;


	block = opts->bsize;
	if (block == 0) {
		if (opts->delay != 0)
			block = VERIFY_DELAY_BLOCK_SIZE;
		else
			block = VERIFY_BLOCK_SIZE;
	} else if (block > VERIFY_BLOCK_SIZE) {
		block = VERIFY_BLOCK_SIZE;
	}

	return block;
}


/* the delay between two read blocks, applied after every block when a
 * -delay is given
 *
 * delay is the delay in milliseconds
 */

static void verify_delay(uint32_t delay)
{
	struct timespec req;


	if (delay == 0)
		return;

	req.tv_sec  = delay / 1000;
	req.tv_nsec = (long)(delay % 1000) * 1000000L;

	nanosleep(&req, NULL);
}


static bool verify_value_option(const char *arg)
{
	int result;


	result = strcmp(arg, "-max");
	if (result)
		result = strcmp(arg, "-bsize");

	if (result)
		result = strcmp(arg, "-delay");

	return !result;
}


/* compare one block of a file against the target memory and report every
 * differing word; the run stops as soon as the -max limit is reached
 *
 * addr is the target address of the block, bytes the expected bytes,
 * length the number of expected bytes and state the verification run
 * state
 *
 * returns 1 when the run was aborted at the -max limit, 0 otherwise
 */

static int verify_block(uint32_t addr, const uint8_t *bytes, size_t length, struct verify_state *state)
{
	uint32_t mask;

	size_t i;
	size_t tail;
	size_t dwords;

	uint32_t buffer[VERIFY_BLOCK_SIZE / sizeof(uint32_t)];


	dwords = pack_bytes_to_dwords(bytes, length, buffer);
	ioread32_buffer(addr, buffer, (uint16_t)dwords);

	/* the last word of a block whose length is not a multiple of four
	 * carries only its leading bytes; the bytes beyond the block are
	 * not part of the file and must not be compared, or a shorter file
	 * (as the bdump output or a raw binary) reports an error where the
	 * target merely holds bytes the file does not cover
	 */
	tail = length % sizeof(uint32_t);
	if (tail)
		mask = ~0u << (8 * (sizeof(uint32_t) - tail));
	else
		mask = ~0u;

	for (i = 0; i < dwords; i++) {
		uint32_t read;
		uint32_t expected;


		memcpy(&expected, bytes + i * sizeof(uint32_t), sizeof(expected));
		expected = be32_to_cpu(expected);

		read = buffer[i];

		if (i == dwords - 1)
			read &= mask;

		if (read != expected) {
			printf("  Verify error at address %08x - Read: 0x%08x, Expected: 0x%08x\n",
			       addr + (uint32_t)(i * sizeof(uint32_t)), read, expected);
			state->errors++;
		}

		state->checked += (int64_t)sizeof(uint32_t);

		if (state->limit != 0 && state->errors >= state->limit) {
			state->aborted = true;
			return 1;
		}
	}

	return 0;
}


/* print the closing lines of a verification run: the total size with the
 * transfer rate, the entry point and the result; an aborted run stops
 * after the result, without the size and entry point lines
 *
 * path is the verified file, state the verification run state, entry
 * the entry point of the verified image and summary is 1 to print the
 * size and entry point lines
 */

static void verify_print_summary(const char *path, struct verify_state *state, uint32_t entry, bool summary)
{
	double bits;
	double elapsed;

	struct timespec now;

	char tail[600];
	char rate_str[32];
	char size_str[32];


	if (state->errors == 0) {
		snprintf(tail, sizeof(tail), "  Image of %s verified without errors", path);
	} else {
		snprintf(tail, sizeof(tail), "  Verification of image %s failed, found %lld errors",
			 path, (long long)state->errors);
	}

	if (!summary) {
		printf("%s\n", tail);

		return;
	}

	clock_gettime(CLOCK_MONOTONIC, &now);

	elapsed = (now.tv_sec - state->start.tv_sec);
	elapsed += (now.tv_nsec - state->start.tv_nsec) / 1e9;

	if (elapsed > 0.0)
		bits = (state->total * 8.0) / elapsed;
	else
		bits = 0.0;

	if (state->total < 1024)
		snprintf(size_str, sizeof(size_str), "%lluB", (unsigned long long)state->total);
	else
		snprintf(size_str, sizeof(size_str), "%.2fkB", state->total / 1024.0);

	if (bits < 1000.0)
		snprintf(rate_str, sizeof(rate_str), "%.2fbit/s", bits);
	else if (bits < 1000000.0)
		snprintf(rate_str, sizeof(rate_str), "%.2fkbit/s", bits / 1000.0);
	else
		snprintf(rate_str, sizeof(rate_str), "%.2fMbit/s", bits / 1000000.0);

	printf("  Total size: %s (%s)\n", size_str, rate_str);
	printf("  Entry point 0x%x\n", entry);
	printf("%s\n", tail);
}


/* verify a raw binary file against the target memory: the file is read
 * in blocks from the target address and every differing word is
 * reported
 *
 * fp is the open file, path the file path used in the result line, addr
 * the target address, file_size the size of the file in bytes and opts
 * the command options
 */

static void verify_binary_file(FILE *fp, const char *path, uint32_t addr,
			       int64_t file_size, struct verify_options *opts)
{
	int64_t bytes_read;

	size_t block;
	size_t current_read;

	struct verify_state state;

	uint8_t byte_buffer[VERIFY_BLOCK_SIZE];


	memset(&state, 0, sizeof(state));

	state.limit = opts->max_errors;
	state.total = file_size;

	block = verify_block_size(opts);

	clock_gettime(CLOCK_MONOTONIC, &state.start);

	print_progress_begin();
	print_progress(addr, "Binary data", 0, file_size);
	fflush(stdout);

	bytes_read = 0;

	while (bytes_read < file_size) {
		size_t want;


		want = (size_t)(file_size - bytes_read);
		if (want > block)
			want = block;

		current_read = fread(byte_buffer, sizeof(uint8_t), want, fp);
		if (current_read == 0)
			break;

		if (current_read % sizeof(uint32_t) != 0)
			memset(byte_buffer + current_read, 0, VERIFY_BLOCK_SIZE - current_read);

		bytes_read += (int64_t)current_read;

		if (verify_block(addr, byte_buffer, current_read, &state)) {
			print_progress_end();
			verify_print_summary(path, &state, addr, false);

			return;
		}

		addr += (uint32_t)current_read;

		verify_delay(opts->delay);

		print_progress(addr - (uint32_t)current_read, "Binary data",
				     bytes_read, file_size);
	}

	print_progress_end();

	verify_print_summary(path, &state, addr - (uint32_t)bytes_read, true);
}


/* verify an ELF file section-wise against the target memory: every
 * loadable section (SHF_ALLOC, not SHT_NOBITS) is compared at its link
 * address and non-allocated sections are not compared at all
 *
 * fp is the open ELF file, path the file path used in the result line
 * and opts the command options
 *
 * returns the entry point of the verified image
 */

static uint32_t verify_elf_file(FILE *fp, const char *path, struct verify_options *opts)
{
	int found;

	int64_t file_size;
	int64_t section_read;

	uint32_t i;
	uint32_t addr;
	uint32_t size;
	uint32_t type;
	uint32_t entry;
	uint32_t flags;
	uint32_t shnum;
	uint32_t shoff;
	uint32_t offset;
	uint32_t name_off;
	uint32_t shstrndx;
	uint32_t shentsize;
	uint32_t shstr_off;
	uint32_t big_endian;

	size_t block;
	size_t current_read;

	struct verify_state state;

	char section_name[64];

	uint8_t hdr[ELF32_EHDR_SIZE];
	uint8_t shdr[ELF32_SHDR_SIZE];
	uint8_t byte_buffer[VERIFY_BLOCK_SIZE];


	memset(&state, 0, sizeof(state));

	state.limit = opts->max_errors;

	if (fread(hdr, sizeof(uint8_t), ELF32_EHDR_SIZE, fp) != ELF32_EHDR_SIZE) {
		fprintf(stderr, "Could not read the ELF header.\n");

		return 0;
	}

	if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') {
		fprintf(stderr, "'%s' is not an ELF file, "
			"use verify -binary for raw binaries.\n", path);

		return 0;
	}

	if (hdr[EI_CLASS] != ELFCLASS32) {
		fprintf(stderr, "'%s' is not a 32-bit ELF file.\n", path);

		return 0;
	}

	if (hdr[EI_DATA] == ELFDATA2MSB) {
		big_endian = 1;
	} else if (hdr[EI_DATA] == ELFDATA2LSB) {
		big_endian = 0;
	} else {
		fprintf(stderr, "'%s' has an unknown byte order.\n", path);

		return 0;
	}

	shoff     = elf32_get_u32(hdr + ELF32_E_SHOFF, big_endian);
	shentsize = elf32_get_u16(hdr + ELF32_E_SHENTSIZE, big_endian);
	shnum     = elf32_get_u16(hdr + ELF32_E_SHNUM, big_endian);
	shstrndx  = elf32_get_u16(hdr + ELF32_E_SHSTRNDX, big_endian);
	entry     = elf32_get_u32(hdr + ELF32_E_ENTRY, big_endian);

	block = verify_block_size(opts);

	/* first pass: the loadable image size and the string table */
	shstr_off = 0;
	state.total = 0;

	for (i = 0; i < shnum; i++) {
		if (fseek(fp, (long)shoff + (long)i * shentsize, SEEK_SET) != 0)
			break;

		if (fread(shdr, sizeof(uint8_t), ELF32_SHDR_SIZE, fp) != ELF32_SHDR_SIZE)
			break;

		if (i == shstrndx)
			shstr_off = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);

		if (elf32_get_u32(shdr + ELF32_SH_TYPE, big_endian) == SHT_NOBITS)
			continue;

		if (!(elf32_get_u32(shdr + ELF32_SH_FLAGS, big_endian) & SHF_ALLOC))
			continue;

		state.total += elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);
	}

	clock_gettime(CLOCK_MONOTONIC, &state.start);

	/* second pass: compare every loadable section at its link address */
	for (i = 0; i < shnum; i++) {
		if (fseek(fp, (long)shoff + (long)i * shentsize, SEEK_SET) != 0)
			break;

		if (fread(shdr, sizeof(uint8_t), ELF32_SHDR_SIZE, fp) != ELF32_SHDR_SIZE)
			break;

		type  = elf32_get_u32(shdr + ELF32_SH_TYPE, big_endian);
		flags = elf32_get_u32(shdr + ELF32_SH_FLAGS, big_endian);
		if (type == SHT_NOBITS || !(flags & SHF_ALLOC))
			continue;

		name_off = elf32_get_u32(shdr + ELF32_SH_NAME, big_endian);
		addr     = elf32_get_u32(shdr + ELF32_SH_ADDR, big_endian);
		offset   = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);
		size     = elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);

		fseek(fp, 0L, SEEK_END);
		file_size = ftell(fp);
		if ((int64_t)offset + size > file_size) {
			fprintf(stderr, "WARNING: section %u data exceeds the "
				"file size, truncated.\n", i);

			if (file_size > (int64_t)offset)
				size = (uint32_t)(file_size - offset);
			else
				size = 0;
		}

		section_name[0] = '\0';

		found = elf32_section_name(fp, shstr_off, name_off,
					   section_name, sizeof(section_name));
		if (!found)
			snprintf(section_name, sizeof(section_name), "section %u", i);

		if (size == 0)
			continue;

		if (fseek(fp, (long)offset, SEEK_SET) != 0)
			break;

		print_progress_begin();
		print_progress(addr, section_name, 0, size);
		fflush(stdout);

		section_read = 0;

		while (section_read < (int64_t)size) {
			size_t want;


			want = (size_t)((int64_t)size - section_read);
			if (want > block)
				want = block;

			current_read = fread(byte_buffer, sizeof(uint8_t), want, fp);
			if (current_read == 0)
				break;

			if (current_read % sizeof(uint32_t) != 0) {
				memset(byte_buffer + current_read, 0,
				       VERIFY_BLOCK_SIZE - current_read);
			}

			section_read += (int64_t)current_read;

			if (verify_block(addr, byte_buffer, current_read, &state)) {
				print_progress_end();
				verify_print_summary(path, &state, entry, false);

				return entry;
			}

			addr += (uint32_t)current_read;

			verify_delay(opts->delay);

			print_progress(addr - (uint32_t)current_read,
					     section_name, section_read, (int64_t)size);
		}

		print_progress_end();
	}

	verify_print_summary(path, &state, entry, true);

	return entry;
}


void cli_verify(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;

	int64_t file_size;

	uint32_t entry;
	uint32_t read_address;

	struct verify_options opts;

	FILE *fp;


	memset(&opts, 0, sizeof(opts));

	/* the options come before the file name */
	for (i = 0; i < param_count; ) {
		if (strcmp(params[i], "-binary") == 0) {
			opts.binary = true;
			i++;
		} else if (strcmp(params[i], "-nmcr") == 0) {
			opts.nmcr = true;
			i++;
		} else if (verify_value_option(params[i])) {
			char *end;


			if (i + 1 >= param_count) {
				printf("The %s option needs a value.\n", params[i]);

				return;
			}

			if (strcmp(params[i], "-max") == 0)
				opts.max_errors = (uint32_t)strtoul(params[i + 1], &end, 0);
			else if (strcmp(params[i], "-bsize") == 0)
				opts.bsize = (uint32_t)strtoul(params[i + 1], &end, 0);
			else
				opts.delay = (uint32_t)strtoul(params[i + 1], &end, 0);

			if (end == params[i + 1]) {
				printf("The %s option needs a value.\n", params[i]);

				return;
			}

			i += 2;
		} else {
			break;
		}
	}

	param_count -= i;

	if (i > 0)
		memmove(params[0], params[i], (size_t)param_count * sizeof(params[0]));

	if (param_count < 1 || param_count > 2) {
		printf("  wrong # args: should be \"verify ?options? filename ?address?\"\n");

		return;
	}

	read_address = soc_target_get(target_get_connected_cpu_type()).sdram_start;

	if (param_count >= 2) {
		errno = 0;
		read_address = parse_parameter(params[1]);
		if (read_address == 0 && errno != 0) {
			printf("Parameter 2 must be a positive integer.\n");

			return;
		}
	}

	fp = open_upload_file(params[0], &file_size);
	if (fp == NULL) {
		fprintf(stderr, "Could not open file.\n");

		return;
	}

	if (file_size == 0) {
		fprintf(stderr, "File is empty.\n");
		fclose(fp);

		return;
	}

	if (opts.binary) {
		verify_binary_file(fp, params[0], read_address, file_size, &opts);
	} else {
		entry = verify_elf_file(fp, params[0], &opts);

		if (entry != 0)
			target_set_run_entry(entry);
	}

	fclose(fp);
}
