/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/bdump.c
 *
 * @brief bdump command
 *
 * The 'bdump' verb of the console command line interface: dumps device
 * memory to a binary file. The dump engine and the file summary are
 * shared with the 'dump' verb (verbs/dump.c), which adds the Motorola
 * SREC format and the -bsize and -append options.
 */

#include <errno.h>
#include <string.h>
#include <time.h>

#include <byteorder.h>
#include <cli.h>
#include <target.h>
#include <uviemon_io.h>


#define BDUMP_BLOCK_SIZE	4096

#define BDUMP_DUMP_LABEL	"uviemon dump from addres"

#define BDUMP_DEFAULT_PATH	"uviemon-dump.bin"


/* write one Motorola SREC line: count, address and data bytes add up to
 * the checksum
 *
 * fp: the output file
 * type: the record type character ('0', '3' or '7')
 * address: the record address
 * data: the record data
 * length: the number of data bytes
 * addr_bytes: the number of address bytes (2 or 4)
 */

static void srec_write_line(FILE *fp, char type, uint32_t address,
			    const uint8_t *data, size_t length,
			    uint32_t addr_bytes)
{
	uint8_t byte;

	uint32_t i;
	uint32_t sum;
	uint32_t count;


	count = (uint32_t)(length + addr_bytes + 1);
	sum = count;

	fprintf(fp, "S%c%02X", type, count);

	for (i = addr_bytes; i > 0; i--) {
		byte = (uint8_t)(address >> ((i - 1) * 8));
		sum += byte;
		fprintf(fp, "%02X", byte);
	}

	for (i = 0; i < (uint32_t)length; i++) {
		sum += data[i];
		fprintf(fp, "%02X", data[i]);
	}

	fprintf(fp, "%02X\n", (uint8_t)(~sum));
}


/* print the summary of a finished dump: the total size and rate,
 * the entry point (the start address of the dump) and the output file
 *
 * start_addr: the start address of the dump
 * bytes_done: the number of bytes dumped
 * elapsed: the elapsed time in seconds
 * path: the output file
 */

static void dump_print_summary(uint32_t start_addr, int64_t bytes_done, double elapsed, const char *path)
{
	double bits;

	char rate_str[32];
	char size_str[32];


	if (elapsed > 0.0)
		bits = (bytes_done * 8.0) / elapsed;
	else
		bits = 0.0;

	if (bytes_done < 1024)
		snprintf(size_str, sizeof(size_str), "%lluB", (unsigned long long)bytes_done);
	else
		snprintf(size_str, sizeof(size_str), "%.2fkB", bytes_done / 1024.0);

	if (bits < 1000.0)
		snprintf(rate_str, sizeof(rate_str), "%.2fbit/s", bits);
	else if (bits < 1000000.0)
		snprintf(rate_str, sizeof(rate_str), "%.2fkbit/s", bits / 1000.0);
	else
		snprintf(rate_str, sizeof(rate_str), "%.2fMbit/s", bits / 1000000.0);

	printf("  Total size: %s (%s)\n", size_str, rate_str);
	printf("  Entry point 0x%x\n", start_addr);
	printf("  Dumped 0x%x to %s\n", start_addr, path);
}


void cli_bdump(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	uint32_t param_1;
	uint32_t param_2;

	const char *path;


	if (param_count < 2 || param_count > 3) {
		printf("  wrong # args: should be \"bdump address length ?filename?\"\n");

		return;
	}

	if ((param_1 = parse_parameter(params[0])) == 0 && errno != 0) {
		printf("Parameter 1 must be a positive integer.\n");

		return;
	}

	if ((param_2 = parse_parameter(params[1])) == 0) {
		printf("Parameter 2 must be a positive integer.\n");

		return;
	}

	if (param_count == 3)
		path = params[2];
	else
		path = BDUMP_DEFAULT_PATH;

	bdump(param_1, param_2, path);
}


