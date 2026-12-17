/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    ahbuart_backend.c
 *
 * @brief AHBUART serial debug interface backend
 *
 * The AHBUART backend replaces the JTAG transport of the debug interface
 * with a raw 8N1 serial link to a GRLIB AHBUART core. Every read or write
 * command carries a command byte (bit 7 set, bit 6 set for write, bits
 * 5:0 hold the word count minus one), a big-endian 32-bit address and,
 * for writes, the big-endian DWORD data. Read commands receive the same
 * number of big-endian DWORDs; writes have no response.
 *
 * The connection sequence follows the AHBUART autobaud and liveness
 * protocol: four 0x55 bytes spaced by 5 ms, drain, a 100 ms settle delay,
 * an input flush and a one-word read probe at 0xfffffff0 with two read
 * attempts. A timed out probe is retried after a break and a new 0x55
 * autobaud sequence, up to eleven probe phases, using the configured
 * per-word timeout.
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/serial.h>
#include <sys/ioctl.h>
#endif

#include <ahbuart_backend.h>
#include <byteorder.h>


#define AHBUART_BACKEND_PROBE_ADDR		0xfffffff0

#define AHBUART_BACKEND_PROBE_ATTEMPTS		2

#define AHBUART_BACKEND_PROBE_PHASES		11

#define AHBUART_BACKEND_READ_ATTEMPTS		5

#define AHBUART_BACKEND_MAX_WORDS		64

#define AHBUART_BACKEND_CMD_READ		0x80

#define AHBUART_BACKEND_CMD_WRITE		0xc0

#define AHBUART_BACKEND_WORD_BYTES		4

#define AHBUART_BACKEND_FRAME_HDR		5

#define AHBUART_BACKEND_MAX_FRAME		(AHBUART_BACKEND_FRAME_HDR + \
						 AHBUART_BACKEND_MAX_WORDS * \
						 AHBUART_BACKEND_WORD_BYTES)

#define AHBUART_BACKEND_MAX_DEVICE		256

#define AHBUART_BACKEND_AUTOBAUD_BYTE		0x55

#define AHBUART_BACKEND_AUTOBAUD_COUNT		4

#define AHBUART_BACKEND_AUTOBAUD_INTERVAL_MS	5

#define AHBUART_BACKEND_SETTLE_MS		100

enum ahbuart_xfer_status {
	AHBUART_XFER_OK = 0,
	AHBUART_XFER_IO_ERROR,
	AHBUART_XFER_TIMEOUT,
};

static char ahbuart_device[AHBUART_BACKEND_MAX_DEVICE] = AHBUART_BACKEND_DEFAULT_DEVICE;
static uint32_t ahbuart_baud = AHBUART_BACKEND_DEFAULT_BAUD;
static uint32_t ahbuart_timeout_ms = AHBUART_BACKEND_DEFAULT_TIMEOUT_MS;
static int ahbuart_fd = -1;
static struct termios ahbuart_original_termios;
static bool ahbuart_have_original_termios;


static int ahbuart_sleep_ms(uint32_t ms)
{
	struct timespec req;
	struct timespec rem;


	req.tv_sec  = (time_t)(ms / 1000);
	req.tv_nsec = (long)(ms % 1000) * 1000000L;

	while (nanosleep(&req, &rem) != 0) {
		if (errno != EINTR)
			return -1;

		req = rem;
	}

	return 0;
}


static uint64_t ahbuart_now_ms(void)
{
	struct timespec ts;


	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;

	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)(ts.tv_nsec / 1000000L);
}


