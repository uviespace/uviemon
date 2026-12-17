/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    jtag.c
 *
 * @brief JTAG access to the LEON processor via a compatible FTDI
 *        serialiser with an MPSSE engine
 *
 * This file implements the JTAG layer of the debug interface: it drives
 * the TAP state machine through the MPSSE engine of a compatible FTDI
 * serialiser, using the transport backend selected at run time, and
 * performs all memory access through the 32-bit DWORD operations of the
 * LEON DSU Protocol 0 (GR712RC-UM / GR740-UM).
 *
 * A memory access loads the command and address register with the AHB
 * address, its 2-bit transfer size and the read/write bit, then shifts
 * the data register: 33 bits, 32 data bits and the sequence bit on the
 * exit clock. A read shifts the four data bytes back directly; a write
 * is latched by the Update-DR the next reset passes through. Incremental
 * transfers reuse the data register and hop through Update-DR between
 * words to start the next access while the DSU increments the address.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <byteorder.h>
#include <jtag.h>
#include <mpsse.h>
#include <uviemon_io.h>


#define JTAG_READ_REPLY_RETRIES 100

#define JTAG_SCAN_BITS 100

#define MAX_SEQ_DWORDS 256

/* idle TCK cycles to wait after the command/address register is latched,
 * before the data register is shifted out. The DSU fills the data
 * register when the AHB read completes, so a read that starts too soon
 * shifts out the stale register content and only then the data,
 * producing a word bit-shifted by the number of missing clocks. The
 * latency is bounded by the debug link, which is clocked by TCK, so the
 * wait is a fixed number of TCK cycles and not a wall-clock delay.
 */

#define JTAG_READ_SETTLE_CLOCKS 64

/* the outgoing MPSSE command burst buffered before it is handed to the
 * transport. The largest burst is a write batch of MAX_SEQ_DWORDS words:
 * 25 bytes for the address command, 12 bytes for the data register
 * selection and 13 bytes per word, the DWORD with its exit clock and the
 * hop through Update-DR. The buffer matches the 4 KiB transmit FIFO of a
 * cable channel.
 */

#define JTAG_BUF_SIZE 4096

/* one MPSSE CLK_TMS command: clock out <CLOCKS> TMS bits, LSB first.
 * The serialiser clocks exactly <CLOCKS> bits, so any upper bits of PATTERN
 * beyond <CLOCKS> are never clocked; bit 7 of the pattern is the TDI
 * level held static during the whole command.
 */

#define TAP_CMD(CLOCKS, PATTERN) MPSSE_CLK_TMS, (uint8_t)((CLOCKS) - 1), (PATTERN)

/* the outgoing MPSSE command burst of a single backend write */

struct jtag_buf {
	uint8_t data[JTAG_BUF_SIZE];
	uint32_t len;
	bool send_immediate;
};

/* TMS 101100: TLR -> Shift-IR */

static const uint8_t tap_goto_shift_ir[] = {TAP_CMD(6, 0b001101)};

/* TMS 1100: Exit1-IR, Select-DR, Capture-DR, Shift-DR */

static const uint8_t tap_goto_shift_dr[] = {TAP_CMD(4, 0b0011)};

/* TMS 1100: Select-DR, Select-IR, Capture-IR, Shift-IR */

static const uint8_t tap_update_to_shift_ir[] = {TAP_CMD(4, 0b0011)};

/* TMS 11100: Exit1-DR, Update-DR, Select-DR, Select-IR, Capture-IR, Shift-IR */

static const uint8_t tap_dr_to_shift_ir[] = {TAP_CMD(5, 0b00111)};

/* TMS 11, TDI 1: Shift-DR -> Exit1-DR -> Update-DR, shifting in the SEQ bit */

static const uint8_t tap_exit_update[] = {TAP_CMD(2, 0b10000011)};

/* TMS 100: Select-DR, Capture-DR, Shift-DR */

static const uint8_t tap_update_to_shift_dr[] = {TAP_CMD(3, 0b1)};

/* TMS 11111: any TAP state back to Test-Logic-Reset */

static const uint8_t tap_reset[] = {TAP_CMD(5, 0b111111)};

/* TMS 1, TDI 1: shift one bit with the exit clock, TDI set */

static const uint8_t tap_write_exit[] = {TAP_CMD(1, 0b10000001)};

/* TMS 1, TDI 0: shift one bit with the exit clock, TDI clear */

