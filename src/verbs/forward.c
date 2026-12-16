/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/forward.c
 *
 * @brief forward command
 *
 * The 'forward' verb of the console command line interface: enable,
 * disable and configure the forwarding of application console I/O from
 * an APBUART, and start an interruptible forwarding loop. The device is
 * located through the AMBA plug and play report, and the register layout
 * follows the APBUART core.
 */

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <target.h>
#include <timelock.h>


#define FORWARD_MAX		8

#define APBUART_DATA		0x00

#define APBUART_STATUS		0x04

#define APBUART_CTRL		0x08

#define APBUART_DEBUG		0x10

#define APBUART_STATUS_DR	0x00000001

#define APBUART_STATUS_TCNT	0x03f00000

#define APBUART_CTRL_FA		0x80000000

#define APBUART_CTRL_DB		0x00000800

#define APBUART_CTRL_LB		0x00000080

#define APBUART_CTRL_FL		0x00000040

#define APBUART_CTRL_TE_RE	0x00000003

/* a host script line is sent to the target receiver one byte at a time,
 * after the target console has been quiet for a moment; the next line
 * waits until the previous command has had time to run
 */
#define FORWARD_INPUT_LINE_MAX	256

#define FORWARD_INPUT_QUIET_MS	100

#define FORWARD_INPUT_GAP_MS	150

#define FORWARD_INPUT_START_MS	2500

#define FORWARD_INPUT_DONE_MS	300

enum forward_mode {
	FORWARD_MODE_DEBUG,
	FORWARD_MODE_LOOPBACK,
	FORWARD_MODE_NONE,
};

enum forward_int_status {
	FORWARD_INT_OK,
	FORWARD_INT_BAD,
	FORWARD_INT_RANGE,
};

struct forward_dev {
	uint32_t base;
	uint32_t index;
	enum forward_mode mode;
	bool enabled;
};

static struct forward_dev forward_devs[FORWARD_MAX];
static uint32_t forward_dev_count;

static volatile sig_atomic_t forward_abort;
static struct sigaction forward_prev_sigint;

/* host-to-target console script state */
static FILE *forward_input;
static char forward_input_line[FORWARD_INPUT_LINE_MAX];
static size_t forward_input_len;
static size_t forward_input_pos;
static bool forward_input_sending;
static bool forward_input_eof;
static bool forward_input_seen_rx;
static bool forward_input_done;
static struct timespec forward_input_last_rx;
static struct timespec forward_input_last_send;
static struct timespec forward_input_opened;

/* interactive host-to-target console state */
static char forward_stdin_line[FORWARD_INPUT_LINE_MAX];
static size_t forward_stdin_len;
static size_t forward_stdin_pos;
static bool forward_stdin_eof;


static int64_t forward_time_ms(const struct timespec *ts)
{
	return (int64_t)ts->tv_sec * 1000 + ts->tv_nsec / 1000000;
}


static void forward_time_now(struct timespec *ts)
{
	clock_gettime(CLOCK_MONOTONIC, ts);
}


static bool forward_input_device(uint32_t *base)
{
	uint32_t i;


	for (i = 0; i < forward_dev_count; i++) {
		if (!forward_devs[i].enabled)
			continue;

		(*base) = forward_devs[i].base;

		return true;
	}

	return false;
}


static void forward_input_next_line(void)
{
	size_t len;

	char *end;
	char *line;


	line = forward_input_line;
	len = 0;

	if (!fgets(line, FORWARD_INPUT_LINE_MAX, forward_input)) {
		forward_input_eof = true;
		forward_input_len = 0;

		return;
	}

	end = line + strlen(line);

	while (end > line && (end[-1] == '\n' || end[-1] == '\r'))
		end--;

	len = (size_t)(end - line);
	if (len > FORWARD_INPUT_LINE_MAX - 2)
		len = FORWARD_INPUT_LINE_MAX - 2;

	line[len++] = '\r';
	line[len] = '\0';

	forward_input_len = len;
	forward_input_pos = 0;
}


static void forward_input_open(const char *path)
{
	forward_input = fopen(path, "r");
	if (!forward_input) {
		printf("  Could not open input file \"%s\"\n", path);

		return;
	}

	forward_input_sending = false;
	forward_input_eof     = false;
	forward_input_seen_rx = false;
	forward_input_done    = false;
	forward_input_len     = 0;
	forward_input_pos     = 0;

	forward_time_now(&forward_input_opened);
	forward_input_last_rx   = forward_input_opened;
	forward_input_last_send = forward_input_opened;

	forward_input_next_line();

	printf("  I/O forwarding input from \"%s\" enabled\n", path);
}


