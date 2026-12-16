/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    uviemon_io.h
 *
 * @brief small I/O helpers shared by the CLI and the memory drivers
 *
 * Line input from a FILE stream and the terminal progress bar used by
 * the command line interface and the memory drivers.
 */

#ifndef UVIEMON_IO_H
#define UVIEMON_IO_H

#include <stdint.h>
#include <stdio.h>


int uvie_readline(FILE *file, char *buffer, int buffer_length, int *read_length);
void print_progress_bar(int64_t done, int64_t total, const char *status);
void print_progress_begin(void);
void print_progress(uint32_t base, const char *label, int64_t done, int64_t total);
void print_progress_end(void);

#endif /* UVIEMON_IO_H */
