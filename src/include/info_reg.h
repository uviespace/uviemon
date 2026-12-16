/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    info_reg.h
 *
 * @brief the info reg console subcommand
 */

#ifndef INFO_REG_H
#define INFO_REG_H

#include <stdbool.h>
#include <stdint.h>


void info_reg(const char *const *selectors, uint32_t count,
	      bool first_required, bool all, bool verbose, bool list);
void info_reg_x(const char *const *selectors, const uint64_t *values,
		uint32_t count, bool all, bool verbose, bool list);

#endif /* INFO_REG_H */
