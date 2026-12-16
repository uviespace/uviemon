/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

#ifndef DEBUG_H
#define DEBUG_H

#ifndef DEBUGLEVEL
#define DEBUGLEVEL 1
#endif

#if DEBUGLEVEL > 1
#define VERBOSE 1
#else
#define VERBOSE 0
#endif /* DEBUGLEVEL */

#if VERBOSE
#define DBG printf
#else
#define DBG {} if (0) printf
#endif /* VERBOSE */



#endif /* DEBUG_H */