static const uint8_t tap_read_exit[] = {TAP_CMD(1, 0b1)};

static const uint8_t zero_pad[10] = {0};

static struct ftdi_backend *backend = &ftdi_backend_ftdi;

static uint16_t clk_divisor = JTAG_CLK_DIVISOR_DEFAULT;


/* copy a pre-built command sequence into the buffer */

static void mpsse_cmd(struct jtag_buf *buf, const uint8_t *cmd, size_t cmd_len)
{
	memcpy(buf->data + buf->len, cmd, cmd_len);
	buf->len += cmd_len;
}


/* append one command byte */

static void mpsse_byte(struct jtag_buf *buf, uint8_t byte)
{
	buf->data[buf->len++] = byte;
}


/* append a CLK_TMS command: <clocks> TMS bits out, LSB first */

static void mpsse_tms(struct jtag_buf *buf, uint32_t clocks, uint8_t pattern)
{
	mpsse_byte(buf, MPSSE_CLK_TMS);
	mpsse_byte(buf, (uint8_t)(clocks - 1));
	mpsse_byte(buf, pattern);
}


/* append a CLK_BITS_OUT command: <bits> TDI bits out, LSB first */

static void mpsse_bits_out(struct jtag_buf *buf, uint32_t bits, uint8_t data)
{
	mpsse_byte(buf, MPSSE_CLK_BITS_OUT);
	mpsse_byte(buf, (uint8_t)(bits - 1));
	mpsse_byte(buf, data);
}


/* append a CLK_BITS_IN command: <bits> TDO bits in, LSB first */

static void mpsse_bits_in(struct jtag_buf *buf, uint32_t bits)
{
	mpsse_byte(buf, MPSSE_CLK_BITS_IN);
	mpsse_byte(buf, (uint8_t)(bits - 1));
	buf->send_immediate = true;
}


/* append a CLK_BITS_INOUT command: <bits> bits in, driving TDI from data */

static void mpsse_bits_inout(struct jtag_buf *buf, uint32_t bits, uint8_t data)
{
	mpsse_byte(buf, MPSSE_CLK_BITS_INOUT);
	mpsse_byte(buf, (uint8_t)(bits - 1));
	mpsse_byte(buf, data);
	buf->send_immediate = true;
}


/* append a CLK_BYTES_OUT command: <bytes> bytes out, LSB first */

static void mpsse_bytes_out(struct jtag_buf *buf, uint32_t bytes, const uint8_t *data)
{
	mpsse_byte(buf, MPSSE_CLK_BYTES_OUT);
	mpsse_byte(buf, (uint8_t)(bytes - 1));
	mpsse_byte(buf, 0);
	memcpy(buf->data + buf->len, data, bytes);
	buf->len += bytes;
}


/* append a CLK_BYTES_IN command: <bytes> bytes in, LSB first */

static void mpsse_bytes_in(struct jtag_buf *buf, uint32_t bytes)
{
	mpsse_byte(buf, MPSSE_CLK_BYTES_IN);
	mpsse_byte(buf, (uint8_t)(bytes - 1));
	mpsse_byte(buf, 0);
	buf->send_immediate = true;
}


/* append a CLK_IDLE command: <clocks> idle cycles */

static void mpsse_idle(struct jtag_buf *buf, uint32_t clocks)
{
	mpsse_byte(buf, MPSSE_CLK_IDLE);
	mpsse_byte(buf, (uint8_t)(clocks - 1));
}


/* append <clocks> idle clock cycles, eight at a time (the command clocks
 * at most eight bits)
 */

static void mpsse_hold(struct jtag_buf *buf, uint32_t clocks)
{
	while (clocks >= 8) {
		mpsse_idle(buf, 8);
		clocks -= 8;
	}

	if (clocks)
		mpsse_idle(buf, clocks);
}


/* append a DWORD as four bytes, the least significant byte first */

static void mpsse_dword_out(struct jtag_buf *buf, uint32_t dword)
{
	uint32_t le;


	le = cpu_to_le32(dword);
	mpsse_bytes_out(buf, 4, (uint8_t *)&le);
}


/* send the buffered commands and reset the position */

static jtag_status mpsse_flush(struct jtag_buf *buf)
{
	uint32_t sent;

	jtag_status status;


	/* close read batches with Send Immediate so the serialiser flushes
	 * the reply bytes without waiting for the latency timer
	 */
	if (buf->send_immediate)
		buf->data[buf->len++] = MPSSE_SEND_IMMEDIATE;

	status = backend->write(buf->data, buf->len, &sent);
	if (status != JTAG_STATUS_OK || sent != buf->len)
		return JTAG_STATUS_IO_ERROR;

	buf->len            = 0;
	buf->send_immediate = false;

	return JTAG_STATUS_OK;
}