static int ahbuart_baud_to_speed(uint32_t baud, speed_t *speed)
{
	if (!speed)
		return -1;

	switch (baud) {
	case 300:
		(*speed) = B300;
		return 0;
	case 600:
		(*speed) = B600;
		return 0;
	case 1200:
		(*speed) = B1200;
		return 0;
	case 2400:
		(*speed) = B2400;
		return 0;
	case 4800:
		(*speed) = B4800;
		return 0;
	case 9600:
		(*speed) = B9600;
		return 0;
	case 19200:
		(*speed) = B19200;
		return 0;
	case 38400:
		(*speed) = B38400;
		return 0;
	case 57600:
		(*speed) = B57600;
		return 0;
	case 115200:
		(*speed) = B115200;
		return 0;
#ifdef B230400
	case 230400:
		(*speed) = B230400;
		return 0;
#endif
#ifdef B460800
	case 460800:
		(*speed) = B460800;
		return 0;
#endif
#ifdef B921600
	case 921600:
		(*speed) = B921600;
		return 0;
#endif
#ifdef B1000000
	case 1000000:
		(*speed) = B1000000;
		return 0;
#endif
#ifdef B1152000
	case 1152000:
		(*speed) = B1152000;
		return 0;
#endif
#ifdef B1500000
	case 1500000:
		(*speed) = B1500000;
		return 0;
#endif
#ifdef B2000000
	case 2000000:
		(*speed) = B2000000;
		return 0;
#endif
#ifdef B2500000
	case 2500000:
		(*speed) = B2500000;
		return 0;
#endif
#ifdef B3000000
	case 3000000:
		(*speed) = B3000000;
		return 0;
#endif
#ifdef B3500000
	case 3500000:
		(*speed) = B3500000;
		return 0;
#endif
#ifdef B4000000
	case 4000000:
		(*speed) = B4000000;
		return 0;
#endif
	default:
		return -1;
	}
}


static void dwords_to_bytes(const uint32_t *words, uint8_t *bytes, uint16_t n)
{
	uint16_t i;


	for (i = 0; i < n; i++) {
		uint32_t word;


		word = cpu_to_be32(words[i]);

		memcpy(bytes + i * AHBUART_BACKEND_WORD_BYTES, &word, sizeof(word));
	}
}


static void bytes_to_dwords(const uint8_t *bytes, uint32_t *words, uint16_t n)
{
	uint16_t i;


	for (i = 0; i < n; i++) {
		memcpy(&words[i], bytes + i * AHBUART_BACKEND_WORD_BYTES, sizeof(words[i]));
		words[i] = be32_to_cpu(words[i]);
	}
}


static uint8_t ahbuart_cmd_byte(uint8_t write, uint16_t nwords)
{
	if (write)
		return (uint8_t)(AHBUART_BACKEND_CMD_WRITE | ((nwords - 1) & 0x3f));

	return (uint8_t)(AHBUART_BACKEND_CMD_READ | ((nwords - 1) & 0x3f));
}


static uint16_t ahbuart_chunk_words(uint16_t remaining)
{
	if (remaining > AHBUART_BACKEND_MAX_WORDS)
		return AHBUART_BACKEND_MAX_WORDS;

	return remaining;
}


static size_t ahbuart_build_frame(uint8_t *buf, uint8_t write, uint32_t addr,
				  const uint32_t *data, uint16_t nwords)
{
	size_t len;

	uint32_t addr_be;


	if (!buf || !nwords || nwords > AHBUART_BACKEND_MAX_WORDS)
		return 0;

	len = AHBUART_BACKEND_FRAME_HDR;

	buf[0] = ahbuart_cmd_byte(write, nwords);

	addr_be = cpu_to_be32(addr);
	memcpy(buf + 1, &addr_be, sizeof(addr_be));

	if (write) {
		if (!data)
			return 0;

		dwords_to_bytes(data, buf + AHBUART_BACKEND_FRAME_HDR, nwords);
		len += (size_t)nwords * AHBUART_BACKEND_WORD_BYTES;
	}

	return len;
}


static int ahbuart_write_all(int fd, const uint8_t *buf, size_t len)
{
	size_t off;

	ssize_t r;


	off = 0;

	while (off < len) {
		r = write(fd, buf + off, len - off);
		if (r < 0) {
			if (errno == EINTR)
				continue;

			return -1;
		}
		if (r == 0)
			return -1;

		off += (size_t)r;
	}

	return 0;
}


