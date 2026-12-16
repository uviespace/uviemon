/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/load.c
 *
 * @brief load command
 *
 * The 'load' verb of the console command line interface: upload a file
 * into the target memory. The ELF32 fields are read through the helpers
 * of include/elf32.h, which the verify verb reads as well, and the
 * upload is the one the 'bload' verb (verbs/bload.c) runs too, that
 * command being 'load -binary'.
 *
 * 'load' parses the ELF32 section table and writes every loadable
 * (SHF_ALLOC) section at its link address, skipping the NOBITS (bss)
 * and non-allocated (symbol, debug, comment) sections; the raw-binary
 * interpretation instead uploads the file bytes at a fixed address.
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


#define LOAD_BLOCK_SIZE		4096

#define LOAD_DELAY_BLOCK_SIZE	4

/* the options the load family shares: -binary forces the raw-binary
 * interpretation, -data loads only the sections that hold data, -delay
 * is a per-block delay in milliseconds (a non-zero delay forces 4-byte
 * blocks unless -bsize selects another block size), -bsize is the
 * write block size in bytes, -wprot disables the core write protection
 * and -nmcr keeps the memory controllers as they are instead of
 * reinitializing them
 */

struct load_options {
	bool binary;
	bool data;
	bool wprot;
	bool nmcr;
	uint32_t delay;
	uint32_t bsize;
};

/* upload settings shared by the ELF and the binary upload paths */

struct load_args {
	const char *path;
	const char *label;
	uint32_t address;
	uint32_t cpu;
	const struct load_options *opts;
};

/* the transfer timer: the bit rate reported in the closing line is
 * computed from the bytes transferred over the wall time spent in the
 * transfer, in bits per second
 */

struct load_timer {
	struct timespec start;
	struct timespec now;
	double bits_per_sec;
};


static void load_timer_start(struct load_timer *timer)
{
	clock_gettime(CLOCK_MONOTONIC, &timer->start);
	timer->bits_per_sec = 0.0;
}


/* update the transfer rate from the number of bytes transferred so far
 *
 * timer is the transfer timer, bytes is the number of bytes transferred
 * so far
 */

static void load_timer_update(struct load_timer *timer, int64_t bytes)
{
	double elapsed;


	clock_gettime(CLOCK_MONOTONIC, &timer->now);

	elapsed = (timer->now.tv_sec - timer->start.tv_sec);
	elapsed += (timer->now.tv_nsec - timer->start.tv_nsec) / 1e9;
	if (elapsed > 0.0)
		timer->bits_per_sec = (bytes * 8.0) / elapsed;
}


/* format a transfer size for the transfer summary: plain bytes below
 * 1024, two decimals of kilobytes above it
 *
 * size is the number of bytes, buf is the destination buffer and len is
 * the size of the destination buffer
 */

static void load_format_size(int64_t size, char *buf, size_t len)
{
	if (size < 1024)
		snprintf(buf, len, "%lluB", (unsigned long long)size);
	else
		snprintf(buf, len, "%.2fkB", size / 1024.0);
}


/* format a transfer rate for the transfer summary, in bit/s, kbit/s or
 * Mbit/s depending on the magnitude
 *
 * bits is the number of bits per second, buf is the destination buffer
 * and len is the size of the destination buffer
 */

static void load_format_rate(double bits, char *buf, size_t len)
{
	if (bits < 1000.0)
		snprintf(buf, len, "%.2fbit/s", bits);
	else if (bits < 1000000.0)
		snprintf(buf, len, "%.2fkbit/s", bits / 1000.0);
	else
		snprintf(buf, len, "%.2fMbit/s", bits / 1000000.0);
}


/* print the closing summary of a transfer: the total size with the
 * transfer rate, the entry point and the caller-supplied last line
 *
 * total is the number of bytes transferred, bits is the transfer rate
 * in bits per second, entry is the entry point of the loaded image and
 * tail is the final line, already formatted by the caller
 */

static void load_print_summary(int64_t total, double bits, uint32_t entry, const char *tail)
{
	char rate_str[32];
	char size_str[32];


	load_format_size(total, size_str, sizeof(size_str));
	load_format_rate(bits, rate_str, sizeof(rate_str));

	printf("  Total size: %s (%s)\n", size_str, rate_str);
	printf("  Entry point 0x%x\n", entry);
	printf("%s\n", tail);
}


