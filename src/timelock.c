/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    timelock.c
 *
 * @brief run-time limit discovery
 *
 * The timelock file is a session-wide cap used by lecture installations:
 * the instructor places .uviemon_timelock_NNN in /tmp before the monitor
 * is started, and the monitor ends the session NNN seconds later. The
 * suffix is one or more decimal digits; NNN is a placeholder.
 */

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <timelock.h>


#define TIMELOCK_PREFIX ".uviemon_timelock_"

static struct timespec deadline;
static bool armed;


static bool timelock_parse(const char *name, uint32_t *seconds)
{
	unsigned long value;

	char *end;

	const char *p;
	const char *suffix;


	if (strncmp(name, TIMELOCK_PREFIX, sizeof(TIMELOCK_PREFIX) - 1) != 0)
		return false;

	suffix = name + sizeof(TIMELOCK_PREFIX) - 1;
	if (!suffix[0])
		return false;

	for (p = suffix; (*p); p++)
		if ((*p) < '0' || (*p) > '9')
			return false;

	value = strtoul(suffix, &end, 10);
	if ((*end) || value == 0)
		return false;

	if (value > UINT32_MAX)
		value = UINT32_MAX;

	(*seconds) = (uint32_t)value;

	return true;
}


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

uint32_t timelock_seconds(const char *directory)
{
	uint32_t seconds;
	uint32_t shortest;

	bool found;

	DIR *dir;

	struct dirent *entry;


	shortest = 0;
	found = false;

	dir = opendir(directory);
	if (!dir)
		return 0;

	while ((entry = readdir(dir))) {
		if (!timelock_parse(entry->d_name, &seconds))
			continue;

		if (!found || seconds < shortest) {
			shortest = seconds;
			found = true;
		}
	}

	closedir(dir);

	if (found)
		return shortest;

	return 0;
}


/**
 * @brief start the run-time limit
 *
 * Record the deadline as the current monotonic time plus the given number
 * of seconds. A limit of zero expires immediately.
 *
 * @param seconds: the number of seconds to allow
 */

void timelock_start(uint32_t seconds)
{
	if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
		armed = false;

		return;
	}

	deadline.tv_sec += seconds;

	armed = true;
}


/**
 * @brief stop the run-time limit
 */

void timelock_stop(void)
{
	armed = false;
}


/**
 * @brief report whether the run-time limit has expired
 *
 * @return true when the limit is armed and the deadline has passed
 */

bool timelock_expired(void)
{
	struct timespec now;


	if (!armed)
		return false;

	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return false;

	if (now.tv_sec != deadline.tv_sec)
		return now.tv_sec > deadline.tv_sec;

	return now.tv_nsec >= deadline.tv_nsec;
}
