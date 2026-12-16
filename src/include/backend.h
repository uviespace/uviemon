/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    backend.h
 *
 * @brief plugin interface of the FTDI transport backends
 *
 * Each backend implements the USB cable operations the JTAG state
 * machine in jtag.c builds on: open/close, MPSSE synchronization and
 * the raw bulk write and read of the serialiser channel.
 *
 * The backend is selected at run time through the --ftdi and --d2xx
 * command line options and swapped with backend_set(). A read call
 * performs a single attempt only: it returns what the cable delivered
 * in that call, 0 bytes on a timeout. The JTAG layer on top performs
 * its own bounded retry loop, so no backend poll can stall the state
 * machine indefinitely.
 */

#ifndef BACKEND_H
#define BACKEND_H

#include <stdint.h>


typedef enum jtag_status {
	JTAG_STATUS_OK = 0,
	JTAG_STATUS_IO_ERROR,
	JTAG_STATUS_INVALID_PARAMETER,
} jtag_status;

struct ftdi_backend {
	const char *name;
	jtag_status (*open)(uint32_t index);
	void (*close)(void);
	jtag_status (*sync)(void);
	jtag_status (*write)(const uint8_t *buf, uint32_t len, uint32_t *sent);
	jtag_status (*read)(uint8_t *buf, uint32_t size, uint32_t *bytes_read);
	uint32_t (*devices_count)(void);
	void (*list_devices)(void);
	void (*show_info)(void);
};

void backend_set(struct ftdi_backend *backend);
struct ftdi_backend *backend_get(void);
struct ftdi_backend *backend_by_name(const char *name);

#ifdef UVIEMON_D2XX
extern struct ftdi_backend ftdi_backend_d2xx;
#endif /* UVIEMON_D2XX */
extern struct ftdi_backend ftdi_backend_ftdi;

#endif /* BACKEND_H */