/* the delay between two transfer blocks, applied after every block when
 * a -delay is given
 *
 * delay is the delay in milliseconds
 */

static void load_delay(uint32_t delay)
{
	struct timespec req;


	if (delay == 0)
		return;

	req.tv_sec  = delay / 1000;
	req.tv_nsec = (long)(delay % 1000) * 1000000L;

	nanosleep(&req, NULL);
}


/* the write block size: -bsize selects it, a non-zero -delay falls back
 * to 4-byte blocks when no block size is given, and a block never
 * exceeds the transfer buffer
 *
 * opts is the upload options
 *
 * returns the block size in bytes
 */

static size_t load_block_size(const struct load_options *opts)
{
	uint32_t block;


	block = opts->bsize;
	if (block == 0) {
		if (opts->delay != 0)
			block = LOAD_DELAY_BLOCK_SIZE;
		else
			block = LOAD_BLOCK_SIZE;
	} else if (block > LOAD_BLOCK_SIZE) {
		block = LOAD_BLOCK_SIZE;
	}

	return block;
}


/* tell whether an ELF section belongs to the upload: NOBITS and
 * non-allocated sections never do, and -data leaves out the executable
 * (instruction) sections
 *
 * type is the section type, flags the section flags and data the -data
 * option
 *
 * returns true when the section is uploaded
 */

static bool load_section_selected(uint32_t type, uint32_t flags, bool data)
{
	if (type == SHT_NOBITS || !(flags & SHF_ALLOC))
		return false;

	if (data && (flags & SHF_EXECINSTR))
		return false;

	return true;
}


/* upload the raw file bytes at a fixed address, as bload and load
 * -binary do: the whole file is written at the given address and the
 * address becomes the entry point of the loaded image
 *
 * args is the upload arguments
 *
 * returns 1 when the file was uploaded, 0 otherwise
 */

static int upload_binary_file(const struct load_args *args)
{
	int64_t file_size;
	int64_t bytes_read;
	int64_t total_write;

	uint32_t addr;

	size_t block;
	size_t dwords;
	size_t current_read;

	struct load_timer timer;

	FILE *fp;

	char tail[600];

	uint8_t byte_buffer[LOAD_BLOCK_SIZE];

	uint32_t buffer[LOAD_BLOCK_SIZE / sizeof(uint32_t)];


	fp = open_upload_file(args->path, &file_size);
	if (fp == NULL) {
		fprintf(stderr, "Could not open file.\n");

		return 0;
	}

	if (file_size == 0) {
		fprintf(stderr, "File is empty.\n");
		fclose(fp);

		return 0;
	}

	block = load_block_size(args->opts);

	total_write = file_size;
	bytes_read = 0;
	addr = args->address;

	print_progress_begin();
	print_progress(addr, args->label, 0, total_write);
	fflush(stdout);

	load_timer_start(&timer);

	while (bytes_read < total_write) {
		size_t want;


		want = (size_t)(total_write - bytes_read);
		if (want > block)
			want = block;

		current_read = fread(byte_buffer, sizeof(uint8_t), want, fp);
		if (current_read == 0)
			break;

		if (current_read % sizeof(uint32_t) != 0)
			memset(byte_buffer + current_read, 0, LOAD_BLOCK_SIZE - current_read);

		dwords = pack_bytes_to_dwords(byte_buffer, current_read, buffer);

		iowrite32_buffer(addr, buffer, (uint16_t)dwords);

		addr += (uint32_t)current_read;
		bytes_read += (int64_t)current_read;

		load_timer_update(&timer, bytes_read);
		load_delay(args->opts->delay);

		print_progress(args->address, args->label, bytes_read, total_write);
	}

	fclose(fp);

	print_progress_end();

	snprintf(tail, sizeof(tail), "  Image %s loaded", args->path);

	load_print_summary(total_write, timer.bits_per_sec, args->address, tail);

	return 1;
}


/* upload an ELF32 file section-wise: the section header table is walked
 * and every loadable section (SHF_ALLOC, not SHT_NOBITS) is written at
 * its link address; the NOBITS (bss) and the non-allocated (symbol,
 * debug, comment) sections are not written, and -data leaves out the
 * executable sections as well
 *
 * args is the upload arguments
 *
 * returns the entry point of the loaded image, 0 when nothing was
 * loaded
 */

