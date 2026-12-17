/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    eth_backend.h
 *
 * @brief EDCL-via-Ethernet debug interface backend
 *
 * Transport-level backend that talks the Ethernet Debug Communication
 * Link (EDCL) of a GRLIB GRETH/GRETH_GBIT core. The EDCL provides
 * read/write access to the target AHB bus over UDP: each DSU access is
 * one EDCL request carrying an address and a byte count, answered by one
 * EDCL reply.
 *
 * The wire format is the custom EDCL application layer described in the
 * GR740 user manual (14.6) and the GRLIB IP Core manual (53.6): a
 * 2-byte offset, a 4-byte control word (14-bit sequence number, 1-bit
 * R/W, 10-bit length, 7 unused bits), a 4-byte address and 0-968 bytes
 * of data. A Go-Back-N sequence number makes the transfer reliable.
 *
 * The request layout, the reply layout and the byte order follow the
 * documents above.
 */

#ifndef ETH_BACKEND_H
#define ETH_BACKEND_H

#include <stdint.h>

#include <debug_interface.h>


#define ETH_BACKEND_DEFAULT_HOST	"192.168.0.51"

#define ETH_BACKEND_DEFAULT_BUFSIZE	1

void eth_backend_configure(const char *host, uint16_t bufsize_kb);

extern struct debug_interface eth_debug_interface;

/* Debug interface instance functions, wired through eth_debug_interface */

jtag_status eth_open(uint32_t index);
void eth_close(void);
uint32_t eth_ioread32(uint32_t addr);
void eth_iowrite32(uint32_t addr, uint32_t data);
void eth_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
void eth_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status eth_ioread32_status(uint32_t addr, uint32_t *data);
jtag_status eth_iowrite32_status(uint32_t addr, uint32_t data);
jtag_status eth_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status eth_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);

#endif /* ETH_BACKEND_H */
