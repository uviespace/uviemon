/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    rmap_backend.c
 *
 * @brief RMAP-via-GRESB debug interface backend
 *
 * The RMAP backend replaces the JTAG transport of the debug interface:
 * every DSU access is turned into a single RMAP transaction against a
 * GRESB-capable endpoint: the spw_bridge daemon's data port, or a
 * hardware GRESB device wired to the target's SpaceWire link.
 *
 * The endpoint protocol (src/{rmap,gresb}.{c,h}, daemon in
 * references/spw_bridge, run with -G) frames one raw SpaceWire packet
 * per GRESB host-data packet:
 * a 4-byte header whose bytes 1-3 hold the 24-bit big-endian payload
 * size, followed by the payload itself. The payload of a transmit frame
 * is one complete RMAP command; the daemon strips the header, sends the
 * command on the link and wraps every SpaceWire packet it receives into
 * the same frame for all connected peers, so a single TCP connection
 * carries both directions.
 *
 * Reads use RMAP read-address-incrementing (0x3) and writes use
 * write-address-incrementing with reply (0xb): every transaction gets
 * exactly one reply whose header/data CRC and status are verified (the
 * rmap_pkt_from_buffer helper copies but does not verify the CRCs, so
 * the reply is checked manually here). The reply forms are used so that
 * a corrupted or refused access is reported and not silently passed.
 *
 * All access is 32-bit physical: the RMAP address field is the physical
 * AMBA address and each DWORD travels as four big-endian bytes on the
 * wire, matching the byte-lane convention of the target core.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <byteorder.h>
#include <gresb.h>
#include <rmap.h>
#include <rmap_backend.h>


#define RMAP_BACKEND_TARGET_ADDR	0xfe

#define RMAP_BACKEND_SRC_ADDR		0x20

#define RMAP_BACKEND_KEY		0x00

/* RMAP command header without path or reply path: 15 bytes + CRC byte */
#define RMAP_BACKEND_CMD_HDR		15

/* transaction chunk bound: the GR712RC/GR740 RMAP targets impose no
 * size limit short of the protocol itself (24-bit data length, 16 MiB),
 * but 32 KiB per chunk is a prudent bound for the link; the RMAP and
 * GRESB frame lengths stay well within all of their 24-bit limits
 */
#define RMAP_BACKEND_MAX_DWORDS		8192

#define RMAP_BACKEND_MAX_CMD		(RMAP_BACKEND_CMD_HDR + 1 + RMAP_BACKEND_MAX_DWORDS * 4 + 1)

#define RMAP_BACKEND_MAX_REPLY		(12 + RMAP_BACKEND_MAX_DWORDS * 4 + 1)

/* other peers on the shared link produce frames this backend must skip */
#define RMAP_BACKEND_MAX_SKIP		16

#define RMAP_BACKEND_RECV_TIMEOUT_S	10

static char rmap_host[512];
static uint16_t rmap_port;
static int rmap_fd = -1;
static uint16_t rmap_tr_id;


/* send an exact number of bytes, retrying on interrupts */

static int send_all(int fd, const uint8_t *buf, size_t n)
{
	ssize_t r;


	while (n) {
		r = send(fd, buf, n, 0);
		if (r < 0) {
			if (errno == EINTR)
				continue;

			return -1;
		}

		n   -= (size_t)r;
		buf += r;
	}

	return 0;
}


/* receive an exact number of bytes; the socket receive timeout bounds
 * a stalled link
 */

static int recv_exact(int fd, uint8_t *buf, size_t n)
{
	size_t got;

	ssize_t r;


	got = 0;

	while (got < n) {
		r = recv(fd, buf + got, n - got, 0);
		if (r <= 0)
			return -1;

		got += (size_t)r;
	}

	return (int)got;
}


/* DSU words are big-endian in the target memory: the byte at the word
 * address is the most significant one, so every DWORD travels as four
 * big-endian bytes of RMAP data on the wire
 */

static void dwords_to_bytes(const uint32_t *words, uint8_t *bytes, uint16_t n)
{
	uint16_t i;


	for (i = 0; i < n; i++) {
		uint32_t word;


		word = cpu_to_be32(words[i]);

		memcpy(bytes + i * 4, &word, sizeof(word));
	}
}