static void forward_input_close(void)
{
	if (!forward_input)
		return;

	fclose(forward_input);
	forward_input = NULL;
	forward_input_eof = true;

	printf("  I/O forwarding input disabled\n");
}


static bool forward_parse_name(const char *name, uint32_t *index)
{
	uint64_t num;

	const char *p;


	if (strncmp(name, "uart", 4) != 0)
		return false;

	p = name + 4;
	if ((*p) == '\0')
		return false;

	if ((*p) == '0' && *(p + 1) != '\0')
		return false;

	num = 0;

	while ((*p)) {
		if ((*p) < '0' || (*p) > '9')
			return false;

		num = num * 10 + (uint64_t)((*p) - '0');
		if (num > UINT32_MAX)
			return false;

		p++;
	}

	(*index) = (uint32_t)num;

	return true;
}


static enum forward_int_status forward_parse_int(const char *text, int64_t *value)
{
	uint32_t base;

	uint64_t num;
	uint64_t digit;
	uint64_t limit;

	bool neg;

	const char *p;


	p = text;
	neg = false;

	if ((*p) == '+' || (*p) == '-') {
		neg = ((*p) == '-');
		p++;
	}

	base = 10;

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
		base = 2;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
		base = 8;
		p += 2;
	} else if (p[0] == '0' && p[1] != '\0') {
		base = 8;
		p++;
	}

	if ((*p) == '\0')
		return FORWARD_INT_BAD;

	num = 0;

	if (neg)
		limit = (uint64_t)INT64_MAX + 1;
	else
		limit = (uint64_t)INT64_MAX;

	while ((*p)) {
		if ((*p) >= '0' && (*p) <= '9')
			digit = (uint64_t)((*p) - '0');
		else if ((*p) >= 'a' && (*p) <= 'f')
			digit = (uint64_t)((*p) - 'a' + 10);
		else if ((*p) >= 'A' && (*p) <= 'F')
			digit = (uint64_t)((*p) - 'A' + 10);
		else
			return FORWARD_INT_BAD;

		if (digit >= base)
			return FORWARD_INT_BAD;

		if (num > (limit - digit) / base)
			return FORWARD_INT_RANGE;

		num = num * base + digit;
		p++;
	}

	if (neg)
		(*value) = (int64_t)(0 - num);
	else
		(*value) = (int64_t)num;

	return FORWARD_INT_OK;
}


static void forward_sigint(int sig)
{
	(void)sig;

	forward_abort = 1;
}


static void forward_sigint_install(void)
{
	struct sigaction act;


	sigemptyset(&act.sa_mask);
	act.sa_handler = forward_sigint;
	act.sa_flags   = 0;

	sigaction(SIGINT, &act, &forward_prev_sigint);
}


static void forward_sigint_remove(void)
{
	sigaction(SIGINT, &forward_prev_sigint, NULL);
}


static void forward_sleep(int64_t us)
{
	struct timespec ts;


	if (us <= 0)
		return;

	ts.tv_sec  = (time_t)(us / 1000000);
	ts.tv_nsec = (long)((us % 1000000) * 1000);

	nanosleep(&ts, NULL);
}


static bool forward_find(const char *name, uint32_t *base, uint32_t *index)
{
	uint32_t i;
	uint32_t seen;
	uint32_t want;
	uint32_t count;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	if (!forward_parse_name(name, &want))
		return false;

	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	seen = 0;

	for (i = 0; i < count; i++) {
		if (devs[i].vendor != AMBAPP_VENDOR_GAISLER)
			continue;

		if (devs[i].device != AMBAPP_GAISLER_APBUART)
			continue;

		if (seen == want) {
			(*base)  = devs[i].base;
			(*index) = want;

			return true;
		}

		seen++;
	}

	return false;
}


static struct forward_dev *forward_get(const char *name)
{
	uint32_t pos;
	uint32_t base;
	uint32_t index;

	struct forward_dev *dev;


	if (!forward_find(name, &base, &index))
		return NULL;

	for (pos = 0; pos < forward_dev_count; pos++) {
		if (forward_devs[pos].base == base)
			return &forward_devs[pos];
	}

