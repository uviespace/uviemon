/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    timelock.h
 *
 * @brief run-time limit discovery
 *
 * A session ends automatically after the number of seconds encoded in a
 * timelock file. The file is named .uviemon_timelock_NNN and resides in
 * /tmp; the suffix is one or more decimal digits giving the number of
 * seconds. The limit is polled by the console and by the run loop, so no
 * signal interrupts an operation on the debug link.
 */

#ifndef TIMELOCK_H
#define TIMELOCK_H

#include <stdbool.h>
#include <stdint.h>


/**
 * @brief find the run-time limit configured in a directory
 *
 * Scan the directory for a file named .uviemon_timelock_NNN, where the
 * suffix is one or more decimal digits, and return the shortest valid
 * limit. Files whose suffix is not a positive decimal number are ignored.
 *
 * @param directory: the directory to scan
 *
 * @return the limit in seconds, 0 if no timelock file is present
 */

uint32_t timelock_seconds(const char *directory);

/**
 * @brief start the run-time limit
 *
 * Record the deadline as the current monotonic time plus the given number
 * of seconds. A limit of zero expires immediately.
 *
 * @param seconds: the number of seconds to allow
 */

void timelock_start(uint32_t seconds);

/**
 * @brief stop the run-time limit
 */

void timelock_stop(void);

/**
 * @brief report whether the run-time limit has expired
 *
 * @return true when the limit is armed and the deadline has passed
 */

bool timelock_expired(void);

#endif /* TIMELOCK_H */