static void bytes_to_dwords(const uint8_t *bytes, uint32_t *words, uint16_t n)
{
	uint16_t i;


	for (i = 0; i < n; i++) {
		memcpy(&words[i], bytes + i * 4, sizeof(words[i]));
		words[i] = be32_to_cpu(words[i]);
	}
}


/* the data length field of a GRESB frame is the 24-bit big-endian size
 * in bytes 1-3 of the 4-byte header in both directions
 */

static uint32_t frame_get_size(const uint8_t *hdr)
{
	uint32_t size;


	size = ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];

	return size;
}


/* verify one RMAP reply against the command it answers: reply header
 * fields, status and CRCs; read replies additionally return the data
 * length announced in the header
 *
 * a write reply is 7 header bytes (the header CRC byte is optional in
 * the decoder convention, verify it when present), a read reply is
 * <11-byte header><hdr crc><data><data crc>
 */

static int rmap_parse_reply(const uint8_t *rep, size_t len, uint8_t cmd, uint32_t *rd_len)
{
	uint8_t crc;

	uint32_t dlen;


	if (len < RMAP_HDR_MIN_SIZE_WRITE_REP)
		return -1;

	/* the reply is addressed to the initiator and originates from
	 * the target, i.e. the command's source and destination swap
	 */
	if (rep[RMAP_DEST_ADDRESS] != RMAP_BACKEND_SRC_ADDR)
		return -1;

	if (rep[RMAP_PROTOCOL_ID_OFFSET] != RMAP_PROTOCOL_ID)
		return -1;

	/* a reply has the command/reply bit clear and repeats the code */
	if ((rep[RMAP_INSTRUCTION] >> 6) & 1)
		return -1;

	if (((rep[RMAP_INSTRUCTION] >> 2) & 0xf) != (cmd & 0xf))
		return -1;

	if (rep[RMAP_SRC_ADDR] != RMAP_BACKEND_TARGET_ADDR)
		return -1;

	if (rep[RMAP_REPLY_STATUS] != RMAP_STATUS_SUCCESS)
		return -1;

	if (cmd & RMAP_CMD_BIT_WRITE) {
		if (len >= RMAP_HDR_MIN_SIZE_WRITE_REP + 1) {
			crc = rmap_crc8(rep, RMAP_HDR_MIN_SIZE_WRITE_REP);
			if (crc != rep[RMAP_HDR_MIN_SIZE_WRITE_REP])
				return -1;
		}

		return 0;
	}

	if (len < RMAP_HDR_MIN_SIZE_READ_REP + 1)
		return -1;

	crc = rmap_crc8(rep, RMAP_HDR_MIN_SIZE_READ_REP);
	if (crc != rep[RMAP_HDR_MIN_SIZE_READ_REP])
		return -1;

	dlen = ((uint32_t)rep[RMAP_DATALEN_BYTE0] << 16) |
	       ((uint32_t)rep[RMAP_DATALEN_BYTE1] << 8) |
		(uint32_t)rep[RMAP_DATALEN_BYTE2];
	if (len < RMAP_DATA_START + dlen + 1)
		return -1;

	crc = rmap_crc8(rep + RMAP_DATA_START, dlen);
	if (crc != rep[RMAP_DATA_START + dlen])
		return -1;

	(*rd_len) = dlen;

	return 0;
}


/* perform one RMAP transaction: build the command frame, send it and
 * collect the matching reply; frames of other transactions on the
 * shared broadcast link are skipped, boundedly
 *
 * a read command fills <result> with <dwords> data words, a write
 * command transmits <dwords> data words from <data>
 */