static enum ahbuart_xfer_status ahbuart_read_exact(int fd, uint8_t *buf, size_t len,
						   uint32_t timeout_ms)
{
	uint64_t now;
	uint64_t deadline;

	uint32_t remaining;

	size_t got;

	ssize_t r;

	int ret;

	struct pollfd pfd;


	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;

	got = 0;
	deadline = ahbuart_now_ms() + (uint64_t)timeout_ms;

	while (got < len) {
		now = ahbuart_now_ms();
		if (now >= deadline)
			return AHBUART_XFER_TIMEOUT;

		remaining = (uint32_t)(deadline - now);
		if (remaining > (uint32_t)INT_MAX)
			remaining = (uint32_t)INT_MAX;

		pfd.revents = 0;

		ret = poll(&pfd, 1, (int)remaining);
		if (ret < 0) {
			if (errno == EINTR)
				continue;

			return AHBUART_XFER_IO_ERROR;
		}
		if (ret == 0)
			return AHBUART_XFER_TIMEOUT;

		if (pfd.revents & (POLLERR | POLLNVAL))
			return AHBUART_XFER_IO_ERROR;

		if (pfd.revents & POLLIN) {
			r = read(fd, buf + got, len - got);
			if (r < 0) {
				if (errno == EINTR)
					continue;

				if (errno == EAGAIN || errno == EWOULDBLOCK)
					continue;

				return AHBUART_XFER_IO_ERROR;
			}
			if (r == 0) {
				if (pfd.revents & POLLHUP)
					return AHBUART_XFER_IO_ERROR;

				continue;
			}

			got += (size_t)r;
			continue;
		}

		if (pfd.revents & POLLHUP)
			return AHBUART_XFER_IO_ERROR;
	}

	return AHBUART_XFER_OK;
}


static void ahbuart_apply_low_latency(int fd)
{
#ifdef __linux__
	struct serial_struct serial;


	memset(&serial, 0, sizeof(serial));

	if (ioctl(fd, TIOCGSERIAL, &serial) != 0)
		return;

	serial.flags |= ASYNC_LOW_LATENCY;
	ioctl(fd, TIOCSSERIAL, &serial);
#else
	(void)fd;
#endif
}


static int ahbuart_setup_termios(int fd, speed_t speed, struct termios *saved)
{
	struct termios tty;


	if (tcgetattr(fd, saved) != 0)
		return -1;

	tty = (*saved);

	tty.c_iflag = IGNBRK;
	tty.c_oflag = 0;
	tty.c_cflag = CLOCAL | CREAD | CS8;
	tty.c_lflag = 0;
	tty.c_cc[VMIN]  = 0;
	tty.c_cc[VTIME] = 5;

	if (cfsetispeed(&tty, speed) != 0)
		return -1;

	if (cfsetospeed(&tty, speed) != 0)
		return -1;

	if (tcsetattr(fd, TCSANOW, &tty) != 0) {
		tcsetattr(fd, TCSANOW, saved);
		return -1;
	}

	return 0;
}


static void ahbuart_restore_original_termios(int fd)
{
	if (!ahbuart_have_original_termios)
		return;

	tcsetattr(fd, TCSANOW, &ahbuart_original_termios);
	ahbuart_have_original_termios = false;
}


static int ahbuart_send_autobaud(int fd)
{
	uint8_t byte;

	uint16_t i;


	byte = AHBUART_BACKEND_AUTOBAUD_BYTE;

	for (i = 0; i < AHBUART_BACKEND_AUTOBAUD_COUNT; i++) {
		if (ahbuart_write_all(fd, &byte, 1) != 0)
			return -1;

		if (ahbuart_sleep_ms(AHBUART_BACKEND_AUTOBAUD_INTERVAL_MS) != 0)
			return -1;
	}

	if (tcdrain(fd) != 0)
		return -1;

	if (ahbuart_sleep_ms(AHBUART_BACKEND_SETTLE_MS) != 0)
		return -1;

	if (tcflush(fd, TCIFLUSH) != 0)
		return -1;

	return 0;
}


static int ahbuart_resync(int fd)
{
	if (tcsendbreak(fd, 0) != 0)
		return -1;

	return ahbuart_send_autobaud(fd);
}


static enum ahbuart_xfer_status ahbuart_read_once(int fd, uint32_t addr,
						  uint32_t *data, uint16_t nwords,
						  uint32_t timeout_ms)
{
	enum ahbuart_xfer_status ret;

	size_t len;

	uint16_t i;

	uint8_t frame[AHBUART_BACKEND_FRAME_HDR];
	uint8_t bytes[AHBUART_BACKEND_MAX_WORDS * AHBUART_BACKEND_WORD_BYTES];
	uint32_t words[AHBUART_BACKEND_MAX_WORDS];


	if (!data || !nwords || nwords > AHBUART_BACKEND_MAX_WORDS)
		return AHBUART_XFER_IO_ERROR;

	len = ahbuart_build_frame(frame, 0, addr, NULL, nwords);
	if (!len)
		return AHBUART_XFER_IO_ERROR;

	if (ahbuart_write_all(fd, frame, len) != 0)
		return AHBUART_XFER_IO_ERROR;

	for (i = 0; i < nwords; i++) {
		ret = ahbuart_read_exact(fd, bytes + (size_t)i * AHBUART_BACKEND_WORD_BYTES,
					 AHBUART_BACKEND_WORD_BYTES, timeout_ms);
		if (ret != AHBUART_XFER_OK)
			return ret;
	}

	bytes_to_dwords(bytes, words, nwords);
	memcpy(data, words, (size_t)nwords * sizeof(uint32_t));

	return AHBUART_XFER_OK;
}


