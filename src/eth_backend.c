/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    eth_backend.c
 *
 * @brief EDCL-via-Ethernet debug interface backend
 *
 * The Ethernet backend replaces the JTAG transport of the debug
 * interface: every DSU access is turned into one EDCL transaction
 * against a GRETH/GRETH_GBIT core with the EDCL enabled. The socket is a
 * plain unconnected UDP socket: the EDCL ignores the UDP destination
 * port and returns the reply to the source port of the request
 * (GR740 14.6.2), so an ephemeral source port is enough for the replies
 * to come back.
 *
 * The EDCL application layer carries, after the UDP header, a 2-byte
 * offset, a 4-byte control word, a 4-byte address and the data. The
 * control word holds a 14-bit sequence number, a 1-bit R/W (reply:
 * ACK/NAK), a 10-bit byte length and 7 unused bits. The transfer is a
 * Go-Back-N ARQ: a request whose sequence number matches the target's
 * internal counter is performed and acknowledged, a mismatch leaves the
 * operation undone and returns the counter in a NAK so the issuer can
 * resynchronise.
 *
 * All access is 32-bit physical: the address field carries the physical
 * AMBA address and every DWORD travels as four big-endian bytes on the
 * wire, matching the big-endian SPARC AHB and the byte-lane convention
 * of the target core. The per-request byte count is bounded by the EDCL
 * buffer configuration; larger transfers are split into address
 * incrementing chunks by the backend.
 *
 * The request layout, the reply layout and the byte order follow the
 * GR740 user manual (14.6) and the GRLIB IP Core manual (53.6).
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
#include <eth_backend.h>


/* EDCL application layer: 2-byte offset, control word, address, data */
#define ETH_BACKEND_APP_HDR		10

#define ETH_BACKEND_SEQ_MASK		0x3fff

#define ETH_BACKEND_LEN_MASK		0x3ff

/* the largest data payload of the EDCL buffer configurations (64 kB) */
#define ETH_BACKEND_MAX_DATA		968

#define ETH_BACKEND_MAX_REPLY		(ETH_BACKEND_APP_HDR + \
					 ETH_BACKEND_MAX_DATA)

/* the EDCL does not check the UDP port number (GR740 14.6.2); a fixed
 * destination port keeps the traffic identifiable on the host
 */
#define ETH_BACKEND_DEFAULT_PORT	1234

#define ETH_BACKEND_RECV_TIMEOUT_S	2

#define ETH_BACKEND_MAX_ATTEMPTS	3

static char eth_host[64];
static uint16_t eth_bufsize = ETH_BACKEND_DEFAULT_BUFSIZE;
static int eth_fd = -1;
static uint16_t eth_seq;
static struct sockaddr_in eth_target;


/* the largest data payload the configured EDCL buffer accepts
 * (GR740 Table 233, GRLIB Table 794)
 */

static uint16_t eth_max_data(void)
{
	switch (eth_bufsize) {
	case 2:
	case 4:
		return 456;
	case 8:
	case 16:
	case 32:
	case 64:
		return 968;
	default:
		return 200;
	}
}


/* DSU words are big-endian in the target memory: the byte at the word
 * address is the most significant one, so every DWORD travels as four
 * big-endian bytes of EDCL data on the wire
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


/* build the fixed 10-byte EDCL header: a zero offset, the control word
 * and the address, each big-endian; the data follows at offset 10
 */

static size_t edcl_build_header(uint8_t *buf, uint16_t seq, uint8_t write,
				uint32_t addr, uint16_t len)
{
	uint32_t ctrl;


	buf[0] = 0;
	buf[1] = 0;

	ctrl = ((uint32_t)(seq & ETH_BACKEND_SEQ_MASK) << 18) |
	       ((uint32_t)(write & 1) << 17) |
	       ((uint32_t)(len & ETH_BACKEND_LEN_MASK) << 7);
	ctrl = cpu_to_be32(ctrl);
	memcpy(buf + 2, &ctrl, sizeof(ctrl));

	addr = cpu_to_be32(addr);
	memcpy(buf + 6, &addr, sizeof(addr));

	return ETH_BACKEND_APP_HDR;
}