static int rmap_transact(uint8_t cmd, uint32_t addr, const uint32_t *data, uint32_t *result, uint16_t dwords)
{
	int ret;
	int spw_len;

	uint16_t skip;
	uint16_t tr_id;

	uint32_t rd_len;
	uint32_t rep_len;

	size_t fsize;

	struct host_to_gresb_pkt *gresb;

	struct rmap_pkt *pkt;

	uint8_t fhdr[4];
	uint8_t reply[RMAP_BACKEND_MAX_REPLY];
	uint8_t rmap_pkt[RMAP_BACKEND_MAX_CMD];


	tr_id = rmap_tr_id++;

	pkt = rmap_create_packet();
	if (!pkt)
		return -1;

	rmap_set_dst(pkt, RMAP_BACKEND_TARGET_ADDR);
	rmap_set_src(pkt, RMAP_BACKEND_SRC_ADDR);
	rmap_set_key(pkt, RMAP_BACKEND_KEY);
	rmap_set_tr_id(pkt, tr_id);
	rmap_set_data_addr(pkt, addr);
	rmap_set_cmd(pkt, cmd);
	rmap_set_data_len(pkt, (size_t)dwords * 4);

	ret = rmap_build_hdr(pkt, rmap_pkt);
	rmap_erase_packet(pkt);

	if (ret != RMAP_BACKEND_CMD_HDR)
		return -1;

	/* the builder stops short of the header CRC, append it */
	rmap_pkt[RMAP_BACKEND_CMD_HDR] = rmap_crc8(rmap_pkt, RMAP_BACKEND_CMD_HDR);

	spw_len = RMAP_BACKEND_CMD_HDR + 1;

	if (cmd & RMAP_CMD_BIT_WRITE) {
		dwords_to_bytes(data, rmap_pkt + spw_len, dwords);
		rmap_pkt[spw_len + dwords * 4] = rmap_crc8(rmap_pkt + spw_len, dwords * 4);
		spw_len += dwords * 4 + 1;
	}

	gresb = (struct host_to_gresb_pkt *)gresb_create_host_data_pkt(rmap_pkt, (size_t)spw_len);
	if (!gresb)
		return -1;

	fsize = gresb_get_host_data_pkt_size((uint8_t *)gresb);
	ret = send_all(rmap_fd, (const uint8_t *)gresb, fsize);
	gresb_destroy_host_data_pkt(gresb);

	if (ret)
		return -1;

	skip = 0;

	while (1) {
		if (recv_exact(rmap_fd, fhdr, 4) != 4)
			return -1;

		/* real GRESB equipment marks truncated/EEOP frames in the
		 * two least significant bits of the first byte; the
		 * daemon sends host-data frames (protocol byte 0)
		 */
		if (fhdr[0] & 0x3)
			return -1;

		rep_len = frame_get_size(fhdr);
		if (rep_len < RMAP_HDR_MIN_SIZE_WRITE_REP || rep_len > RMAP_BACKEND_MAX_REPLY)
			return -1;

		ret = recv_exact(rmap_fd, reply, (size_t)rep_len);
		if (ret != (int)rep_len)
			return -1;

		if (reply[RMAP_PROTOCOL_ID_OFFSET] != RMAP_PROTOCOL_ID)
			return -1;

		/* frames of other transactions on the shared link (the
		 * daemon broadcasts every SpW packet to all peers) are
		 * skipped, boundedly
		 */
		if ((((uint16_t)reply[RMAP_TRANS_ID_BYTE0] << 8) |
		     (uint16_t)reply[RMAP_TRANS_ID_BYTE1]) != tr_id) {
			if (++skip > RMAP_BACKEND_MAX_SKIP)
				return -1;

			continue;
		}

		break;
	}

	rd_len = 0;

	if (rmap_parse_reply(reply, (size_t)rep_len, cmd, &rd_len) != 0)
		return -1;

	if (!(cmd & RMAP_CMD_BIT_WRITE)) {
		if (rd_len != (uint32_t)dwords * 4)
			return -1;

		bytes_to_dwords(reply + RMAP_DATA_START, result, dwords);
	}

	return 0;
}


/**
 * @brief open the RMAP backend connection
 *  @param index: interface cable index, not meaningful for TCP
 *  @return JTAG_STATUS_OK on success
 */

jtag_status rmap_open(uint32_t index)
{
	int fd;
	int ret;

	struct addrinfo hints;

	struct timeval tv;

	struct addrinfo *ai;
	struct addrinfo *res;

	char portstr[6];


	(void)index;

	if (rmap_fd >= 0)
		close(rmap_fd);

	printf("Connecting to RMAP host %s:%u...\n", rmap_host, (uint32_t)rmap_port);

	memset(&hints, 0, sizeof(hints));
	hints.ai_family   = AF_INET;
	hints.ai_socktype = SOCK_STREAM;

	snprintf(portstr, sizeof(portstr), "%u", (uint32_t)rmap_port);

	ret = getaddrinfo(rmap_host, portstr, &hints, &res);
	if (ret) {
		fprintf(stderr, "Could not resolve RMAP host '%s': %s\n",
			rmap_host, gai_strerror(ret));

		return JTAG_STATUS_IO_ERROR;
	}

	fd = -1;
	for (ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0)
			continue;

		ret = connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (ret == 0)
			break;

		close(fd);
		fd = -1;
	}

	freeaddrinfo(res);

	if (fd < 0) {
		fprintf(stderr, "Could not connect to RMAP host %s:%u.\n",
			rmap_host, (uint32_t)rmap_port);

		return JTAG_STATUS_IO_ERROR;
	}

	rmap_fd = fd;

	tv.tv_sec  = RMAP_BACKEND_RECV_TIMEOUT_S;
	tv.tv_usec = 0;

	if (setsockopt(rmap_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)))
		perror("setsockopt(SO_RCVTIMEO)");

	rmap_tr_id = 0;

	printf("Connected.\n");

	return JTAG_STATUS_OK;
}