/* collect <size> reply bytes. A backend read is a single attempt and
 * returns 0 bytes when the cable timed out, so the loop is bounded
 * instead of polling forever.
 */

static jtag_status read_reply(uint8_t *buf, uint32_t size, uint32_t *bytes_read)
{
	uint32_t got;
	uint32_t idx;
	uint32_t total;
	uint32_t retries;

	jtag_status status;


	total = 0;
	retries = 0;
	idx = 0;

	while (total < size) {
		status = backend->read(buf + idx, size - total, &got);
		if (status != JTAG_STATUS_OK)
			return status;

		if (got == 0) {
			if (++retries > JTAG_READ_REPLY_RETRIES)
				return JTAG_STATUS_IO_ERROR;

			continue;
		}

		total += got;
		idx   += got;
	}

	(*bytes_read) = total;

	return JTAG_STATUS_OK;
}


/* send the JTAG state machine back to Test-Logic-Reset */

static jtag_status jtag_reset(void)
{
	struct jtag_buf buf;


	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_cmd(&buf, tap_reset, sizeof(tap_reset));

	return mpsse_flush(&buf);
}


/* append the TAP path from Test-Logic-Reset to Shift-IR */

static void jtag_goto_shift_ir(struct jtag_buf *buf)
{
	mpsse_cmd(buf, tap_goto_shift_ir, sizeof(tap_goto_shift_ir));
}


/* append the 6-bit IR opcode and the exit clock out of Shift-IR */

static void jtag_shift_opcode(struct jtag_buf *buf, uint8_t opcode)
{
	mpsse_bits_out(buf, JTAG_IR_LENGTH - 1, opcode);
	mpsse_tms(buf, 1, (uint8_t)((opcode << 2) | 1));
}


/* append the TAP path from Exit1-IR to Shift-DR */

static void jtag_goto_shift_dr(struct jtag_buf *buf)
{
	mpsse_cmd(buf, tap_goto_shift_dr, sizeof(tap_goto_shift_dr));
}


/* append the TAP path from Exit1-DR to Shift-IR */

static void jtag_dr_to_shift_ir(struct jtag_buf *buf)
{
	mpsse_cmd(buf, tap_dr_to_shift_ir, sizeof(tap_dr_to_shift_ir));
}


/* append the AHB address, little-endian, as four 8-bit shifts */

static void jtag_clock_addr(struct jtag_buf *buf, uint32_t addr)
{
	mpsse_dword_out(buf, addr);
}


/* append Shift-IR, the DATA opcode and the return to the data register */

static void jtag_data_select(struct jtag_buf *buf)
{
	jtag_dr_to_shift_ir(buf);
	jtag_shift_opcode(buf, JTAG_OPCODE_DATA);
	jtag_goto_shift_dr(buf);
}


/* append the write command: the ADDR_COMM opcode in Shift-IR, then the
 * address, the transfer size and the write bit in the data register
 */

static void jtag_write_cmd(struct jtag_buf *buf, uint32_t addr, uint8_t rw_size)
{
	jtag_goto_shift_ir(buf);
	jtag_shift_opcode(buf, JTAG_OPCODE_ADDR_COMM);
	jtag_goto_shift_dr(buf);
	jtag_clock_addr(buf, addr);
	mpsse_bits_out(buf, 2, rw_size);
	mpsse_cmd(buf, tap_write_exit, sizeof(tap_write_exit));
}


/* append the read command: reset, the ADDR_COMM opcode in Shift-IR, a
 * clear fill in the data register, then the address, the transfer size
 * and the read bit, followed by the DATA opcode that leaves the TAP in
 * the data register for the read. The command/address register is
 * latched at Update-DR and the read settles there before the data
 * register is selected. The caller appends the four-byte read and
 * issues the write.
 */