/* decode the EDCL header of a reply: the sequence number, the ACK/NAK
 * bit and the number of data bytes that follow the fixed header
 */

static int edcl_parse_reply(const uint8_t *buf, size_t len, uint16_t *seq,
			    uint8_t *nak, uint16_t *dlen)
{
	uint32_t ctrl;


	if (len < ETH_BACKEND_APP_HDR)
		return -1;

	memcpy(&ctrl, buf + 2, sizeof(ctrl));
	ctrl = be32_to_cpu(ctrl);

	(*seq)  = (uint16_t)((ctrl >> 18) & ETH_BACKEND_SEQ_MASK);
	(*nak)  = (uint8_t)((ctrl >> 17) & 1);
	(*dlen) = (uint16_t)((ctrl >> 7) & ETH_BACKEND_LEN_MASK);
	if (len < (size_t)ETH_BACKEND_APP_HDR + (*dlen))
		return -1;

	return 0;
}


/* perform one EDCL transaction: send the request and collect the reply,
 * retransmitting a lost request or resynchronising after a NAK
 *
 * a read request fills <result> with <dwords> data words, a write
 * request transmits <dwords> data words from <data>
 */

static int edcl_transact(uint8_t write, uint32_t addr, const uint32_t *data,
			 uint32_t *result, uint16_t dwords)
{
	int ret;

	uint8_t rep_nak;

	uint16_t len;
	uint16_t seq;
	uint16_t attempt;
	uint16_t rep_len;
	uint16_t rep_seq;

	size_t req_len;

	ssize_t r;

	uint8_t rep[ETH_BACKEND_MAX_REPLY];
	uint8_t req[ETH_BACKEND_APP_HDR + ETH_BACKEND_MAX_DATA];


	len = (uint16_t)(dwords * 4);
	seq = eth_seq;

	for (attempt = 0; attempt < ETH_BACKEND_MAX_ATTEMPTS; attempt++) {
		edcl_build_header(req, seq, write, addr, len);

		if (write && len)
			dwords_to_bytes(data, req + ETH_BACKEND_APP_HDR, dwords);

		req_len = (size_t)ETH_BACKEND_APP_HDR + len;

		r = sendto(eth_fd, req, req_len, 0, (struct sockaddr *)&eth_target, sizeof(eth_target));
		if (r < 0 || (size_t)r != req_len)
			return -1;

		r = recvfrom(eth_fd, rep, sizeof(rep), 0, NULL, NULL);
		if (r < 0)
			continue; /* no reply: retransmit the same request */

		ret = edcl_parse_reply(rep, (size_t)r, &rep_seq, &rep_nak, &rep_len);
		if (ret != 0)
			return -1;

		if (rep_nak) {
			/* the target counter did not match: resynchronise
			 * to the value it reported and resend
			 */
			seq = rep_seq;
			continue;
		}

		if (!write) {
			if (rep_len != len)
				return -1;

			bytes_to_dwords(rep + ETH_BACKEND_APP_HDR, result, dwords);
		}

		eth_seq = (uint16_t)((seq + 1) & ETH_BACKEND_SEQ_MASK);

		return 0;
	}

	return -1;
}


/**
 * @brief open the EDCL backend connection
 *  @param index: interface cable index, not meaningful for UDP
 *  @return JTAG_STATUS_OK on success
 */