static enum ahbuart_xfer_status ahbuart_read_with_retries(int fd, uint32_t addr,
							  uint32_t *data, uint16_t nwords,
							  uint16_t attempts, bool report)
{
	enum ahbuart_xfer_status ret;

	uint16_t attempt;


	if (!data || !nwords || nwords > AHBUART_BACKEND_MAX_WORDS || !attempts)
		return AHBUART_XFER_IO_ERROR;

	for (attempt = 0; attempt < attempts; attempt++) {
		if (attempt && report)
			fprintf(stderr, "AHBUART communication error, retrying...\n");

		if (tcdrain(fd) != 0) {
			if (report)
				fprintf(stderr, "AHBUART drain error at 0x%08x.\n", addr);

			return AHBUART_XFER_IO_ERROR;
		}

		if (tcflush(fd, TCIFLUSH) != 0) {
			if (report)
				fprintf(stderr, "AHBUART flush error at 0x%08x.\n", addr);

			return AHBUART_XFER_IO_ERROR;
		}

		ret = ahbuart_read_once(fd, addr, data, nwords, ahbuart_timeout_ms);
		if (ret == AHBUART_XFER_OK)
			return AHBUART_XFER_OK;

		if (ret == AHBUART_XFER_IO_ERROR) {
			if (report)
				fprintf(stderr, "AHBUART read I/O error at 0x%08x.\n", addr);

			return AHBUART_XFER_IO_ERROR;
		}
	}

	tcdrain(fd);
	tcflush(fd, TCIFLUSH);

	if (report)
		fprintf(stderr, "AHBUART read timeout at 0x%08x.\n", addr);

	return AHBUART_XFER_TIMEOUT;
}


static int ahbuart_write_once(int fd, uint32_t addr, const uint32_t *data, uint16_t nwords)
{
	size_t len;

	uint8_t frame[AHBUART_BACKEND_MAX_FRAME];


	if (!data || !nwords || nwords > AHBUART_BACKEND_MAX_WORDS)
		return -1;

	len = ahbuart_build_frame(frame, 1, addr, data, nwords);
	if (!len)
		return -1;

	if (ahbuart_write_all(fd, frame, len) != 0)
		return -1;

	return 0;
}


static jtag_status ahbuart_xfer_status_to_jtag(enum ahbuart_xfer_status status)
{
	if (status == AHBUART_XFER_OK)
		return JTAG_STATUS_OK;

	return JTAG_STATUS_IO_ERROR;
}


/**
 * @brief open the AHBUART serial backend
 *  @param index: interface cable index, not meaningful for a serial device
 *  @return JTAG_STATUS_OK on success
 */