static uint32_t upload_elf_file(const struct load_args *args)
{
	int big_endian;

	int64_t file_size;
	int64_t bytes_read;
	int64_t total_write;
	int64_t section_write;

	uint32_t i;
	uint32_t addr;
	uint32_t size;
	uint32_t type;
	uint32_t entry;
	uint32_t flags;
	uint32_t shnum;
	uint32_t shoff;
	uint32_t offset;
	uint32_t machine;
	uint32_t name_off;
	uint32_t shstrndx;
	uint32_t shentsize;
	uint32_t shstr_off;

	size_t block;
	size_t dwords;
	size_t current_read;

	struct load_timer timer;

	FILE *fp;

	char tail[600];
	char section_name[64];

	uint8_t hdr[ELF32_EHDR_SIZE];
	uint8_t shdr[ELF32_SHDR_SIZE];
	uint8_t byte_buffer[LOAD_BLOCK_SIZE];

	uint32_t buffer[LOAD_BLOCK_SIZE / sizeof(uint32_t)];


	fp = open_upload_file(args->path, &file_size);
	if (fp == NULL) {
		fprintf(stderr, "Could not open file.\n");

		return 0;
	}

	current_read = fread(hdr, sizeof(uint8_t), ELF32_EHDR_SIZE, fp);
	if (current_read != ELF32_EHDR_SIZE) {
		fprintf(stderr, "Could not read the ELF header.\n");
		fclose(fp);

		return 0;
	}

	if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') {
		fprintf(stderr, "'%s' is not an ELF file, use bload for raw "
			"binaries.\n", args->path);
		fclose(fp);

		return 0;
	}

	if (hdr[EI_CLASS] != ELFCLASS32) {
		fprintf(stderr, "'%s' is not a 32-bit ELF file.\n", args->path);
		fclose(fp);

		return 0;
	}

	if (hdr[EI_DATA] == ELFDATA2MSB) {
		big_endian = 1;
	} else if (hdr[EI_DATA] == ELFDATA2LSB) {
		big_endian = 0;
	} else {
		fprintf(stderr, "'%s' has an unknown byte order.\n", args->path);
		fclose(fp);

		return 0;
	}

	machine = elf32_get_u16(hdr + ELF32_E_MACHINE, big_endian);
	if (machine != EM_SPARC && machine != EM_SPARC32PLUS) {
		fprintf(stderr, "'%s' is not a SPARC ELF file.\n", args->path);
		fclose(fp);

		return 0;
	}

	shoff     = elf32_get_u32(hdr + ELF32_E_SHOFF, big_endian);
	shentsize = elf32_get_u16(hdr + ELF32_E_SHENTSIZE, big_endian);
	shnum     = elf32_get_u16(hdr + ELF32_E_SHNUM, big_endian);
	shstrndx  = elf32_get_u16(hdr + ELF32_E_SHSTRNDX, big_endian);
	entry     = elf32_get_u32(hdr + ELF32_E_ENTRY, big_endian);

	block = load_block_size(args->opts);

	/* first pass over the section table: the loadable image size feeds
	 * the progress bar and the section-name string table is located
	 */
	shstr_off   = 0;
	total_write = 0;
	for (i = 0; i < shnum; i++) {
		if (fseek(fp, (long)shoff + (long)i * shentsize, SEEK_SET) != 0)
			break;

		current_read = fread(shdr, sizeof(uint8_t), ELF32_SHDR_SIZE, fp);
		if (current_read != ELF32_SHDR_SIZE)
			break;

		if (i == shstrndx)
			shstr_off = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);

		type  = elf32_get_u32(shdr + ELF32_SH_TYPE, big_endian);
		flags = elf32_get_u32(shdr + ELF32_SH_FLAGS, big_endian);
		if (!load_section_selected(type, flags, args->opts->data))
			continue;

		size = elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);
		total_write += size;
	}

	load_timer_start(&timer);

	/* second pass: place every loadable section at its link address */
	for (i = 0; i < shnum; i++) {
		if (fseek(fp, (long)shoff + (long)i * shentsize, SEEK_SET) != 0)
			break;

		current_read = fread(shdr, sizeof(uint8_t), ELF32_SHDR_SIZE, fp);
		if (current_read != ELF32_SHDR_SIZE)
			break;

		type  = elf32_get_u32(shdr + ELF32_SH_TYPE, big_endian);
		flags = elf32_get_u32(shdr + ELF32_SH_FLAGS, big_endian);
		if (!load_section_selected(type, flags, args->opts->data))
			continue;

		name_off = elf32_get_u32(shdr + ELF32_SH_NAME, big_endian);
		addr     = elf32_get_u32(shdr + ELF32_SH_ADDR, big_endian);
		offset   = elf32_get_u32(shdr + ELF32_SH_OFFSET, big_endian);
		size     = elf32_get_u32(shdr + ELF32_SH_SIZE, big_endian);
		if ((int64_t)offset + size > file_size) {
			fprintf(stderr, "WARNING: section %u data exceeds the "
				"file size, truncated.\n", i);

			if (file_size > (int64_t)offset)
				size = (uint32_t)(file_size - offset);
			else
				size = 0;
		}

		section_name[0] = '\0';

		if (name_off != 0) {
			int result;


			result = elf32_section_name(fp, shstr_off, name_off,
						    section_name,
						    sizeof(section_name));
			if (!result)
				snprintf(section_name, sizeof(section_name), "section %u", i);
		}

		section_write = 0;

		if (size > 0) {
			if (fseek(fp, (long)offset, SEEK_SET) != 0)
				break;

			print_progress_begin();
			print_progress(addr, section_name, 0, size);
			fflush(stdout);

			while (section_write < (int64_t)size) {
				size_t want;


				want = (size_t)((int64_t)size - section_write);
				if (want > block)
					want = block;

				current_read = fread(byte_buffer, sizeof(uint8_t), want, fp);
				if (current_read == 0)
					break;

				if (current_read % sizeof(uint32_t) != 0) {
					memset(byte_buffer + current_read, 0,
					       LOAD_BLOCK_SIZE - current_read);
				}

				dwords = pack_bytes_to_dwords(byte_buffer, current_read, buffer);
				iowrite32_buffer(addr + (uint32_t)section_write,
						 buffer, (uint16_t)dwords);

				section_write += (int64_t)current_read;

				load_delay(args->opts->delay);

				print_progress(addr, section_name,
						     section_write,
						     (int64_t)size);
			}

			print_progress_end();
		}
	}

	fclose(fp);

	bytes_read = total_write;

	load_timer_update(&timer, bytes_read);

	snprintf(tail, sizeof(tail), "  Image %s loaded", args->path);

	load_print_summary(total_write, timer.bits_per_sec, entry, tail);

	return entry;
}


