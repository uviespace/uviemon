/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_rsp.c
 *
 * @brief GDB Remote Serial Protocol packet framing and hex helpers
 */

#include <stdio.h>
#include <string.h>

#include <gdb_rsp.h>


static int hex_digit_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';

	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;

	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;

	return -1;
}


/**
 * @brief reset the packet parser to its idle state
 *
 * @param parser: parser state to reset
 */

void gdb_rsp_parser_reset(struct gdb_rsp_parser *parser)
{
	if (parser == NULL)
		return;

	memset(parser, 0, sizeof(*parser));
}


/**
 * @brief feed one received byte to the packet parser
 *
 * Bytes between '$' and '#' form the escaped payload; the checksum is
 * the low eight bits of their sum as transmitted, including any escape
 * bytes. A packet ending in an invalid checksum returns the checksum
 * error event and resets the parser.
 *
 * @param parser: parser state
 * @param byte: received byte
 *
 * @return parser event
 */

enum gdb_rsp_event gdb_rsp_parser_byte(struct gdb_rsp_parser *parser, uint8_t byte)
{
	int value;

	if (parser == NULL)
		return GDB_RSP_EVENT_ERROR;

	switch (parser->state) {
	case 0:
		if (byte == '$') {
			parser->length        = 0;
			parser->sum           = 0;
			parser->escaped       = false;
			parser->overflow      = false;
			parser->checksum      = 0;
			parser->checksum_hi   = 0;
			parser->payload[0]    = '\0';
			parser->state         = 1;
		} else if (byte == 0x03) {
			return GDB_RSP_EVENT_INTERRUPT;
		}

		return GDB_RSP_EVENT_NONE;

	case 1:
		if (byte == '#' && !parser->escaped) {
			parser->state = 2;

			return GDB_RSP_EVENT_NONE;
		}

		parser->sum = (uint8_t)(parser->sum + byte);

		if (parser->escaped) {
			parser->escaped = false;
			byte ^= 0x20;
		} else if (byte == 0x7d) {
			parser->escaped = true;

			return GDB_RSP_EVENT_NONE;
		}

		if (parser->length < GDB_RSP_MAX_PAYLOAD) {
			parser->payload[parser->length++] = (char)byte;
			parser->payload[parser->length]   = '\0';
		} else if (!parser->overflow) {
			parser->overflow = true;
		}

		return GDB_RSP_EVENT_NONE;

	case 2:
		value = hex_digit_value((char)byte);
		if (value < 0) {
			gdb_rsp_parser_reset(parser);
			return GDB_RSP_EVENT_CHECKSUM_ERROR;
		}

		parser->checksum_hi = (uint8_t)value;
		parser->state       = 3;

		return GDB_RSP_EVENT_NONE;

	case 3:
		value = hex_digit_value((char)byte);
		if (value < 0) {
			gdb_rsp_parser_reset(parser);
			return GDB_RSP_EVENT_CHECKSUM_ERROR;
		}

		parser->checksum = (uint8_t)((parser->checksum_hi << 4) | value);
		parser->state    = 0;

		if (parser->overflow) {
			gdb_rsp_parser_reset(parser);
			return GDB_RSP_EVENT_ERROR;
		}

		if (parser->checksum != parser->sum) {
			gdb_rsp_parser_reset(parser);
			return GDB_RSP_EVENT_CHECKSUM_ERROR;
		}

		return GDB_RSP_EVENT_PACKET;

	default:
		gdb_rsp_parser_reset(parser);
		return GDB_RSP_EVENT_ERROR;
	}
}


/**
 * @brief compute the RSP checksum of a payload
 *
 * @param data: payload bytes
 * @param length: number of bytes
 *
 * @return eight-bit sum
 */

uint8_t gdb_rsp_checksum(const void *data, size_t length)
{
	const uint8_t *bytes;

	size_t i;

	uint8_t sum;


	bytes = data;
	sum = 0;

	for (i = 0; i < length; i++)
		sum = (uint8_t)(sum + bytes[i]);

	return sum;
}


/**
 * @brief frame a payload for transmission to a GDB client
 *
 * @param out: output buffer
 * @param out_size: size of the output buffer
 * @param payload: payload bytes
 * @param length: payload length
 *
 * @return frame length, or -1 on error
 */

int gdb_rsp_frame(char *out, size_t out_size, const char *payload, size_t length)
{
	uint8_t sum;

	size_t i;

	static const char digits[] = "0123456789abcdef";


	if (out == NULL || payload == NULL || length > GDB_RSP_MAX_PAYLOAD)
		return -1;

	if (out_size < length + 4)
		return -1;

	i = 0;
	out[i++] = '$';
	memcpy(out + i, payload, length);
	i += length;
	out[i++] = '#';

	sum = gdb_rsp_checksum(payload, length);
	out[i++] = digits[sum >> 4];
	out[i++] = digits[sum & 0x0f];

	return (int)i;
}


/**
 * @brief encode bytes as lower-case hexadecimal text
 *
 * @param out: output buffer
 * @param out_size: output buffer size
 * @param data: bytes to encode
 * @param length: number of bytes
 *
 * @return number of characters written, or -1 on error
 */

int gdb_rsp_hex_encode(char *out, size_t out_size, const void *data, size_t length)
{
	const uint8_t *bytes;

	size_t i;

	static const char digits[] = "0123456789abcdef";


	if (out == NULL || data == NULL || length > (SIZE_MAX - 1) / 2)
		return -1;

	if (out_size < length * 2 + 1)
		return -1;

	bytes = data;

	for (i = 0; i < length; i++) {
		out[i * 2]     = digits[bytes[i] >> 4];
		out[i * 2 + 1] = digits[bytes[i] & 0x0f];
	}

	out[length * 2] = '\0';

	return (int)(length * 2);
}


/**
 * @brief decode hexadecimal text into bytes
 *
 * @param out: output buffer
 * @param out_size: output buffer size
 * @param text: hexadecimal text
 * @param length: number of characters to decode
 *
 * @return number of bytes decoded, or -1 on error
 */

int gdb_rsp_hex_decode(void *out, size_t out_size, const char *text, size_t length)
{
	uint8_t *bytes;

	size_t i;

	int hi;
	int lo;


	if (out == NULL || text == NULL || (length & 1))
		return -1;

	if (out_size < length / 2)
		return -1;

	bytes = out;

	for (i = 0; i < length; i += 2) {
		hi = hex_digit_value(text[i]);
		lo = hex_digit_value(text[i + 1]);

		if (hi < 0 || lo < 0)
			return -1;

		bytes[i / 2] = (uint8_t)((hi << 4) | lo);
	}

	return (int)(length / 2);
}