jtag_status ahbuart_open(uint32_t index)
{
	enum ahbuart_xfer_status status;

	int fd;

	speed_t speed;

	uint32_t word;

	uint16_t phase;


	(void)index;

	if (ahbuart_fd >= 0)
		ahbuart_close();

	if (ahbuart_baud_to_speed(ahbuart_baud, &speed) != 0) {
		fprintf(stderr, "Unsupported AHBUART baud rate %u.\n", ahbuart_baud);

		return JTAG_STATUS_INVALID_PARAMETER;
	}

	printf("Connecting to AHBUART on %s at %u baud...\n", ahbuart_device, ahbuart_baud);

	fd = open(ahbuart_device, O_RDWR | O_NOCTTY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "Could not open AHBUART device '%s': %s\n",
			ahbuart_device, strerror(errno));

		return JTAG_STATUS_IO_ERROR;
	}

	ahbuart_have_original_termios = false;

	if (ahbuart_setup_termios(fd, speed, &ahbuart_original_termios) != 0) {
		fprintf(stderr, "Could not configure AHBUART device '%s': %s\n",
			ahbuart_device, strerror(errno));

		close(fd);

		return JTAG_STATUS_IO_ERROR;
	}

	ahbuart_have_original_termios = true;
	ahbuart_apply_low_latency(fd);

	status = AHBUART_XFER_TIMEOUT;

	for (phase = 0; phase < AHBUART_BACKEND_PROBE_PHASES; phase++) {
		if (phase == 0) {
			if (ahbuart_send_autobaud(fd) != 0) {
				fprintf(stderr, "AHBUART autobaud failed on '%s': %s\n",
					ahbuart_device, strerror(errno));

				status = AHBUART_XFER_IO_ERROR;
				break;
			}
		} else {
			if (phase > 1)
				fprintf(stderr, "AHBUART initialization failure, retrying...\n");

			if (ahbuart_resync(fd) != 0) {
				fprintf(stderr, "AHBUART resynchronization failed on '%s': %s\n",
					ahbuart_device, strerror(errno));

				status = AHBUART_XFER_IO_ERROR;
				break;
			}
		}

		status = ahbuart_read_with_retries(fd, AHBUART_BACKEND_PROBE_ADDR, &word, 1,
						   AHBUART_BACKEND_PROBE_ATTEMPTS, false);
		if (status == AHBUART_XFER_OK) {
			ahbuart_fd = fd;

			printf("Connected.\n");

			return JTAG_STATUS_OK;
		}

		if (status != AHBUART_XFER_TIMEOUT) {
			fprintf(stderr, "AHBUART probe failed on '%s'.\n", ahbuart_device);

			break;
		}
	}

	if (status == AHBUART_XFER_TIMEOUT)
		fprintf(stderr, "AHBUART did not respond on '%s' after %u probe phases.\n",
			ahbuart_device, (uint32_t)AHBUART_BACKEND_PROBE_PHASES);

	ahbuart_restore_original_termios(fd);
	close(fd);

	return JTAG_STATUS_IO_ERROR;
}


/**
 * @brief check whether a host baud rate is supported
 *  @param baud: serial baud rate
 *  @return true when the rate maps to a termios speed
 */

bool ahbuart_backend_baud_supported(uint32_t baud)
{
	speed_t speed;


	return ahbuart_baud_to_speed(baud, &speed) == 0;
}


/**
 * @brief configure the AHBUART serial backend
 *  @param device: serial device path, or NULL/empty for the default
 *  @param baud: serial baud rate, or 0 for the default
 *  @param timeout_ms: per-word response timeout in milliseconds, or 0 for the default
 */

void ahbuart_backend_configure(const char *device, uint32_t baud, uint32_t timeout_ms)
{
	if (!device || !device[0])
		device = AHBUART_BACKEND_DEFAULT_DEVICE;

	snprintf(ahbuart_device, sizeof(ahbuart_device), "%s", device);

	if (baud)
		ahbuart_baud = baud;
	else
		ahbuart_baud = AHBUART_BACKEND_DEFAULT_BAUD;

	if (timeout_ms)
		ahbuart_timeout_ms = timeout_ms;
	else
		ahbuart_timeout_ms = AHBUART_BACKEND_DEFAULT_TIMEOUT_MS;
}


/**
 * @brief close the AHBUART serial backend
 */