	if (forward_dev_count >= FORWARD_MAX)
		return NULL;

	pos = forward_dev_count;

	while (pos > 0 && forward_devs[pos - 1].index > index) {
		forward_devs[pos] = forward_devs[pos - 1];
		pos--;
	}

	dev = &forward_devs[pos];

	dev->base    = base;
	dev->index   = index;
	dev->mode    = FORWARD_MODE_DEBUG;
	dev->enabled = false;

	forward_dev_count++;

	return dev;
}


static const char *forward_note(enum forward_mode mode)
{
	if (mode == FORWARD_MODE_LOOPBACK)
		return "Loop-back mode available";

	if (mode == FORWARD_MODE_DEBUG)
		return "FIFO debug mode available";

	return "";
}


static void forward_list(void)
{
	uint32_t i;

	bool any;

	char name[16];


	any = false;

	for (i = 0; i < forward_dev_count; i++) {
		if (forward_devs[i].enabled)
			any = true;
	}

	if (!any) {
		printf("  No forwarding enabled!\n");
		return;
	}

	printf("  DEVICE   CHANNEL          NOTE\n");

	for (i = 0; i < forward_dev_count; i++) {
		if (!forward_devs[i].enabled)
			continue;

		snprintf(name, sizeof(name), "uart%u", forward_devs[i].index);

		printf("  %-9s%-17s%s\n", name, "Default", forward_note(forward_devs[i].mode));
	}
}


static int forward_poll_dev(const struct forward_dev *dev)
{
	int count;

	uint32_t data;
	uint32_t status;


	count = 0;

	if (dev->mode == FORWARD_MODE_NONE)
		return 0;

	if (dev->mode == FORWARD_MODE_DEBUG) {
		if (!(ioread32(dev->base + APBUART_CTRL) & APBUART_CTRL_DB))
			return 0;
	}

	while (1) {
		status = ioread32(dev->base + APBUART_STATUS);

		if (dev->mode == FORWARD_MODE_LOOPBACK) {
			if (!(status & APBUART_STATUS_DR))
				break;

			data = ioread32(dev->base + APBUART_DATA);
		} else {
			if (!(status & APBUART_STATUS_TCNT))
				break;

			data = ioread32(dev->base + APBUART_DEBUG);
		}

		fputc((int)(data & 0xff), stdout);
		count++;

		if (count >= 256)
			break;
	}

	return count;
}


static void forward_start(int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;

	int64_t us;

	enum forward_int_status status;


	us = 100;

	i = 1;

	while (i < param_count) {
		if (params[i][0] == '-') {
			if (strcmp(params[i], "-poll") != 0) {
				printf("  bad forward start option \"%s\": must be -poll\n", params[i]);
				return;
			}

			if (i + 1 >= param_count) {
				printf("  Bad argument \"-poll\" : Argument "
				       "is not a valid integer\n");
				return;
			}

			status = forward_parse_int(params[i + 1], &us);
			if (status == FORWARD_INT_BAD) {
				printf("  expected integer but got \"%s\"\n", params[i + 1]);
				return;
			}

			if (status == FORWARD_INT_RANGE) {
				printf("  integer value too large to represent\n");
				return;
			}

			i += 2;
			continue;
		}

		printf("  wrong # args: should be \"forward start ?options?\"\n");
		return;
	}

	forward_abort = 0;
	forward_sigint_install();

	while (!forward_abort && !timelock_expired()) {
		forward_poll();
		forward_input_poll();
		forward_stdin_poll();
		forward_sleep(us);
	}

	forward_sigint_remove();
}


/**
 * @brief feed the next scripted byte to the target console
 *
 * @return the number of bytes written to the target receiver
 *
 * When a host input script is active, waits until the target console has
 * been quiet for a moment and then writes the pending line into the
 * receiver FIFO one byte at a time, pacing on the receiver-ready bit so
 * the FIFO cannot overflow. The next line is sent after the previous
 * command has had time to run. When the script is exhausted and the
 * console has gone quiet again the run is stopped, so a batch session
 * returns to the prompt without an external interrupt.
 */

