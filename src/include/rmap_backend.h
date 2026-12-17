/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    rmap_backend.h
 *
 * @brief RMAP-via-GRESB debug interface backend
 *
 * Transport-level backend that talks RMAP to the target through a
 * GRESB-capable endpoint: the spw_bridge daemon (references/spw_bridge,
 * run with -G), or a hardware GRESB device on the target's SpaceWire
 * link. A GRESB host-data frame carrying a single RMAP command is sent
 * over one TCP connection; the endpoint places it on the SpaceWire link
 * and broadcasts every reply it receives back to all connected peers,
 * so the same connection carries the replies.
 *
 * Both directions use the wire format of the daemon: a 4-byte header
 * (protocol byte and 24-bit big-endian payload size) followed by the
 * raw SpaceWire packet, which for this backend is one complete RMAP
 * packet.
 *
 * Reads use RMAP read-address-incrementing (0x3) and writes use
 * write-address-incrementing with reply (0xb). The reply forms are used
 * so that every transaction yields exactly one reply whose status and
 * CRCs are verified, and a corrupted or refused access is reported
 * instead of silently passing through.
 *
 * All access is 32-bit physical: the RMAP address field carries the
 * physical AMBA address and every DWORD travels as four big-endian
 * bytes on the wire, matching the byte-lane convention of the target
 * core.
 */

#ifndef RMAP_BACKEND_H
#define RMAP_BACKEND_H

#include <stdint.h>

#include <debug_interface.h>


#define RMAP_BACKEND_DEFAULT_HOST	"localhost"

#define RMAP_BACKEND_DEFAULT_PORT	1234

void rmap_backend_configure(const char *host, uint16_t port);

extern struct debug_interface rmap_debug_interface;

/* Debug interface instance functions, wired through rmap_debug_interface */

jtag_status rmap_open(uint32_t index);
void rmap_close(void);
uint32_t rmap_ioread32(uint32_t addr);
void rmap_iowrite32(uint32_t addr, uint32_t data);
void rmap_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
void rmap_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status rmap_ioread32_status(uint32_t addr, uint32_t *data);
jtag_status rmap_iowrite32_status(uint32_t addr, uint32_t data);
jtag_status rmap_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status rmap_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);

#endif /* RMAP_BACKEND_H */