jtag_status eth_open(uint32_t index)
{
	int fd;
	int ret;

	struct addrinfo hints;

	struct sockaddr_in local;

	struct timeval tv;

	struct addrinfo *res;


	(void)index;

	if (eth_fd >= 0) {
		close(eth_fd);
		eth_fd = -1;
	}

	printf("Connecting to EDCL target %s...\n", eth_host);

	memset(&hints, 0, sizeof(hints));
	hints.ai_family   = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;

	ret = getaddrinfo(eth_host, NULL, &hints, &res);
	if (ret) {
		fprintf(stderr, "Could not resolve EDCL target '%s': %s\n",
			eth_host, gai_strerror(ret));
		return JTAG_STATUS_IO_ERROR;
	}

	memset(&eth_target, 0, sizeof(eth_target));
	memcpy(&eth_target, res->ai_addr, sizeof(eth_target));
	eth_target.sin_port = htons(ETH_BACKEND_DEFAULT_PORT);

	freeaddrinfo(res);

	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		perror("socket");
		return JTAG_STATUS_IO_ERROR;
	}

	memset(&local, 0, sizeof(local));
	local.sin_family      = AF_INET;
	local.sin_addr.s_addr = htonl(INADDR_ANY);
	local.sin_port        = 0;

	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
		perror("bind");
		close(fd);
		return JTAG_STATUS_IO_ERROR;
	}

	tv.tv_sec  = ETH_BACKEND_RECV_TIMEOUT_S;
	tv.tv_usec = 0;

	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)))
		perror("setsockopt(SO_RCVTIMEO)");

	eth_fd = fd;

	eth_seq = 0;

	printf("Connected.\n");

	return JTAG_STATUS_OK;
}


/**
 * @brief configure the EDCL backend connect target
 *  @param host: target IP address or host name
 *  @param bufsize_kb: EDCL total buffer size in kB
 */

void eth_backend_configure(const char *host, uint16_t bufsize_kb)
{
	if (!host || !host[0])
		host = ETH_BACKEND_DEFAULT_HOST;

	snprintf(eth_host, sizeof(eth_host), "%s", host);
	eth_bufsize = bufsize_kb;
}


/**
 * @brief close the EDCL backend connection
 */

void eth_close(void)
{
	if (eth_fd >= 0) {
		close(eth_fd);
		eth_fd = -1;
	}
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @return the word read, 0 on communication failure
 */

uint32_t eth_ioread32(uint32_t addr)
{
	uint32_t word;


	if (eth_ioread32_status(addr, &word) != JTAG_STATUS_OK)
		word = 0;

	return word;
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @param data: the output word
 *  @return JTAG_STATUS_OK on success
 */

jtag_status eth_ioread32_status(uint32_t addr, uint32_t *data)
{
	uint32_t word;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (edcl_transact(0, addr, NULL, &word, 1) != 0)
		return JTAG_STATUS_IO_ERROR;

	(*data) = word;

	return JTAG_STATUS_OK;
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 */

void eth_iowrite32(uint32_t addr, uint32_t data)
{
	(void)eth_iowrite32_status(addr, data);
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status eth_iowrite32_status(uint32_t addr, uint32_t data)
{
	if (edcl_transact(1, addr, &data, NULL, 1) != 0)
		return JTAG_STATUS_IO_ERROR;

	return JTAG_STATUS_OK;
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 */

void eth_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)eth_ioread32_inc_status(start_addr, data, size);
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 *  @return JTAG_STATUS_OK on success
 */

jtag_status eth_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t max;
	uint16_t chunk;

	uint32_t addr;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	max = (uint16_t)(eth_max_data() / 4);

	addr = start_addr;

	while (size) {
		if (size > max)
			chunk = max;
		else
			chunk = size;

		if (edcl_transact(0, addr, NULL, data, chunk) != 0)
			return JTAG_STATUS_IO_ERROR;

		addr += (uint32_t)chunk * 4;
		data += chunk;
		size -= chunk;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 */

void eth_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	(void)eth_iowrite32_inc_status(start_addr, data, size);
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status eth_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint16_t max;
	uint16_t chunk;

	uint32_t addr;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	max = (uint16_t)(eth_max_data() / 4);

	addr = start_addr;

	while (size) {
		if (size > max)
			chunk = max;
		else
			chunk = size;

		if (edcl_transact(1, addr, data, NULL, chunk) != 0)
			return JTAG_STATUS_IO_ERROR;

		addr += (uint32_t)chunk * 4;
		data += chunk;
		size -= chunk;
	}

	return JTAG_STATUS_OK;
}


struct debug_interface eth_debug_interface = {
	"eth",
	eth_open,
	eth_close,
	eth_ioread32,
	eth_iowrite32,
	eth_ioread32_inc,
	eth_iowrite32_inc,
	eth_ioread32_status,
	eth_iowrite32_status,
	eth_ioread32_inc_status,
	eth_iowrite32_inc_status,
};
