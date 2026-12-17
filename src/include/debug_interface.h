/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    debug_interface.h
 *
 * @brief the transport-level debug interface
 *
 * The transport-level operations uviemon needs to talk to the target.
 *
 * The interface is 32-bit only: all memory access is performed through
 * the 32-bit DWORD operations. Narrower accesses are split into lane
 * transfers by the caller on top of the DWORD transfer.
 *
 * Each accessor pair performs one DSU operation:
 *
 *   - ioread32()/iowrite32() access a single DWORD at an explicit
 *     address; the address is carried by the call.
 *
 *   - ioread32_inc()/iowrite32_inc() transfer <size> consecutive DWORDs
 *     from a start address, the address incrementing per word on the
 *     target. The pair is named for that increment: one command phase
 *     loads the start address once, the words then reuse the data
 *     register and hop through Update-DR between accesses. The burst is
 *     bounded by the DSU protocol, which recommends bursts of at most
 *     1 kB, i.e. 256 DWORDs (MAX_SEQ_DWORDS in jtag.c), so the size
 *     argument is a uint16_t: the count cannot reach size_t range in a
 *     single transfer. Larger transfers are batched internally at
 *     MAX_SEQ_DWORDS per DSU burst; the chunking buffer/progress
 *     wrappers in the target core additionally split the transfer into
 *     256-DWORD calls.
 *
 * Each interface implementation provides the open/close of the device
 * plus the AHB memory access; the DSU run control on top of that lives
 * in the target core and is independent of the interface used.
 *
 * Each accessor also has a status-returning form that reports local
 * link, protocol and target reply failures as a jtag_status and only
 * produces valid output data on success. The existing accessors remain
 * console-compatible wrappers: a failed read returns 0, a write has no
 * return value and an incremental transfer stops at the first failed
 * chunk without reporting the failure to the caller.
 */

#ifndef DEBUG_INTERFACE_H
#define DEBUG_INTERFACE_H

#include <stdint.h>

#include <backend.h>


struct debug_interface {
	const char *name;
	jtag_status (*open)(uint32_t index);
	void (*close)(void);
	uint32_t (*ioread32)(uint32_t addr);
	void (*iowrite32)(uint32_t addr, uint32_t data);
	void (*ioread32_inc)(uint32_t start_addr, uint32_t *data, uint16_t size);
	void (*iowrite32_inc)(uint32_t start_addr, uint32_t *data, uint16_t size);
	jtag_status (*ioread32_status)(uint32_t addr, uint32_t *data);
	jtag_status (*iowrite32_status)(uint32_t addr, uint32_t data);
	jtag_status (*ioread32_inc_status)(uint32_t start_addr, uint32_t *data, uint16_t size);
	jtag_status (*iowrite32_inc_status)(uint32_t start_addr, uint32_t *data, uint16_t size);
};

#endif /* DEBUG_INTERFACE_H */
