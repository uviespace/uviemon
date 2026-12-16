/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    greth.h
 *
 * @brief GRETH management interface and console output helpers
 *
 * Device lookup and MDIO transfer of the GRETH and MDIOCTRL cores, shared
 * by the mdio and wmdio console commands. The register protocol follows
 * the GR Ethernet MAC chapter of the GRLIB IP Core user's manual.
 *
 * The console helpers use the two-space line prefix of this console
 * channel: every non-empty line is prefixed lazily, a blank line gets
 * none, and a write that starts mid-line leaves the next write on the
 * same line.
 */

#ifndef GRETH_H
#define GRETH_H

#include <stdbool.h>
#include <stdint.h>


#define GRETH_MDIO_REG		0x10

#define GRETH_MDIO_BUSY		0x8

#define GRETH_MDIO_LF		0x4

#define GRETH_MDIO_NV		0x10

#define GRETH_MDIO_POLL_MS	1000

#define GRETH_MDIO_HELPER_MS	10000

struct greth_core {
	char name[32];
	uint32_t base;
	uint32_t index;
	bool gated;
};

uint32_t greth_cores(struct greth_core *cores, uint32_t max);
bool greth_core_token(const char *token);
const struct greth_core *greth_lookup(const struct greth_core *cores, uint32_t count, const char *name);
const char *greth_status_text(int status);
int greth_mdio_read(uint32_t base, uint32_t phy, uint32_t reg, uint16_t *value, int32_t timeout_ms);
int greth_mdio_write(uint32_t base, uint32_t phy, uint32_t reg, uint16_t value, int32_t timeout_ms);
int greth_mac_speed(uint32_t base, uint32_t *mbps, uint32_t *duplex);
void greth_print(const char *format, ...);
void greth_print_reset(void);

#endif /* GRETH_H */
