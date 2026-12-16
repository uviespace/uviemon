/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    help.h
 *
 * @brief the per-command help texts of the help command
 *
 * The detailed help text of every command, laid out in the two-space
 * indented help format. The table is built in verbs/help_text.c and
 * printed by the help verb in verbs/help.c.
 */

#ifndef UVIEMON_HELP_H
#define UVIEMON_HELP_H

struct help_entry {
	const char *name;
	const char * const *text;
};

extern const struct help_entry help_entries[];

#endif /* UVIEMON_HELP_H */
