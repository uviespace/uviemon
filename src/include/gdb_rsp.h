/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_rsp.h
 *
 * @brief GDB Remote Serial Protocol packet framing and hex helpers
 */

#ifndef GDB_RSP_H
#define GDB_RSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


#define GDB_RSP_MAX_PAYLOAD	0x4000

enum gdb_rsp_event {
	GDB_RSP_EVENT_NONE,
	GDB_RSP_EVENT_PACKET,
	GDB_RSP_EVENT_CHECKSUM_ERROR,
	GDB_RSP_EVENT_INTERRUPT,
	GDB_RSP_EVENT_ERROR,
};

struct gdb_rsp_parser {
	uint8_t state;
	uint8_t checksum;
	uint8_t checksum_hi;
	uint8_t sum;
	bool escaped;
	bool overflow;
	size_t length;
	char payload[GDB_RSP_MAX_PAYLOAD + 1];
};

void gdb_rsp_parser_reset(struct gdb_rsp_parser *parser);
enum gdb_rsp_event gdb_rsp_parser_byte(struct gdb_rsp_parser *parser, uint8_t byte);
uint8_t gdb_rsp_checksum(const void *data, size_t length);
int gdb_rsp_frame(char *out, size_t out_size, const char *payload, size_t length);
int gdb_rsp_hex_encode(char *out, size_t out_size, const void *data, size_t length);
int gdb_rsp_hex_decode(void *out, size_t out_size, const char *text, size_t length);

#endif /* GDB_RSP_H */