/* parse the shared options of the load family; the options are given
 * before the file name and each of -delay and -bsize carries its value
 * in the following parameter
 *
 * command is the command name, used in the error messages, params are
 * the command parameters, param_count is the number of parameters,
 * updated with the number of parameters left after the options, and
 * opts are the parsed options
 *
 * returns 0 when the options were parsed, -1 otherwise
 */

static int load_parse_options(const char *command,
			      char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
			      int *param_count, struct load_options *opts)
{
	int i;

	uint32_t value;

	char *end;


	i = 0;

	while (i < (*param_count)) {
		if (strcmp(params[i], "-binary") == 0) {
			opts->binary = true;
			i++;
		} else if (strcmp(params[i], "-data") == 0) {
			opts->data = true;
			i++;
		} else if (strcmp(params[i], "-wprot") == 0) {
			opts->wprot = true;
			i++;
		} else if (strcmp(params[i], "-nmcr") == 0) {
			opts->nmcr = true;
			i++;
		} else if (strcmp(params[i], "-delay") == 0 || strcmp(params[i], "-bsize") == 0) {
			if (i + 1 >= (*param_count)) {
				printf("The %s option needs a value in bytes.\n", params[i]);

				return -1;
			}

			errno = 0;
			value = (uint32_t)strtoul(params[i + 1], &end, 0);
			if (end == params[i + 1] || (*end) != '\0' || value == 0) {
				printf("The %s option needs a value in bytes.\n", params[i]);

				return -1;
			}

			if (strcmp(params[i], "-delay") == 0)
				opts->delay = value;
			else
				opts->bsize = value;

			i += 2;
		} else {
			break;
		}
	}

	(*param_count) -= i;

	if (i > 0)
		memmove(params[0], params[i], (size_t)(*param_count) * sizeof(params[0]));

	(void)command;

	return 0;
}


/* the load subcommands: listing the uploaded objects and forgetting
 * them
 *
 * params are the command parameters, param_count is the number of
 * parameters
 *
 * returns 1 when the subcommand was handled, 0 otherwise
 */