/**
 * @brief configure the RMAP backend connect target
 *  @param host: host name or address of the GRESB endpoint
 *  @param port: data port of the endpoint
 */

void rmap_backend_configure(const char *host, uint16_t port)
{
	if (!host || !host[0])
		host = RMAP_BACKEND_DEFAULT_HOST;

	snprintf(rmap_host, sizeof(rmap_host), "%s", host);
	rmap_port = port;
}


/**
 * @brief close the RMAP backend connection
 */

void rmap_close(void)
{
	if (rmap_fd >= 0) {
		close(rmap_fd);
		rmap_fd = -1;
	}
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @return the word read, 0 on communication failure
 */

uint32_t rmap_ioread32(uint32_t addr)
{
	uint32_t word;


	if (rmap_ioread32_status(addr, &word) != JTAG_STATUS_OK)
		word = 0;

	return word;
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @param data: the output word
 *  @return JTAG_STATUS_OK on success
 */

jtag_status rmap_ioread32_status(uint32_t addr, uint32_t *data)
{
	uint32_t word;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (rmap_transact(RMAP_READ_ADDR_INC, addr, NULL, &word, 1) != 0)
		return JTAG_STATUS_IO_ERROR;

	(*data) = word;

	return JTAG_STATUS_OK;
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 */

void rmap_iowrite32(uint32_t addr, uint32_t data)
{
	(void)rmap_iowrite32_status(addr, data);
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status rmap_iowrite32_status(uint32_t addr, uint32_t data)
{
	if (rmap_transact(RMAP_WRITE_ADDR_INC_REPLY, addr, &data, NULL, 1) != 0)
		return JTAG_STATUS_IO_ERROR;

	return JTAG_STATUS_OK;
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param startAddr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 */

void rmap_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)rmap_ioread32_inc_status(start_addr, data, size);
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 *  @return JTAG_STATUS_OK on success
 */

jtag_status rmap_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t chunk;

	uint32_t addr;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	addr = start_addr;

	while (size) {
		if (size > RMAP_BACKEND_MAX_DWORDS)
			chunk = RMAP_BACKEND_MAX_DWORDS;
		else
			chunk = size;

		if (rmap_transact(RMAP_READ_ADDR_INC, addr, NULL, data, chunk) != 0)
			return JTAG_STATUS_IO_ERROR;

		addr += (uint32_t)chunk * 4;
		data += chunk;
		size -= chunk;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param startAddr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 */

void rmap_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)rmap_iowrite32_inc_status(start_addr, data, size);
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status rmap_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t chunk;

	uint32_t addr;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	addr = start_addr;

	while (size) {
		if (size > RMAP_BACKEND_MAX_DWORDS)
			chunk = RMAP_BACKEND_MAX_DWORDS;
		else
			chunk = size;

		if (rmap_transact(RMAP_WRITE_ADDR_INC_REPLY, addr, data, NULL, chunk) != 0)
			return JTAG_STATUS_IO_ERROR;

		addr += (uint32_t)chunk * 4;
		data += chunk;
		size -= chunk;
	}

	return JTAG_STATUS_OK;
}


struct debug_interface rmap_debug_interface = {
	"rmap",
	rmap_open,
	rmap_close,
	rmap_ioread32,
	rmap_iowrite32,
	rmap_ioread32_inc,
	rmap_iowrite32_inc,
	rmap_ioread32_status,
	rmap_iowrite32_status,
	rmap_ioread32_inc_status,
	rmap_iowrite32_inc_status,
};
