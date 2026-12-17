/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    ahbuart_backend.h
 *
 * @brief AHBUART serial debug interface backend
 *
 * Transport-level backend that talks to a GRLIB AHBUART core over a raw
 * 8N1 serial link. The host sends a command frame carrying a command
 * byte and a 32-bit address; write commands append the big-endian DWORD
 * data and read commands receive the requested number of big-endian
 * DWORDs. One command transfers between 1 and 64 words and the target
 * increments the word address for each successive word.
 *
 * The host configuration defaults to /dev/ttyS0 at 115200 baud with a
 * 1000 ms response timeout and is selected through
 * ahbuart_backend_configure() before opening the interface.
 */

#ifndef AHBUART_BACKEND_H
#define AHBUART_BACKEND_H

#include <stdbool.h>
#include <stdint.h>

#include <debug_interface.h>


#define AHBUART_BACKEND_DEFAULT_DEVICE		"/dev/ttyS0"

#define AHBUART_BACKEND_DEFAULT_BAUD		115200

#define AHBUART_BACKEND_DEFAULT_TIMEOUT_MS	1000

void ahbuart_backend_configure(const char *device, uint32_t baud, uint32_t timeout_ms);
bool ahbuart_backend_baud_supported(uint32_t baud);

extern struct debug_interface ahbuart_debug_interface;

/* Debug interface instance functions, wired through ahbuart_debug_interface */

jtag_status ahbuart_open(uint32_t index);
void ahbuart_close(void);
uint32_t ahbuart_ioread32(uint32_t addr);
void ahbuart_iowrite32(uint32_t addr, uint32_t data);
void ahbuart_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
void ahbuart_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status ahbuart_ioread32_status(uint32_t addr, uint32_t *data);
jtag_status ahbuart_iowrite32_status(uint32_t addr, uint32_t data);
jtag_status ahbuart_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);
jtag_status ahbuart_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);

#endif /* AHBUART_BACKEND_H */