static int load_subcommand(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], int param_count)
{
	uint32_t cpu;
	uint32_t entry;

	char path[512];


	if (param_count < 1)
		return 0;

	if (strcmp(params[0], "show") != 0 && strcmp(params[0], "clear") != 0)
		return 0;

	if (param_count > 2) {
		printf("load %s takes at most one cpu number.\n", params[0]);

		return 1;
	}

	cpu = target_get_active_cpu();

	if (param_count == 2)
		cpu = (uint32_t)strtoul(params[1], NULL, 0);

	if (strcmp(params[0], "clear") == 0) {
		target_clear_loaded_object();
		return 1;
	}

	if (!target_get_loaded_object(path, sizeof(path), &entry, &cpu)) {
		printf("  No files have been loaded.\n");

		return 1;
	}

	printf("  Object %s, entry point 0x%x, cpu: %u\n", path, entry, cpu);

	return 1;
}


FILE *open_upload_file(const char *path, int64_t *file_size)
{
	FILE *fp;


	fp = fopen(path, "rb");
	if (fp == NULL)
		return NULL;

	/* check filesize */
	fseek(fp, 0L, SEEK_END);
	(*file_size) = ftell(fp);
	fseek(fp, 0L, SEEK_SET);

	return fp;
}


int check_upload_file_size(int64_t file_size, int64_t cutoff_size)
{
	if (file_size == 0) {
		fprintf(stderr, "File is empty.\n");

		return -1;
	}

	if (file_size < cutoff_size) {
		fprintf(stderr, "File size is too small. Needs to be at least 64 KiB...\n");

		return -1;
	}

	return 0;
}


size_t pack_bytes_to_dwords(const uint8_t *bytes, size_t length, uint32_t *dwords)
{
	size_t i;
	size_t count;


	count = (length + 3) / 4;

	for (i = 0; i < count; i++) {
		uint32_t word;


		memcpy(&word, bytes + i * 4, sizeof(word));
		dwords[i] = cpu_to_be32(word);
	}

	return count;
}


/* the upload shared by the load command family, the bload verb runs it
 * with the raw-binary interpretation forced
 */

void load_execute(const char *command, int param_count,
		  char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], bool binary)
{
	uint32_t entry;
	uint32_t write_address;

	struct load_args args;

	struct load_options opts;

	char label[80];


	memset(&opts, 0, sizeof(opts));
	memset(&args, 0, sizeof(args));

	write_address = soc_target_get(target_get_connected_cpu_type()).sdram_start;

	/* bload takes the same options as load but never -binary */
	if (load_parse_options(command, params, &param_count, &opts) != 0)
		return;

	if (load_subcommand(params, param_count))
		return;

	if (param_count < 1 || param_count > 3) {
		if (binary) {
			printf("  wrong # args: should be \"-binary ?options? "
			       "filename ?address? ?cpu#?\"\n");
		} else {
			printf("  wrong # args: should be \"load ?options? "
			       "filename ?address? ?cpu#?\"\n");
		}

		return;
	}

	args.path    = params[0];
	args.address = write_address;
	args.cpu     = target_get_active_cpu();
	args.opts    = &opts;

	if (binary)
		opts.binary = true;

	if (param_count >= 2) {
		errno = 0;
		args.address = parse_parameter(params[1]);
		if (args.address == 0 && errno != 0) {
			printf("Parameter 2 must be a positive integer.\n");

			return;
		}
	}

	if (param_count >= 3) {
		errno = 0;
		args.cpu = parse_parameter(params[2]);
		if (args.cpu == 0 && errno != 0) {
			printf("Parameter 3 must be a positive integer.\n");

			return;
		}
	}

	/* the load family reinitializes the memory controllers before the
	 * upload, unless the -nmcr option keeps them as they are
	 */
	if (!opts.nmcr)
		target_mcfg_reset_apply();

	if (opts.binary) {
		snprintf(label, sizeof(label), "Binary data");
		args.label = label;

		if (!upload_binary_file(&args))
			return;

		entry = args.address;
	} else {
		entry = upload_elf_file(&args);
		if (entry == 0)
			return;
	}

	target_set_run_entry(entry);
	target_set_loaded_object(args.path, entry, args.cpu);
}


void cli_load(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	load_execute(command, param_count, params, false);
}