static jtag_status jtag_send_read_addr_cmd(struct jtag_buf *buf, uint32_t addr)
{
	if (jtag_reset() != JTAG_STATUS_OK)
		return JTAG_STATUS_IO_ERROR;

	jtag_goto_shift_ir(buf);
	jtag_shift_opcode(buf, JTAG_OPCODE_ADDR_COMM);
	jtag_goto_shift_dr(buf);
	/* clear the 35-bit register of any previous command */
	mpsse_bytes_out(buf, 6, zero_pad);
	jtag_clock_addr(buf, addr);
	mpsse_bits_out(buf, 2, ADDR_COMM_SIZE_WORD);
	mpsse_cmd(buf, tap_read_exit, sizeof(tap_read_exit));
	/* latch the command/address register and hold the TAP idle for the
	 * AHB read to complete before the data register is shifted out
	 */
	mpsse_tms(buf, 1, 0b1);
	mpsse_hold(buf, JTAG_READ_SETTLE_CLOCKS);
	mpsse_cmd(buf, tap_update_to_shift_ir, sizeof(tap_update_to_shift_ir));
	jtag_shift_opcode(buf, JTAG_OPCODE_DATA);
	jtag_goto_shift_dr(buf);

	return JTAG_STATUS_OK;
}


/* append one data DWORD and the SEQ bit on the exit clock */

static void jtag_write_word(struct jtag_buf *buf, uint32_t data, bool seq)
{
	mpsse_dword_out(buf, data);

	if (seq)
		mpsse_cmd(buf, tap_write_exit, sizeof(tap_write_exit));
	else
		mpsse_cmd(buf, tap_read_exit, sizeof(tap_write_exit));
}


/* append the hop from Exit1-DR through Update-DR back to Shift-DR with a
 * settle gap after the update for the next access to complete
 */

static void jtag_update_dr_hold(struct jtag_buf *buf, uint32_t hold)
{
	mpsse_cmd(buf, tap_exit_update, sizeof(tap_exit_update));
	mpsse_hold(buf, hold);
	mpsse_cmd(buf, tap_update_to_shift_dr, sizeof(tap_update_to_shift_dr));
}


/* read one batch of up to MAX_SEQ_DWORDS DWORDs, the address
 * incrementing per word on the target
 */

static jtag_status jtag_ioread32_batch(uint32_t addr, uint32_t *data, uint16_t size)
{
	uint32_t got;
	uint32_t word;

	size_t i;

	jtag_status status;

	struct jtag_buf buf;


	if (!data || size > MAX_SEQ_DWORDS)
		return JTAG_STATUS_INVALID_PARAMETER;

	buf.len            = 0;
	buf.send_immediate = false;

	if (jtag_send_read_addr_cmd(&buf, addr) != JTAG_STATUS_OK)
		return JTAG_STATUS_IO_ERROR;

	/* the first read clocks right behind the command and its hop
	 * closes the batch, keeping the settle gap between the hop and
	 * the next word's read which opens the following batch
	 */
	mpsse_bytes_in(&buf, 4);
	jtag_update_dr_hold(&buf, JTAG_READ_SETTLE_CLOCKS);

	for (i = 0; i < size; i++) {
		if (mpsse_flush(&buf) != JTAG_STATUS_OK) {
			fprintf(stderr, "Error while shifting out read data\n");

			return JTAG_STATUS_IO_ERROR;
		}

		status = read_reply((uint8_t *)&word, 4, &got);
		if (status != JTAG_STATUS_OK || got != 4) {
			fprintf(stderr, "Error while reading the data register\n");

			return JTAG_STATUS_IO_ERROR;
		}

		data[i] = le32_to_cpu(word);

		if (i < size - 1) {
			mpsse_bytes_in(&buf, 4);
			jtag_update_dr_hold(&buf, JTAG_READ_SETTLE_CLOCKS);
		}
	}

	return JTAG_STATUS_OK;
}


/* incremental read of <size> DWORDs, the address incrementing per word;
 * transfers larger than MAX_SEQ_DWORDS are split into batches
 */

static void jtag_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)jtag_ioread32_inc_status(start_addr, data, size);
}


/* write one batch of up to MAX_SEQ_DWORDS DWORDs, every word with the
 * SEQ bit set
 */