int forward_input_poll(void)
{
	char c;

	int64_t now_ms;
	int64_t opened_ms;
	int64_t last_rx_ms;
	int64_t last_send_ms;

	uint32_t base;
	uint32_t status;

	struct timespec now;


	if (!forward_input)
		return 0;

	if (!forward_input_device(&base))
		return 0;

	forward_time_now(&now);
	now_ms       = forward_time_ms(&now);
	last_rx_ms   = forward_time_ms(&forward_input_last_rx);
	last_send_ms = forward_time_ms(&forward_input_last_send);
	opened_ms    = forward_time_ms(&forward_input_opened);

	if (forward_input_eof && !forward_input_sending) {
		if (!forward_input_done && now_ms - last_rx_ms >= FORWARD_INPUT_DONE_MS) {
			forward_input_done = true;
			target_run_interrupt();
		}

		return 0;
	}

	if (!forward_input_sending) {
		if (!forward_input_seen_rx && now_ms - opened_ms < FORWARD_INPUT_START_MS)
			return 0;

		if (forward_input_seen_rx && now_ms - last_rx_ms < FORWARD_INPUT_QUIET_MS)
			return 0;

		if (now_ms - last_send_ms < FORWARD_INPUT_GAP_MS)
			return 0;

		if (forward_input_len == 0)
			return 0;

		forward_input_sending = true;
		forward_input_pos = 0;
	}

	status = ioread32(base + APBUART_STATUS);
	if (status & APBUART_STATUS_DR)
		return 0;

	c = forward_input_line[forward_input_pos++];

	iowrite32(base + APBUART_DEBUG, (uint32_t)(uint8_t)c);

	if (forward_input_pos >= forward_input_len) {
		forward_input_sending = false;
		forward_input_last_send = now;
		forward_input_next_line();
	}

	return 1;
}


/**
 * @brief forward console text typed on the host to the target receiver
 *
 * @return the number of bytes written to the target receiver
 *
 * Reads whatever the host terminal has delivered without blocking, maps a
 * line feed to the carriage return the target console expects, and writes
 * the bytes one at a time while the receiver-ready bit allows it, so text
 * typed into the uviemon console reaches the target during a run. A read of
 * zero marks the host input as closed and stops further polling.
 */

int forward_stdin_poll(void)
{
	char c;

	uint32_t base;
	uint32_t status;

	size_t i;

	ssize_t n;

	fd_set readfds;

	struct timeval tv;


	if (forward_stdin_eof)
		return 0;

	if (!forward_input_device(&base))
		return 0;

	if (forward_stdin_pos >= forward_stdin_len) {
		FD_ZERO(&readfds);
		FD_SET(STDIN_FILENO, &readfds);
		tv.tv_sec  = 0;
		tv.tv_usec = 0;

		if (select(STDIN_FILENO + 1, &readfds, NULL, NULL, &tv) <= 0)
			return 0;

		n = read(STDIN_FILENO, forward_stdin_line, sizeof(forward_stdin_line));
		if (n <= 0) {
			if (n == 0)
				forward_stdin_eof = true;

			return 0;
		}

		for (i = 0; i < (size_t)n; i++) {
			if (forward_stdin_line[i] == '\n')
				forward_stdin_line[i] = '\r';
		}

		forward_stdin_len = (size_t)n;
		forward_stdin_pos = 0;
	}

	status = ioread32(base + APBUART_STATUS);
	if (status & APBUART_STATUS_DR)
		return 0;

	c = forward_stdin_line[forward_stdin_pos++];

	iowrite32(base + APBUART_DEBUG, (uint32_t)(uint8_t)c);

	return 1;
}


/**
 * @brief poll the enabled forwarding devices
 *
 * @return the number of bytes written to the console
 *
 * Reads the receive data register in loop-back mode and the FIFO debug
 * register in FIFO debug mode, and prints the bytes. The console calls
 * this while it waits for input and after each command.
 */

int forward_poll(void)
{
	int count;

	uint32_t i;


	count = 0;

	for (i = 0; i < forward_dev_count; i++) {
		if (!forward_devs[i].enabled)
			continue;

		count += forward_poll_dev(&forward_devs[i]);
	}

	if (count) {
		fflush(stdout);

		forward_time_now(&forward_input_last_rx);
		forward_input_seen_rx = true;
	}

	return count;
}


/**
 * @brief select and enable the UART named by -u
 *
 * @param index zero-based APBUART index in bus scan order
 *
 * @return true when the device was found and enabled
 *
 * Reads the read-only FIFOs-available bit of the control register and
 * selects FIFO debug mode on hardware that reports it, loop-back mode
 * otherwise, then enables forwarding. The mode is applied to the
 * control register when the target is resumed.
 */