void bdump(uint32_t start_addr, uint32_t length, const char * const path)
{
	dump_run(start_addr, length, path, BDUMP_BLOCK_SIZE, false, true);
}


void dump_run(uint32_t start_addr, uint32_t length, const char *path,
	      uint32_t block_size, bool append, bool binary)
{
	double elapsed;

	int64_t sub;
	int64_t block;
	int64_t chunk;
	int64_t bytes_done;
	int64_t bytes_total;

	uint32_t srec_base;

	size_t i;
	size_t j;
	size_t dwords;
	size_t srec_used;

	struct timespec now;
	struct timespec begin;

	const char *mode;

	FILE *fp;

	uint8_t out_buffer[BDUMP_BLOCK_SIZE];
	uint8_t srec_buffer[16];

	uint32_t read_buffer[BDUMP_BLOCK_SIZE / sizeof(uint32_t)];


	bytes_total = (int64_t)length;

	bytes_done = 0;
	srec_used = 0;

	if (block_size == 0)
		block_size = BDUMP_BLOCK_SIZE;

	if (append)
		mode = "ab";
	else
		mode = "wb";

	fp = fopen(path, mode);
	if (fp == NULL) {
		fprintf(stderr, "Could not open output file.\n");

		return;
	}

	if (!binary) {
		int header_len;

		char header[64];


		header_len = snprintf(header, sizeof(header),
				      "uviemon dump from address 0x%08x", start_addr);
		srec_write_line(fp, '0', 0, (const uint8_t *)header, (size_t)header_len, 2);
	}

	clock_gettime(CLOCK_MONOTONIC, &begin);

	print_progress_begin();
	print_progress(start_addr, BDUMP_DUMP_LABEL, 0, bytes_total);
	fflush(stdout);

	while (bytes_done < bytes_total) {
		block = bytes_total - bytes_done;
		if (block > (int64_t)block_size)
			block = (int64_t)block_size;

		for (sub = 0; sub < block; ) {
			chunk = block - sub;
			if (chunk > BDUMP_BLOCK_SIZE)
				chunk = BDUMP_BLOCK_SIZE;

			dwords = (size_t)((chunk + 3) / 4);

			ioread32_buffer(start_addr + (uint32_t)bytes_done +
					(uint32_t)sub, read_buffer,
					(uint16_t)dwords);

			for (i = 0; i < dwords; i++) {
				uint32_t word;


				word = cpu_to_be32(read_buffer[i]);
				memcpy(out_buffer + i * sizeof(uint32_t), &word, sizeof(word));
			}

			if (binary) {
				fwrite(out_buffer, sizeof(char), (size_t)chunk, fp);
			} else {
				for (j = 0; j < (size_t)chunk; j++) {
					if (srec_used == 0) {
						srec_base = start_addr +
							    (uint32_t)bytes_done +
							    (uint32_t)sub +
							    (uint32_t)j;
					}

					srec_buffer[srec_used] = out_buffer[j];
					srec_used++;
					if (srec_used == 16) {
						srec_write_line(fp, '3', srec_base,
								srec_buffer, 16, 4);
						srec_used = 0;
					}
				}
			}

			sub += chunk;
		}

		bytes_done += block;

		print_progress(start_addr, BDUMP_DUMP_LABEL, bytes_done, bytes_total);
	}

	if (!binary && srec_used > 0)
		srec_write_line(fp, '3', srec_base, srec_buffer, srec_used, 4);

	if (!binary)
		srec_write_line(fp, '7', start_addr, NULL, 0, 4);

	fclose(fp);

	print_progress_end();

	clock_gettime(CLOCK_MONOTONIC, &now);

	elapsed = (now.tv_sec - begin.tv_sec);
	elapsed += (now.tv_nsec - begin.tv_nsec) / 1e9;

	dump_print_summary(start_addr, bytes_done, elapsed, path);
}