static jtag_status jtag_iowrite32_batch(uint32_t addr, uint32_t *data, uint16_t size)
{
	size_t i;

	struct jtag_buf buf;


	if (!data || size > MAX_SEQ_DWORDS)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (jtag_reset() != JTAG_STATUS_OK)
		return JTAG_STATUS_IO_ERROR;

	buf.len            = 0;
	buf.send_immediate = false;
	jtag_write_cmd(&buf, addr, ADDR_COMM_SIZE_WORD);
	jtag_data_select(&buf);

	for (i = 0; i < size; i++) {
		jtag_write_word(&buf, data[i], true);

		/* loop around through Update-DR for the next word */
		if (i < size - 1)
			jtag_goto_shift_dr(&buf);
	}

	/* the cable runs the buffered commands in order, so the batch is
	 * handed over as one burst and the words do not each need a
	 * transfer of their own
	 */
	if (mpsse_flush(&buf) != JTAG_STATUS_OK) {
		fprintf(stderr, "Communication error with JTAG device\n");

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


/* incremental write of <size> DWORDs, every word with the SEQ bit set;
 * transfers larger than MAX_SEQ_DWORDS are split into batches
 */

static void jtag_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)jtag_iowrite32_inc_status(start_addr, data, size);
}


/* append the clock mode bytes: 60 MHz master clock, no 3-phase clocking */

static void mpsse_mode_config(struct jtag_buf *buf)
{
	mpsse_byte(buf, MPSSE_DISABLE_DIV5);
	mpsse_byte(buf, MPSSE_DISABLE_ADAPTIVE);
	mpsse_byte(buf, MPSSE_DISABLE_3PHASE);
}


/* append the TCK clock divisor: TCK = 60 MHz / ((1 + divisor) * 2) */

static void mpsse_clock_divisor(struct jtag_buf *buf, uint16_t divisor)
{
	uint16_t le;

	uint8_t bytes[2];


	le = cpu_to_le16(divisor);
	memcpy(bytes, &le, sizeof(bytes));

	mpsse_byte(buf, MPSSE_SET_CLK_DIVISOR);
	mpsse_byte(buf, bytes[0]);
	mpsse_byte(buf, bytes[1]);
}


/* append the ADBUS0-7 pin state and direction command */

static void mpsse_adbus_pins(struct jtag_buf *buf, uint8_t value, uint8_t dir)
{
	mpsse_byte(buf, MPSSE_SET_DATA_LOW);
	mpsse_byte(buf, value);
	mpsse_byte(buf, dir);
}


/* append the ACBUS0-7 pin state and direction command */

static void mpsse_acbus_pins(struct jtag_buf *buf, uint8_t value, uint8_t dir)
{
	mpsse_byte(buf, MPSSE_SET_DATA_HIGH);
	mpsse_byte(buf, value);
	mpsse_byte(buf, dir);
}


static jtag_status jtag_init_mpsse(void)
{
	struct jtag_buf buf;


	/* use the 60 MHz master clock, without adaptive or 3-phase clocking */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_mode_config(&buf);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		goto config_error;

	/* set the TCK frequency:
	 * TCK = 60 MHz / ((1 + [(1 + 0xValueH*256) OR 0xValueL]) * 2)
	 */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_clock_divisor(&buf, clk_divisor);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		goto config_error;

	/* ADBUS0-7: TCK and TDI outputs low, TMS output high, the rest
	 * inputs (TDO is an input).
	 */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_adbus_pins(&buf, 0b00001000, 0b00001011);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		goto config_error;

	/* ACBUS0-7: all inputs */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_acbus_pins(&buf, 0x00, 0x00);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		goto config_error;

	return JTAG_STATUS_OK;

config_error:
	fprintf(stderr, "Failed to configure the MPSSE\n");
	backend->close();

	return JTAG_STATUS_IO_ERROR;
}


static jtag_status verify_jtag_chain(void)
{
	uint8_t irl;
	uint8_t dr_addr;
	uint8_t dr_data;
	uint8_t jtag_count;

	uint32_t id;


	jtag_count = get_JTAG_count();
	if (jtag_count == 0) {
		fprintf(stderr, "No devices found on the JTAG chain.\n");

		return JTAG_STATUS_IO_ERROR;
	}

	if (jtag_count > 1) {
		fprintf(stderr, "More than one device found on the JTAG chain. "
			"uviemon can only interface a single device "
			"at a time.\n");

		return JTAG_STATUS_IO_ERROR;
	}

	id = read_idcode();

	irl = scan_IR_length();
	/* must be a 6-bit IR, everything is hard-coded for it */
	if (irl != JTAG_IR_LENGTH) {
		fprintf(stderr, "IR length is %d bits, " "but uviemon requires 6 bits.\n", irl);

		return JTAG_STATUS_IO_ERROR;
	}

	dr_data = scan_DR_length(JTAG_OPCODE_DATA);
	/* must be a 33-bit DR, everything is hard-coded for it */
	if (dr_data != JTAG_DR_DATA_BITS) {
		fprintf(stderr, "Data register length is %d bits, "
			"but uviemon requires 33 bits.\n", dr_data);

		return JTAG_STATUS_IO_ERROR;
	}

	dr_addr = scan_DR_length(JTAG_OPCODE_ADDR_COMM);
	/* must be a 35-bit DR, everything is hard-coded for it */
	if (dr_addr != JTAG_DR_ADDR_COMM_BITS) {
		fprintf(stderr, "Command/Address register length is %d bits, "
			"but uviemon requires 35 bits.\n", dr_addr);

		return JTAG_STATUS_IO_ERROR;
	}

	printf("Number of JTAG devices on the chain: %d\n", jtag_count);
	printf("Device IDCODE: %#010x\n", id);
	printf("IR length: %d bits\n", irl);
	printf("Data register length: %#010x, %d bits\n", JTAG_OPCODE_DATA, dr_data);
	printf("Command/Address register length: %#010x, %d bits\n",
	       JTAG_OPCODE_ADDR_COMM, dr_addr);

	return JTAG_STATUS_OK;
}