bool forward_select(uint32_t index)
{
	struct forward_dev *dev;

	char name[16];


	snprintf(name, sizeof(name), "uart%u", index);

	dev = forward_get(name);
	if (!dev)
		return false;

	if (ioread32(dev->base + APBUART_CTRL) & APBUART_CTRL_FA)
		dev->mode = FORWARD_MODE_DEBUG;
	else
		dev->mode = FORWARD_MODE_LOOPBACK;

	dev->enabled = true;

	return true;
}


/**
 * @brief apply the forwarding mode to the enabled UARTs
 *
 * Writes the control register of every enabled forwarding device with
 * the bits its mode needs: FIFO debug mode with the debug and flow
 * control bits, loop-back mode with the loop-back bit, and the
 * transmitter and receiver in both. The target is resumed after the
 * boot UART cycle has cleared the control registers, so the mode has to
 * be re-applied there.
 */

void forward_apply_mode(void)
{
	uint32_t i;
	uint32_t ctrl;


	for (i = 0; i < forward_dev_count; i++) {
		if (!forward_devs[i].enabled)
			continue;

		if (forward_devs[i].mode == FORWARD_MODE_DEBUG) {
			ctrl = APBUART_CTRL_FA | APBUART_CTRL_DB |
			       APBUART_CTRL_FL | APBUART_CTRL_TE_RE;
		} else if (forward_devs[i].mode == FORWARD_MODE_LOOPBACK) {
			ctrl = APBUART_CTRL_FA | APBUART_CTRL_LB | APBUART_CTRL_TE_RE;
		} else {
			continue;
		}

		iowrite32(forward_devs[i].base + APBUART_CTRL, ctrl);
	}
}


/**
 * @brief forward command
 *
 * @param command the command name, always "forward"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * Without a parameter or with "list" the enabled devices are printed.
 * The remaining forms enable, disable or select the mode of the APBUART
 * instance named by an 'info sys' instance name (uartN), or start an
 * interruptible forwarding loop until SIGINT.
 */

void cli_forward(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	enum forward_mode mode;

	struct forward_dev *dev;


	(void)command;

	if (param_count == 0) {
		forward_list();
		return;
	}

	if (strcmp(params[0], "list") == 0) {
		if (param_count != 1) {
			printf("  wrong # args: should be \"forward\"\n");
			return;
		}

		forward_list();
		return;
	}

	if (strcmp(params[0], "start") == 0) {
		forward_start(param_count, params);
		return;
	}

	if (strcmp(params[0], "enable") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"forward device\"\n");
			return;
		}

		dev = forward_get(params[1]);
		if (!dev) {
			printf("  Device not found!\n");
			return;
		}

		dev->enabled = true;

		printf("  I/O forwarding to uart%u enabled\n", dev->index);
		return;
	}

	if (strcmp(params[0], "disable") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"forward device\"\n");
			return;
		}

		dev = forward_get(params[1]);
		if (!dev) {
			printf("  Device not found!\n");
			return;
		}

		dev->enabled = false;

		printf("  I/O forwarding to uart%u disabled\n", dev->index);
		return;
	}

	if (strcmp(params[0], "mode") == 0) {
		if (param_count != 3) {
			printf("  wrong # args: should be \"forward mode device mode\"\n");
			return;
		}

		if (strcmp(params[2], "loopback") == 0) {
			mode = FORWARD_MODE_LOOPBACK;
		} else if (strcmp(params[2], "debug") == 0) {
			mode = FORWARD_MODE_DEBUG;
		} else if (strcmp(params[2], "none") == 0) {
			mode = FORWARD_MODE_NONE;
		} else {
			printf("  Bad argument \"%s\" : Argument not in "
			       "valid set of arguments\n", params[2]);
			return;
		}

		dev = forward_get(params[1]);
		if (!dev) {
			printf("  Device not found!\n");
			return;
		}

		dev->mode = mode;

		printf("  I/O forwarding set mode successful\n");
		return;
	}

	if (strcmp(params[0], "input") == 0) {
		if (param_count != 2) {
			printf("  wrong # args: should be \"forward input file|off\"\n");
			return;
		}

		if (strcmp(params[1], "off") == 0)
			forward_input_close();
		else
			forward_input_open(params[1]);

		return;
	}

	printf("  wrong # args: should be \"forward\"\n");
}
