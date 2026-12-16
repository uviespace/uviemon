/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    clkgate.h
 *
 * @brief clock gating state of a target core
 *
 * Device lookup of the console commands: a core that is listed in the
 * AMBA plug and play report while its gate in the clock gating unit is
 * closed has unreachable registers, so a device lookup treats it as
 * absent. The device inventory marks it 'Device is clockgated'.
 *
 * GR712RC user's manual, version 2.17 (March 2025), chapter 28:
 *   table 13, devices with gatable clock
 * GR740 Data Sheet and User's Manual, version 2.10 (February 2026),
 *   section 4.9 (page 49), table 33: devices with gatable clock
 */

#ifndef CLKGATE_H
#define CLKGATE_H

#include <stdbool.h>
#include <stdint.h>


struct ambapp_dev;

bool clkgate_core_enabled(const char *core, uint32_t instance);
bool clkgate_core_enabled_at(const struct ambapp_dev *unit, const char *core, uint32_t instance);

#endif /* CLKGATE_H */