/**
 * @brief select the transport backend to use
 *  @param new_backend: the backend to activate
 */

void backend_set(struct ftdi_backend *new_backend)
{
	backend = new_backend;
}


/**
 * @brief return the active transport backend
 *  @return the active backend
 */

struct ftdi_backend *backend_get(void)
{
	return backend;
}


/**
 * @brief look up a backend by its command line name
 *  @param name: the backend name ("ftdi" or "d2xx")
 *  @return the matching backend, NULL if unknown
 */

struct ftdi_backend *backend_by_name(const char *name)
{
#ifdef UVIEMON_D2XX
	if (strcmp(name, "d2xx") == 0)
		return &ftdi_backend_d2xx;
#endif

	if (strcmp(name, "ftdi") == 0)
		return &ftdi_backend_ftdi;

	return NULL;
}


/**
 * @brief set the MPSSE TCK clock divisor, taken when the device is opened
 *  @param divisor: the divisor, TCK = 60 MHz / (2 * (1 + divisor))
 */

void jtag_set_clock_divisor(uint16_t divisor)
{
	clk_divisor = divisor;
}


/**
 * @brief open and configure the JTAG device
 *  @param index: index of the FTDI cable to use
 *  @return JTAG_STATUS_OK on success
 */

jtag_status jtag_open_device(uint32_t index)
{
	jtag_status status;


	status = backend->open(index);
	if (status != JTAG_STATUS_OK)
		return status;

	printf("Configuring MPSSE... ");

	status = backend->sync();
	if (status != JTAG_STATUS_OK) {
		fprintf(stderr, "Could not sync the MPSSE\n");
		backend->close();

		return status;
	}

	if (jtag_init_mpsse() != JTAG_STATUS_OK) {
		fprintf(stderr, "Could not initialize MPSSE mode\n");

		return JTAG_STATUS_IO_ERROR;
	}

	printf("done.\n");

	if (jtag_reset() != JTAG_STATUS_OK)
		goto open_error;

	if (verify_jtag_chain() != JTAG_STATUS_OK)
		goto open_error;

	return JTAG_STATUS_OK;

open_error:
	/* restore the cable to its default bit mode before giving up */
	backend->close();

	return JTAG_STATUS_IO_ERROR;
}


/**
 * @brief close the JTAG device
 */

void jtag_close_device(void)
{
	backend->close();

	printf("Closing the JTAG connection.\n");
}


/**
 * @brief read the device IDCODE register
 *  @return the 32-bit IDCODE, 0 on failure
 */

uint32_t read_idcode(void)
{
	uint32_t id;
	uint32_t got;

	jtag_status status;

	struct jtag_buf buf;


	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	/* TMS 10100: TLR, RTI, Select-DR, Capture-DR, Shift-DR; the
	 * IDCODE instruction is the default after reset
	 */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_tms(&buf, 5, 0b00101);
	mpsse_bytes_in(&buf, 4);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		return 0;

	status = read_reply((uint8_t *)&id, 4, &got);
	if (status != JTAG_STATUS_OK || got != 4)
		return 0;

	/* the first byte out is the least significant one */
	id = le32_to_cpu(id);

	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	return id;
}


/**
 * @brief count the devices on the JTAG chain
 *  @return the device count, 0 when none or on error
 */

