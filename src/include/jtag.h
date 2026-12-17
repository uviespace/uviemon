/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    jtag.h
 *
 * @brief the JTAG layer of the debug interface
 *
 * I/O functions per (FTDI) device handle: the backend registry, the
 * scan utilities and the debug interface instance implemented in
 * jtag.c. Uses a compatible FTDI serialiser with an MPSSE engine to
 * communicate to the processor via JTAG.
 *
 * The interface is 32-bit only: all memory access is performed through
 * the 32-bit DWORD operations, narrower accesses are split into lane
 * transfers by the caller.
 */

#ifndef JTAG_H
#define JTAG_H

#include <stdint.h>

#include <backend.h>
#include <debug_interface.h>


#define JTAG_IR_LENGTH 6

#define JTAG_OPCODE_IDCODE 0x09

#define JTAG_OPCODE_BYPASS 0x3F

#define JTAG_OPCODE_ADDR_COMM 0x02

#define JTAG_OPCODE_DATA 0x03

#define JTAG_DR_ADDR_COMM_BITS 35

#define JTAG_DR_DATA_BITS 33

#define IDCODE_GR712RC 0x00712649

#define ADDR_COMM_SIZE_WORD 2

/* The MPSSE TCK clock divisor of the FTDI serialiser: the /5 divider is
 * switched off, so the 60 MHz master clock is divided down to
 * TCK = 60 MHz / (2 * (1 + divisor)). The default of 4 is a 6 MHz TCK.
 */
#define JTAG_CLK_DIVISOR_DEFAULT 0x0004

/* Backend selection */

void backend_set(struct ftdi_backend *backend);
struct ftdi_backend *backend_get(void);
struct ftdi_backend *backend_by_name(const char *name);

/* Debug interface instance of this JTAG driver */

extern struct debug_interface jtag_debug_interface;

/* Set the MPSSE TCK clock divisor, the -ftdifreq switch. It is taken
 * when the device is opened, so it has to be set before that.
 */

void jtag_set_clock_divisor(uint16_t divisor);

jtag_status jtag_open_device(uint32_t device_index);
void jtag_close_device(void);

/* Scans and checks */

uint32_t read_idcode(void);
uint8_t get_JTAG_count(void);
uint8_t scan_IR_length(void);
uint8_t scan_DR_length(uint8_t opcode);
void scan_instruction_codes(uint8_t max_ir_length);

/* Memory access layer of the debug interface: the 32-bit DWORD
 * transfer and the incremental transfers. The 32-bit access is the
 * only primitive of the DSU (ADDR_COMM plus 33-bit DATA shift);
 * the lane-splitting 8/16-bit operations live in the target core
 * (target.c) on top of this interface, with the byte at addr&3 == k
 * sitting in byte-lane 3-k of the word.
 *
 * The 256-DWORD incremental buffer/progress wrappers live in the
 * target core (target.h) and are not part of this interface.
 */

uint32_t jtag_ioread32(uint32_t addr);

void jtag_iowrite32(uint32_t addr, uint32_t data);

jtag_status jtag_ioread32_status(uint32_t addr, uint32_t *data);

jtag_status jtag_iowrite32_status(uint32_t addr, uint32_t data);

jtag_status jtag_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);

jtag_status jtag_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size);

#endif /* JTAG_H */
