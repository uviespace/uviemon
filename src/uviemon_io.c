/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    uviemon_io.c
 *
 * @brief small I/O helpers shared by the CLI and the memory drivers
 *
 * Line input from a FILE stream and the terminal progress bar used by
 * the command line interface and the memory drivers.
 */

#include <stdio.h>
#include <string.h>

#include <uviemon_io.h>


int uvie_readline(FILE *file, char *buffer, int buffer_length, int *read_length)
{
	int i;


	i = 0;

	while (!feof(file) && i < (buffer_length - 1)) {
		if (fread(&buffer[i], sizeof(char), 1, file) != 1)
			break;

		if (buffer[i] == '\n') {
			buffer[i]      = '\0';
			(*read_length) = i;
			return 1;
		}

		i++;
	}

	buffer[i]      = '\0';
	(*read_length) = i;

	return 0;
}


void print_progress_bar(int64_t done, int64_t total, const char *status)
{
	int i;
	int pct;
	int filled;

	const char *mark;


	pct = (int)((done * 100) / total);
	filled = (pct * 20) / 100;

	printf("\r  [");
	for (i = 0; i < 20; i++) {
		if (i < filled)
			mark = "#";
		else
			mark = "-";

		printf("%s", mark);
	}

	printf("] %3d %% | %-9s", pct, status);
	fflush(stdout);
}


void print_progress_begin(void)
{
	printf("  ");
	fflush(stdout);
}


void print_progress(uint32_t base, const char *label, int64_t done, int64_t total)
{
	int i;
	int pad;
	int field;

	uint32_t pct;
	uint32_t cells;

	char done_str[16];
	char total_str[16];


	if (total <= 0)
		total = 1;

	/* format done value with appropriate unit (B, kB, MB, GB) */
	if (done < 1024)
		snprintf(done_str, sizeof(done_str), "%lluB", (unsigned long long)done);
	else if (done < 1024LL * 1024LL)
		snprintf(done_str, sizeof(done_str), "%.1fkB", (double)done / 1024.0);
	else if (done < 1024LL * 1024LL * 1024LL)
		snprintf(done_str, sizeof(done_str), "%.1fMB", (double)done / (1024.0 * 1024.0));
	else
		snprintf(done_str, sizeof(done_str), "%.1fGB", (double)done / (1024.0 * 1024.0 * 1024.0));

	pct = (uint32_t)((done * 100) / total);
	if (pct > 100)
		pct = 100;

	/* the arrow takes the last of the sixteen cells, the remaining
	 * fifteen cells are filled in proportion to the progress
	 */
	cells = (uint32_t)((done * 15) / total) + 1;
	if (cells > 16)
		cells = 16;

	/* the label field starts at col 11 */
	field = (int)strlen(label) + 11;

	printf("\r  %08X %s", base, label);

	if (done < 1024) {
		/* the amount ends at col 41, the bar starts at col 56 */
		pad = 42 - (int)strlen(done_str) - field;
		if (pad > 0)
			printf("%*s", pad, "");

		printf("%s", done_str);
		printf("%*s", 14, "");
	} else {
		if (total < 1024LL * 1024LL) {
			snprintf(total_str, sizeof(total_str), "%.1fkB", (double)total / 1024.0);
		} else if (total < 1024LL * 1024LL * 1024LL) {
			snprintf(total_str, sizeof(total_str), "%.1fMB", (double)total / (1024.0 * 1024.0));
		} else {
			snprintf(total_str, sizeof(total_str), "%.1fGB",
				 (double)total / (1024.0 * 1024.0 * 1024.0));
		}

		/* the amount ends at col 42, the total ends at col 52 */
		pad = 43 - (int)strlen(done_str) - field;
		if (pad > 0)
			printf("%*s", pad, "");

		printf("%s /%8s", done_str, total_str);
		printf("%*s", 3, "");
	}

	printf("[");
	for (i = 0; i < 16; i++) {
		if (i < (int)cells - 1)
			printf("=");
		else if (i == (int)cells - 1)
			printf(">");
		else
			printf(" ");
	}

	printf("] %3u%%", pct);
	fflush(stdout);
}


void print_progress_end(void)
{
	printf("\n");
	fflush(stdout);
}