uint8_t get_JTAG_count(void)
{
	uint32_t got;
	uint32_t count;

	size_t i;

	jtag_status status;

	struct jtag_buf buf;

	uint8_t in[4];


	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	/* 8 ones into the IR, the last bit exits Shift-IR, then Shift-DR */
	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_cmd(&buf, tap_goto_shift_ir, sizeof(tap_goto_shift_ir));
	mpsse_bits_out(&buf, 7, 0xFF);
	mpsse_tms(&buf, 1, 0b10000011);
	mpsse_cmd(&buf, tap_goto_shift_dr, sizeof(tap_goto_shift_dr));
	/* zero-fill the bypass chain, one byte at a time */
	for (i = 0; i < 10; i++)
		mpsse_bits_out(&buf, 8, 0x00);
	mpsse_bits_in(&buf, 8);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		return 0;

	/* flush the reply of the read-back fill */
	status = read_reply(in, 1, &got);
	if (status != JTAG_STATUS_OK || got != 1)
		return 0;

	count = 0;

	for (i = 0; i < JTAG_SCAN_BITS; i++) {
		mpsse_bits_inout(&buf, 1, 0xFF);

		if (mpsse_flush(&buf) != JTAG_STATUS_OK)
			return 0;

		status = read_reply(in, 1, &got);
		if (status != JTAG_STATUS_OK || got != 1)
			return 0;

		if (in[0] != 0x00) {
			count = i;
			break;
		}
	}

	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	return (uint8_t)count;
}


/**
 * @brief measure the instruction register length
 *  @return the IR length in bits, 0 on failure
 */

uint8_t scan_IR_length(void)
{
	uint32_t got;
	uint32_t length;

	size_t i;

	jtag_status status;

	struct jtag_buf buf;

	uint8_t in[4];


	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_cmd(&buf, tap_goto_shift_ir, sizeof(tap_goto_shift_ir));
	mpsse_bits_out(&buf, 8, 0x00);
	mpsse_bits_in(&buf, 8);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		return 0;

	/* flush the reply of the read-back fill */
	status = read_reply(in, 1, &got);
	if (status != JTAG_STATUS_OK || got != 1)
		return 0;

	length = 0;

	for (i = 0; i < JTAG_SCAN_BITS; i++) {
		mpsse_bits_inout(&buf, 1, 0xFF);

		if (mpsse_flush(&buf) != JTAG_STATUS_OK)
			return 0;

		status = read_reply(in, 1, &got);
		if (status != JTAG_STATUS_OK || got != 1)
			return 0;

		if (in[0] != 0x00) {
			length = i;
			break;
		}
	}

	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	return (uint8_t)length;
}


/**
 * @brief measure the data register length of one instruction
 *  @param opcode: the instruction to select
 *  @return the DR length in bits, 0 when none or on error
 */

uint8_t scan_DR_length(uint8_t opcode)
{
	uint32_t got;
	uint32_t length;

	size_t i;

	jtag_status status;

	struct jtag_buf buf;

	uint8_t in[4];


	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	buf.len            = 0;
	buf.send_immediate = false;
	mpsse_cmd(&buf, tap_goto_shift_ir, sizeof(tap_goto_shift_ir));
	mpsse_bits_out(&buf, JTAG_IR_LENGTH - 1, opcode);
	mpsse_tms(&buf, 1, (uint8_t)((opcode << 2) | 1));
	mpsse_cmd(&buf, tap_goto_shift_dr, sizeof(tap_goto_shift_dr));
	/* zero-fill the selected register with a byte of zeros */
	mpsse_bytes_out(&buf, 10, zero_pad);
	mpsse_bits_in(&buf, 8);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		return 0;

	/* flush the reply of the read-back fill */
	status = read_reply(in, 1, &got);
	if (status != JTAG_STATUS_OK || got != 1)
		return 0;

	length = 0;

	for (i = 0; i < JTAG_SCAN_BITS; i++) {
		mpsse_bits_inout(&buf, 1, 0xFF);

		if (mpsse_flush(&buf) != JTAG_STATUS_OK)
			return 0;

		status = read_reply(in, 1, &got);
		if (status != JTAG_STATUS_OK || got != 1)
			return 0;

		if (in[0] != 0x00) {
			length = i;
			break;
		}
	}

	if (jtag_reset() != JTAG_STATUS_OK)
		return 0;

	return (uint8_t)length;
}


/**
 * @brief list the instructions that carry a nonzero data register
 *  @param max_ir_length: upper bound of the opcode sweep, capped at 8 bits
 */