void ahbuart_close(void)
{
	int fd;


	if (ahbuart_fd < 0)
		return;

	fd = ahbuart_fd;

	tcdrain(fd);
	tcflush(fd, TCIFLUSH);
	ahbuart_restore_original_termios(fd);

	close(fd);
	ahbuart_fd = -1;
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @return the word read, 0 on communication failure
 */

uint32_t ahbuart_ioread32(uint32_t addr)
{
	uint32_t word;


	if (ahbuart_ioread32_status(addr, &word) != JTAG_STATUS_OK)
		return 0;

	return word;
}


/**
 * @brief read a single 32-bit word from the target
 *  @param addr: the target address
 *  @param data: the output word
 *  @return JTAG_STATUS_OK on success
 */

jtag_status ahbuart_ioread32_status(uint32_t addr, uint32_t *data)
{
	enum ahbuart_xfer_status status;

	uint32_t word;


	if (!data)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (ahbuart_fd < 0) {
		fprintf(stderr, "AHBUART read failed at 0x%08x: device is not open.\n", addr);

		return JTAG_STATUS_IO_ERROR;
	}

	status = ahbuart_read_with_retries(ahbuart_fd, addr, &word, 1,
					   AHBUART_BACKEND_READ_ATTEMPTS, true);
	if (status != AHBUART_XFER_OK)
		return ahbuart_xfer_status_to_jtag(status);

	(*data) = word;

	return JTAG_STATUS_OK;
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 */

void ahbuart_iowrite32(uint32_t addr, uint32_t data)
{
	(void)ahbuart_iowrite32_status(addr, data);
}


/**
 * @brief write a single 32-bit word to the target
 *  @param addr: the target address
 *  @param data: the word to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status ahbuart_iowrite32_status(uint32_t addr, uint32_t data)
{
	if (ahbuart_fd < 0) {
		fprintf(stderr, "AHBUART write failed at 0x%08x: device is not open.\n", addr);

		return JTAG_STATUS_IO_ERROR;
	}

	if (ahbuart_write_once(ahbuart_fd, addr, &data, 1) != 0) {
		fprintf(stderr, "AHBUART write failed at 0x%08x.\n", addr);

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 */

void ahbuart_ioread32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	if (!size)
		return;

	(void)ahbuart_ioread32_inc_status(start_addr, data, size);
}


/**
 * @brief read <size> consecutive 32-bit words from the target
 *  @param start_addr: the target start address
 *  @param data: the buffer to store the words read
 *  @param size: the number of words to read
 *  @return JTAG_STATUS_OK on success
 */

jtag_status ahbuart_ioread32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	enum ahbuart_xfer_status status;

	uint32_t addr;

	uint16_t chunk;


	if (!data) {
		fprintf(stderr, "AHBUART read failed at 0x%08x: invalid buffer.\n", start_addr);

		return JTAG_STATUS_INVALID_PARAMETER;
	}

	if (!size)
		return JTAG_STATUS_OK;

	if (ahbuart_fd < 0) {
		fprintf(stderr, "AHBUART read failed at 0x%08x: device is not open.\n",
			start_addr);

		return JTAG_STATUS_IO_ERROR;
	}

	addr = start_addr;

	while (size) {
		chunk = ahbuart_chunk_words(size);

		status = ahbuart_read_with_retries(ahbuart_fd, addr, data, chunk,
						   AHBUART_BACKEND_READ_ATTEMPTS, true);
		if (status != AHBUART_XFER_OK)
			return ahbuart_xfer_status_to_jtag(status);

		addr += (uint32_t)chunk * AHBUART_BACKEND_WORD_BYTES;
		data += chunk;
		size = (uint16_t)(size - chunk);
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 */

void ahbuart_iowrite32_inc(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	if (!size)
		return;

	(void)ahbuart_iowrite32_inc_status(start_addr, data, size);
}


/**
 * @brief write <size> consecutive 32-bit words to the target
 *  @param start_addr: the target start address
 *  @param data: the words to write
 *  @param size: the number of words to write
 *  @return JTAG_STATUS_OK on success
 */

jtag_status ahbuart_iowrite32_inc_status(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	uint32_t addr;

	uint16_t chunk;


	if (!data) {
		fprintf(stderr, "AHBUART write failed at 0x%08x: invalid buffer.\n",
			start_addr);

		return JTAG_STATUS_INVALID_PARAMETER;
	}

	if (!size)
		return JTAG_STATUS_OK;

	if (ahbuart_fd < 0) {
		fprintf(stderr, "AHBUART write failed at 0x%08x: device is not open.\n",
			start_addr);

		return JTAG_STATUS_IO_ERROR;
	}

	addr = start_addr;

	while (size) {
		chunk = ahbuart_chunk_words(size);

		if (ahbuart_write_once(ahbuart_fd, addr, data, chunk) != 0) {
			fprintf(stderr, "AHBUART write failed at 0x%08x.\n", addr);

			return JTAG_STATUS_IO_ERROR;
		}

		addr += (uint32_t)chunk * AHBUART_BACKEND_WORD_BYTES;
		data += chunk;
		size = (uint16_t)(size - chunk);
	}

	return JTAG_STATUS_OK;
}


struct debug_interface ahbuart_debug_interface = {
	"ahbuart",
	ahbuart_open,
	ahbuart_close,
	ahbuart_ioread32,
	ahbuart_iowrite32,
	ahbuart_ioread32_inc,
	ahbuart_iowrite32_inc,
	ahbuart_ioread32_status,
	ahbuart_iowrite32_status,
	ahbuart_ioread32_inc_status,
	ahbuart_iowrite32_inc_status,
};