void scan_instruction_codes(uint8_t max_ir_length)
{
	uint32_t i;
	uint32_t found;
	uint32_t length;
	uint32_t max_opcode;


	printf("Scanning for IR opcodes that return a non-zero DR length. "
		"This might take a while...\n");

	if (max_ir_length > 8)
		max_ir_length = 8;

	max_opcode = (1u << max_ir_length) - 1;

	found = 0;

	for (i = 0; i <= max_opcode; i++) {
		length = scan_DR_length((uint8_t)i);
		if (length != 0) {
			printf("- DR length for address %#010x: %d bits\n", i, length);
			found++;
		}
	}

	printf("Scan complete: found %d instructions.\n", found);
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @return the word read, 0 on failure
 */

uint32_t jtag_ioread32(uint32_t addr)
{
	uint32_t data;


	if (jtag_ioread32_status(addr, &data) != JTAG_STATUS_OK)
		return 0;

	return data;
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @param data: the output word
 *  @return JTAG_STATUS_OK on success
 */

jtag_status jtag_ioread32_status(uint32_t addr, uint32_t *data)
{
	uint32_t got;
	uint32_t word;

	jtag_status status;

	struct jtag_buf buf;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	buf.len            = 0;
	buf.send_immediate = false;

	status = jtag_send_read_addr_cmd(&buf, addr);
	if (status != JTAG_STATUS_OK)
		return status;

	/* clock out the read command and the four data bytes in one go */
	mpsse_bytes_in(&buf, 4);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK)
		return JTAG_STATUS_IO_ERROR;

	status = read_reply((uint8_t *)&word, 4, &got);
	if (status != JTAG_STATUS_OK || got != 4)
		return JTAG_STATUS_IO_ERROR;

	/* the first byte out is the least significant one */
	(*data) = le32_to_cpu(word);

	return JTAG_STATUS_OK;
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 */

void jtag_iowrite32(uint32_t addr, uint32_t data)
{
	(void)jtag_iowrite32_status(addr, data);
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status jtag_iowrite32_status(uint32_t addr, uint32_t data)
{
	jtag_status status;

	struct jtag_buf buf;


	status = jtag_reset();
	if (status != JTAG_STATUS_OK)
		return status;

	buf.len            = 0;
	buf.send_immediate = false;
	jtag_write_cmd(&buf, addr, ADDR_COMM_SIZE_WORD);
	jtag_data_select(&buf);
	mpsse_dword_out(&buf, data);
	/* shift the SEQ bit clear and exit Shift-DR */
	mpsse_tms(&buf, 1, 0b1);

	if (mpsse_flush(&buf) != JTAG_STATUS_OK) {
		fprintf(stderr, "Communication error with JTAG device\n");

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 *  @return JTAG_STATUS_OK on success
 */

jtag_status jtag_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t batch;
	uint16_t page_left;

	uint32_t addr;

	jtag_status status;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	addr = start_addr;

	while (size) {
		page_left = (0x400 - (addr & 0x3FF)) / 4;

		if (size > MAX_SEQ_DWORDS)
			batch = MAX_SEQ_DWORDS;
		else
			batch = size;

		if (batch > page_left)
			batch = page_left;

		status = jtag_ioread32_batch(addr, data, batch);
		if (status != JTAG_STATUS_OK)
			return status;

		data += batch;
		addr += batch * 4;
		size -= batch;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status jtag_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t batch;
	uint16_t page_left;

	uint32_t addr;

	jtag_status status;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	addr = start_addr;

	while (size) {
		page_left = (0x400 - (addr & 0x3FF)) / 4;

		if (size > MAX_SEQ_DWORDS)
			batch = MAX_SEQ_DWORDS;
		else
			batch = size;

		if (batch > page_left)
			batch = page_left;

		status = jtag_iowrite32_batch(addr, data, batch);
		if (status != JTAG_STATUS_OK)
			return status;

		data += batch;
		addr += batch * 4;
		size -= batch;
	}

	return JTAG_STATUS_OK;
}


struct debug_interface jtag_debug_interface = {
	"jtag",
	jtag_open_device,
	jtag_close_device,
	jtag_ioread32,
	jtag_iowrite32,
	jtag_ioread32_inc,
	jtag_iowrite32_inc,
	jtag_ioread32_status,
	jtag_iowrite32_status,
	jtag_ioread32_inc_status,
	jtag_iowrite32_inc_status,
};
