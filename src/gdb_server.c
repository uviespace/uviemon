/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_server.c
 *
 * @brief GDB Remote Serial Protocol server core
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <gdb_rsp.h>
#include <gdb_server.h>
#include <gdb_sparc.h>


#define GDB_SERVER_INPUT_BUFFER		512

#define GDB_SERVER_ACK_TIMEOUT_MS	1000

#define GDB_SERVER_WRITE_TIMEOUT_MS	1000

#define GDB_SERVER_MAX_RETRIES		5

#define GDB_SERVER_SPARC_BREAK_INSTR	0x91d02001u

#define GDB_SERVER_EXIT_LOOP_LIMIT	5000

struct gdb_breakpoint {
	uint32_t type;
	uint32_t addr;
	uint32_t kind;
	uint32_t original;
	bool patched;
	struct gdb_breakpoint *next;
};

struct gdb_server {
	struct gdb_target_ops ops;
	enum gdb_server_state state;
	int listen_fd;
	int client_fd;
	int port;
	int last_errno;

	uint8_t input[GDB_SERVER_INPUT_BUFFER];
	size_t input_pos;
	size_t input_length;

	struct gdb_rsp_parser parser;

	char reply[GDB_RSP_MAX_PAYLOAD + 1];
	size_t reply_length;
	bool reply_overflow;
	bool skip_reply;

	char frame[GDB_RSP_MAX_PAYLOAD + 6];

	uint32_t packet_size;
	bool no_ack;
	bool pending_no_ack;
	bool extended;
	bool kill;

	uint8_t last_signal;
	uint8_t stop_signal;
	uint32_t stop_thread;

	bool has_selected_thread;
	uint32_t selected_thread;

	bool pending_interrupt;
	bool connection_lost;

	bool monitor_had_output;
	char monitor_last_char;

	struct gdb_breakpoint *breakpoints;
};

static uint64_t gdb_server_time_ms(void);
static int server_send_payload(struct gdb_server *server, const char *payload, size_t length);
static void server_clear_breakpoints(struct gdb_server *server);
static int server_bp_insert(struct gdb_server *server, uint32_t addr, uint32_t kind);
static int server_bp_remove(struct gdb_server *server, uint32_t addr);
static void server_monitor_emit(void *emit_ctx, const char *text, size_t length);
static int server_memory_read(struct gdb_server *server, uint32_t thread_id, uint32_t addr,
			      uint8_t *buffer, size_t length);
static int server_memory_write(struct gdb_server *server, uint32_t thread_id, uint32_t addr,
			       const uint8_t *buffer, size_t length);


static uint64_t gdb_server_time_ms(void)
{
	struct timespec ts;


	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;

	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)(ts.tv_nsec / 1000000);
}


static int server_set_nonblocking(int fd)
{
	int flags;


	flags = fcntl(fd, F_GETFL, 0);
	if (flags < 0)
		return -1;

	if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
		return -1;

	return 0;
}


static int hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';

	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;

	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;

	return -1;
}


static int parse_hex_span(const char *text, size_t length, uint32_t *value)
{
	uint64_t acc;

	size_t i;

	int digit;


	if (!text || !value || !length)
		return -1;

	acc = 0;

	for (i = 0; i < length; i++) {
		digit = hex_digit(text[i]);
		if (digit < 0)
			return -1;

		acc = (acc << 4) | (uint64_t)digit;
		if (acc > 0xffffffffULL)
			return -1;
	}

	(*value) = (uint32_t)acc;

	return 0;
}


static void server_reply_reset(struct gdb_server *server)
{
	server->reply_length   = 0;
	server->reply[0]       = '\0';
	server->reply_overflow = false;
	server->skip_reply     = false;
}


static int server_reply_append(struct gdb_server *server, const void *data, size_t length)
{
	if (!server || (!data && length))
		return -1;

	if (length > GDB_RSP_MAX_PAYLOAD - server->reply_length) {
		server->reply_overflow = true;

		return -1;
	}

	if (length)
		memcpy(server->reply + server->reply_length, data, length);

	server->reply_length += length;
	server->reply[server->reply_length] = '\0';

	return 0;
}


static int server_reply_text(struct gdb_server *server, const char *text)
{
	if (!text)
		return -1;

	return server_reply_append(server, text, strlen(text));
}


static int server_reply_printf(struct gdb_server *server, const char *format, ...)
{
	va_list args;
	size_t available;
	int written;


	if (!server || !format)
		return -1;

	available = GDB_RSP_MAX_PAYLOAD - server->reply_length;
	va_start(args, format);
	written = vsnprintf(server->reply + server->reply_length, available + 1, format, args);
	va_end(args);

	if (written < 0 || (size_t)written > available) {
		server->reply_overflow = true;

		return -1;
	}

	server->reply_length += (size_t)written;

	return 0;
}


static int server_reply_hex(struct gdb_server *server, const uint8_t *bytes, size_t length)
{
	static const char digits[] = "0123456789abcdef";

	size_t i;

	size_t j;


	if (!server || (!bytes && length))
		return -1;

	if (length > (GDB_RSP_MAX_PAYLOAD - server->reply_length) / 2) {
		server->reply_overflow = true;

		return -1;
	}

	j = server->reply_length;

	for (i = 0; i < length; i++) {
		server->reply[j++] = digits[bytes[i] >> 4];
		server->reply[j++] = digits[bytes[i] & 0x0f];
	}

	server->reply_length = j;
	server->reply[j] = '\0';

	return 0;
}


static uint32_t server_thread_count(struct gdb_server *server)
{
	if (server->ops.thread_count)
		return server->ops.thread_count(server->ops.ctx);

	return 1;
}


static uint32_t server_current_thread(struct gdb_server *server)
{
	uint32_t count;
	uint32_t tid;


	count = server_thread_count(server);

	if (server->ops.current_thread) {
		tid = server->ops.current_thread(server->ops.ctx);
		if (tid >= 1 && tid <= count)
			return tid;

		return 0;
	}

	return count ? 1 : 0;
}


static bool server_thread_valid(struct gdb_server *server, uint32_t tid)
{
	uint32_t count;


	count = server_thread_count(server);

	return tid >= 1 && tid <= count;
}


static bool server_resolve_thread(struct gdb_server *server, uint32_t *tid)
{
	uint32_t resolved;


	if (server->has_selected_thread)
		resolved = server->selected_thread;
	else
		resolved = server_current_thread(server);

	if (!resolved || !server_thread_valid(server, resolved))
		return false;

	(*tid) = resolved;

	return true;
}


static uint32_t server_cleanup_thread(struct gdb_server *server)
{
	uint32_t tid;


	if (server_resolve_thread(server, &tid))
		return tid;

	if (server_thread_count(server))
		return 1;

	return 1;
}


static uint32_t word_from_be(const uint8_t bytes[4])
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
	       ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}


static void word_to_be(uint32_t word, uint8_t bytes[4])
{
	bytes[0] = (uint8_t)(word >> 24);
	bytes[1] = (uint8_t)(word >> 16);
	bytes[2] = (uint8_t)(word >> 8);
	bytes[3] = (uint8_t)word;
}


static int server_memory_read_raw(struct gdb_server *server, uint32_t thread_id,
				  uint32_t addr, uint8_t *buffer, size_t length)
{
	if (!server->ops.read_memory)
		return -1;

	return server->ops.read_memory(server->ops.ctx, thread_id, addr, buffer, length);
}


static int server_memory_write_raw(struct gdb_server *server, uint32_t thread_id,
				   uint32_t addr, const uint8_t *buffer, size_t length)
{
	if (!server->ops.write_memory)
		return -1;

	return server->ops.write_memory(server->ops.ctx, thread_id, addr, buffer, length);
}


static int server_sync_cache(struct gdb_server *server)
{
	if (!server->ops.sync_instruction_cache)
		return 0;

	return server->ops.sync_instruction_cache(server->ops.ctx);
}


static bool breakpoint_overlaps(uint32_t bp_addr, uint32_t addr, size_t length)
{
	uint64_t start;
	uint64_t end;
	uint64_t bp_start;
	uint64_t bp_end;


	start    = addr;
	end      = start + length;
	bp_start = bp_addr;
	bp_end   = bp_start + 4;

	return bp_start < end && start < bp_end;
}


static struct gdb_breakpoint *server_bp_find(struct gdb_server *server, uint32_t type,
					     uint32_t addr)
{
	struct gdb_breakpoint *bp;


	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type == type && bp->addr == addr)
			return bp;
	}

	return NULL;
}


static void server_clear_breakpoints(struct gdb_server *server)
{
	struct gdb_breakpoint *bp;
	struct gdb_breakpoint *next;

	uint8_t bytes[4];

	uint32_t tid;

	bool patched;


	bp = server->breakpoints;
	server->breakpoints = NULL;
	patched = false;
	tid = server_cleanup_thread(server);

	while (bp) {
		next = bp->next;

		if (bp->patched) {
			word_to_be(bp->original, bytes);
			if (server_memory_write_raw(server, tid, bp->addr, bytes, 4) == 0)
				patched = true;
		}

		free(bp);
		bp = next;
	}

	if (patched)
		(void)server_sync_cache(server);
}


static int server_bp_insert(struct gdb_server *server, uint32_t addr, uint32_t kind)
{
	struct gdb_breakpoint *bp;

	uint8_t original[4];
	uint8_t trap[4];
	uint8_t verify[4];

	uint32_t word;
	uint32_t tid;
	uint32_t trap_word;

	int ret;


	if (!server->ops.read_memory || !server->ops.write_memory)
		return -2;

	if (server_bp_find(server, 0, addr))
		return 0;

	tid = server_cleanup_thread(server);

	if (server_memory_read_raw(server, tid, addr, original, 4) != 0)
		return -2;

	word = word_from_be(original);
	trap_word = GDB_SERVER_SPARC_BREAK_INSTR;
	word_to_be(trap_word, trap);

	bp = calloc(1, sizeof(*bp));
	if (!bp)
		return -3;

	bp->type     = 0;
	bp->addr     = addr;
	bp->kind     = kind;
	bp->original = word;

	if (server_memory_write_raw(server, tid, addr, trap, 4) != 0) {
		free(bp);

		return -2;
	}

	if (server_memory_read_raw(server, tid, addr, verify, 4) != 0 ||
	    memcmp(verify, trap, 4) != 0) {
		word_to_be(word, original);
		(void)server_memory_write_raw(server, tid, addr, original, 4);
		free(bp);

		return -2;
	}

	ret = server_sync_cache(server);
	if (ret != 0) {
		word_to_be(word, original);
		(void)server_memory_write_raw(server, tid, addr, original, 4);
		free(bp);

		return -2;
	}

	bp->patched = true;
	bp->next = server->breakpoints;
	server->breakpoints = bp;

	return 0;
}


static int server_bp_remove(struct gdb_server *server, uint32_t addr)
{
	struct gdb_breakpoint *bp;
	struct gdb_breakpoint *prev;
	struct gdb_breakpoint *found;

	uint8_t original[4];

	uint32_t tid;


	prev  = NULL;
	found = NULL;

	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type == 0 && bp->addr == addr) {
			found = bp;
			break;
		}

		prev = bp;
	}

	if (!found)
		return -1;

	tid = server_cleanup_thread(server);

	if (found->patched) {
		word_to_be(found->original, original);
		if (server_memory_write_raw(server, tid, found->addr, original, 4) != 0)
			return -2;

		found->patched = false;

		if (server_sync_cache(server) != 0)
			return -2;
	}

	if (prev)
		prev->next = found->next;
	else
		server->breakpoints = found->next;

	free(found);

	return 0;
}


static int server_memory_read(struct gdb_server *server, uint32_t thread_id, uint32_t addr,
			      uint8_t *buffer, size_t length)
{
	struct gdb_breakpoint *bp;

	uint8_t original[4];

	uint64_t start;
	uint64_t end;
	uint64_t bp_start;
	uint64_t bp_end;
	uint64_t over_start;
	uint64_t over_end;
	uint64_t i;


	if (!length)
		return 0;

	if (server_memory_read_raw(server, thread_id, addr, buffer, length) != 0)
		return -1;

	start = addr;
	end   = start + length;

	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type != 0 || !bp->patched)
			continue;

		bp_start = bp->addr;
		bp_end   = bp_start + 4;

		if (!breakpoint_overlaps(bp->addr, addr, length))
			continue;

		word_to_be(bp->original, original);

		over_start = bp_start > start ? bp_start : start;
		over_end   = bp_end < end ? bp_end : end;

		for (i = over_start; i < over_end; i++)
			buffer[i - start] = original[i - bp_start];
	}

	return 0;
}


static void server_repatch_overlaps(struct gdb_server *server, uint32_t thread_id,
				    uint32_t addr, size_t length)
{
	struct gdb_breakpoint *bp;

	uint8_t trap[4];

	uint32_t trap_word;

	bool patched;


	patched = false;
	trap_word = GDB_SERVER_SPARC_BREAK_INSTR;
	word_to_be(trap_word, trap);

	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type != 0 || bp->patched)
			continue;

		if (!breakpoint_overlaps(bp->addr, addr, length))
			continue;

		if (server_memory_write_raw(server, thread_id, bp->addr, trap, 4) == 0) {
			bp->patched = true;
			patched = true;
		}
	}

	if (patched)
		(void)server_sync_cache(server);
}


static int server_memory_write(struct gdb_server *server, uint32_t thread_id, uint32_t addr,
			       const uint8_t *buffer, size_t length)
{
	struct gdb_breakpoint *bp;

	uint8_t restore[4];
	uint8_t trap[4];
	uint8_t new_original[4];
	uint8_t verify[4];

	uint32_t trap_word;

	bool overlap;


	if (!length)
		return 0;

	if (!server->ops.read_memory || !server->ops.write_memory)
		return -1;

	overlap = false;

	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type == 0 && breakpoint_overlaps(bp->addr, addr, length)) {
			overlap = true;

			if (!bp->patched)
				continue;

			word_to_be(bp->original, restore);
			if (server_memory_write_raw(server, thread_id, bp->addr, restore, 4) != 0) {
				server_repatch_overlaps(server, thread_id, addr, length);

				return -1;
			}

			bp->patched = false;
		}
	}

	if (server_memory_write_raw(server, thread_id, addr, buffer, length) != 0) {
		server_repatch_overlaps(server, thread_id, addr, length);

		return -1;
	}

	if (!overlap)
		return 0;

	trap_word = GDB_SERVER_SPARC_BREAK_INSTR;
	word_to_be(trap_word, trap);

	for (bp = server->breakpoints; bp; bp = bp->next) {
		if (bp->type != 0 || !breakpoint_overlaps(bp->addr, addr, length))
			continue;

		if (server_memory_read_raw(server, thread_id, bp->addr, new_original, 4) != 0) {
			server_repatch_overlaps(server, thread_id, addr, length);

			return -1;
		}

		bp->original = word_from_be(new_original);

		if (server_memory_write_raw(server, thread_id, bp->addr, trap, 4) != 0) {
			server_repatch_overlaps(server, thread_id, addr, length);

			return -1;
		}

		if (server_memory_read_raw(server, thread_id, bp->addr, verify, 4) != 0 ||
		    memcmp(verify, trap, 4) != 0) {
			server_repatch_overlaps(server, thread_id, addr, length);

			return -1;
		}

		bp->patched = true;
	}

	if (server_sync_cache(server) != 0)
		return -1;

	return 0;
}


static int server_write_all(struct gdb_server *server, const void *data, size_t length,
			    uint32_t timeout_ms)
{
	const uint8_t *bytes;

	uint64_t deadline;
	uint64_t now;

	size_t sent;

	ssize_t written;

	int ret;

	int remaining;

	struct pollfd pfd;


	bytes = data;
	sent  = 0;

	if (server->client_fd < 0)
		return -1;

	deadline = gdb_server_time_ms() + timeout_ms;

	while (sent < length) {
		written = send(server->client_fd, bytes + sent, length - sent, MSG_NOSIGNAL);
		if (written > 0) {
			sent += (size_t)written;
			continue;
		}

		if (written < 0 && errno == EINTR)
			continue;

		if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
			return -1;

		now = gdb_server_time_ms();
		if (now >= deadline)
			return -1;

		remaining = (int)(deadline - now);
		if (remaining > 1000)
			remaining = 1000;

		pfd.fd      = server->client_fd;
		pfd.events  = POLLOUT;
		pfd.revents = 0;

		ret = poll(&pfd, 1, remaining);
		if (ret < 0) {
			if (errno == EINTR)
				continue;

			return -1;
		}

		if (ret == 0)
			continue;

		if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
			return -1;
	}

	return 0;
}


static int server_send_raw(struct gdb_server *server, uint8_t byte)
{
	return server_write_all(server, &byte, 1, GDB_SERVER_WRITE_TIMEOUT_MS);
}


static int server_wait_ack(struct gdb_server *server)
{
	uint64_t deadline;
	uint64_t now;

	uint8_t byte;

	ssize_t r;

	int ret;

	int remaining;

	struct pollfd pfd;


	deadline = gdb_server_time_ms() + GDB_SERVER_ACK_TIMEOUT_MS;

	while (1) {
		now = gdb_server_time_ms();
		if (now >= deadline)
			return -1;

		remaining = (int)(deadline - now);
		if (remaining > 1000)
			remaining = 1000;

		pfd.fd      = server->client_fd;
		pfd.events  = POLLIN;
		pfd.revents = 0;

		ret = poll(&pfd, 1, remaining);
		if (ret < 0) {
			if (errno == EINTR)
				continue;

			return -1;
		}

		if (ret == 0)
			continue;

		if (pfd.revents & (POLLERR | POLLNVAL))
			return -1;

		if (!(pfd.revents & (POLLIN | POLLHUP)))
			continue;

		r = recv(server->client_fd, &byte, 1, 0);
		if (r < 0) {
			if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
				continue;

			return -1;
		}

		if (r == 0)
			return -1;

		if (byte == '+')
			return 0;

		if (byte == '-')
			return 1;

		if (byte == 0x03) {
			server->pending_interrupt = true;
			continue;
		}
	}
}


static int server_send_payload(struct gdb_server *server, const char *payload, size_t length)
{
	int frame_len;
	int ret;
	int attempt;


	if (!server || server->client_fd < 0 || length > GDB_RSP_MAX_PAYLOAD)
		return -1;

	frame_len = gdb_rsp_frame(server->frame, sizeof(server->frame), payload, length);
	if (frame_len < 0)
		return -1;

	if (server->no_ack)
		return server_write_all(server, server->frame, (size_t)frame_len,
					GDB_SERVER_WRITE_TIMEOUT_MS);

	for (attempt = 0; attempt < GDB_SERVER_MAX_RETRIES; attempt++) {
		if (server_write_all(server, server->frame, (size_t)frame_len,
				     GDB_SERVER_WRITE_TIMEOUT_MS) != 0)
			return -1;

		ret = server_wait_ack(server);
		if (ret == 0)
			return 0;

		if (ret < 0)
			return -1;
	}

	return -1;
}


static int server_fill_input(struct gdb_server *server)
{
	ssize_t r;


	if (server->input_pos < server->input_length)
		return 1;

	if (server->client_fd < 0)
		return -1;

	while (1) {
		r = recv(server->client_fd, server->input, sizeof(server->input), 0);
		if (r < 0) {
			if (errno == EINTR)
				continue;

			if (errno == EAGAIN || errno == EWOULDBLOCK)
				return 0;

			return -1;
		}

		if (r == 0)
			return -1;

		server->input_pos    = 0;
		server->input_length = (size_t)r;

		return 1;
	}
}


static void server_reset_connection(struct gdb_server *server)
{
	server->input_pos        = 0;
	server->input_length     = 0;
	server->reply_length     = 0;
	server->reply[0]         = '\0';
	server->reply_overflow   = false;
	server->skip_reply       = false;
	server->packet_size      = GDB_RSP_MAX_PAYLOAD;
	server->no_ack           = false;
	server->pending_no_ack   = false;
	server->extended         = false;
	server->kill             = false;
	server->last_signal      = 5;
	server->stop_signal      = 5;
	server->stop_thread      = 0;
	server->has_selected_thread = false;
	server->selected_thread  = 0;
	server->pending_interrupt = false;
	server->connection_lost  = false;
	server->monitor_had_output = false;
	server->monitor_last_char = 0;

	gdb_rsp_parser_reset(&server->parser);
}


static void server_close_client(struct gdb_server *server)
{
	if (server->client_fd >= 0) {
		close(server->client_fd);
		server->client_fd = -1;
	}
}


static void server_disconnect(struct gdb_server *server)
{
	server_clear_breakpoints(server);
	server_close_client(server);

	if (server->listen_fd >= 0)
		server->state = GDB_SERVER_WAITING;
	else
		server->state = GDB_SERVER_STOPPED;

	server_reset_connection(server);
}


static int server_accept(struct gdb_server *server)
{
	struct sockaddr_in address;

	socklen_t length;

	int fd;
	int one;


	length = sizeof(address);
	fd = accept(server->listen_fd, (struct sockaddr *)&address, &length);
	if (fd < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
			return 0;

		server->last_errno = errno;

		return -1;
	}

	if (server_set_nonblocking(fd) != 0) {
		close(fd);

		return -1;
	}

	one = 1;
	setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	server->client_fd = fd;
	server->state     = GDB_SERVER_CONNECTED;
	server_reset_connection(server);

	if (server->ops.attach)
		(void)server->ops.attach(server->ops.ctx);

	return 1;
}


static void server_append_stop_reply(struct gdb_server *server, uint8_t signal,
				     uint32_t thread_id, bool full)
{
	uint32_t reg;
	uint32_t value;

	static const uint32_t ranges[2][2] = {{0, 32}, {64, 72}};
	uint32_t r;
	uint32_t first;
	uint32_t end;


	if (server->kill) {
		server_reply_text(server, "W00");

		return;
	}

	if (!full) {
		server_reply_printf(server, "T%02x", signal);

		return;
	}

	server_reply_printf(server, "T%02x", signal);

	if (thread_id)
		server_reply_printf(server, "thread:%08x;", thread_id);

	if (!server->ops.read_register)
		return;

	for (r = 0; r < 2; r++) {
		first = ranges[r][0];
		end   = ranges[r][1];

		for (reg = first; reg < end; reg++) {
			if (server->ops.read_register(server->ops.ctx, thread_id, reg,
						      &value) != 0)
				continue;

			server_reply_printf(server, "%02x:%08x;", reg, value);
		}
	}
}


static int server_wait_stopped(struct gdb_server *server, uint8_t *signal, uint32_t *thread_id)
{
	uint8_t byte;
	uint8_t polled_signal;
	uint32_t polled_thread;

	enum gdb_rsp_event event;

	bool interrupted;
	bool lost;

	int ret;
	int timeout_loops;

	struct pollfd pfd;


	interrupted = false;
	lost        = false;
	timeout_loops = 0;

	while (1) {
		polled_signal = 0;
		polled_thread = 0;

		if (server->ops.poll_stop) {
			ret = server->ops.poll_stop(server->ops.ctx, &polled_thread,
						    &polled_signal);
			if (ret < 0)
				return -1;

			if (ret == 1) {
				if (server->connection_lost || lost)
					return -2;

				if (interrupted)
					(*signal) = 2;
				else
					(*signal) = polled_signal;

				if (polled_thread && server_thread_valid(server, polled_thread))
					(*thread_id) = polled_thread;
				else if (!server_resolve_thread(server, thread_id))
					(*thread_id) = server_current_thread(server);

				return 0;
			}
		} else {
			return -1;
		}

		if (server->connection_lost || lost) {
			if (!interrupted) {
				interrupted = true;
				if (server->ops.interrupt)
					server->ops.interrupt(server->ops.ctx);
			}

			if (++timeout_loops > GDB_SERVER_EXIT_LOOP_LIMIT)
				return -2;

			usleep(1000);
			continue;
		}

		ret = server_fill_input(server);
		if (ret < 0) {
			lost = true;
			server->connection_lost = true;
			continue;
		}

		if (ret > 0) {
			while (server->input_pos < server->input_length) {
				byte = server->input[server->input_pos++];
				event = gdb_rsp_parser_byte(&server->parser, byte);

				if (event == GDB_RSP_EVENT_INTERRUPT) {
					if (!interrupted) {
						interrupted = true;
						if (server->ops.interrupt)
							server->ops.interrupt(server->ops.ctx);
					}
				} else if (event == GDB_RSP_EVENT_PACKET ||
					   event == GDB_RSP_EVENT_ERROR ||
					   event == GDB_RSP_EVENT_CHECKSUM_ERROR) {
					gdb_rsp_parser_reset(&server->parser);
				}
			}

			continue;
		}

		pfd.fd      = server->client_fd;
		pfd.events  = POLLIN;
		pfd.revents = 0;

		ret = poll(&pfd, 1, 1);
		if (ret < 0 && errno != EINTR)
			return -1;
	}
}


static int server_do_resume(struct gdb_server *server, uint32_t thread_id, bool step,
			    bool address_given, uint32_t address)
{
	uint8_t signal;
	uint32_t stop_thread;

	int ret;


	if (!server->ops.resume || !server->ops.poll_stop)
		return -2;

	if (address_given) {
		if (!server->ops.write_register)
			return -2;

		if (server->ops.write_register(server->ops.ctx, thread_id, GDB_SPARC_REG_PC,
					       address) != 0)
			return -2;

		if (server->ops.write_register(server->ops.ctx, thread_id, GDB_SPARC_REG_NPC,
					       address + 4) != 0)
			return -2;
	}

	server->kill              = false;
	server->pending_interrupt = false;

	if (server->ops.resume(server->ops.ctx, thread_id, step) != 0)
		return -2;

	signal      = 0;
	stop_thread = 0;

	ret = server_wait_stopped(server, &signal, &stop_thread);
	if (ret == -2)
		return -3;

	if (ret != 0)
		return -2;

	server->last_signal = signal;
	server->stop_signal = signal;
	server->stop_thread = stop_thread;

	server_append_stop_reply(server, signal, stop_thread, true);

	return 0;
}


static void server_reply_error(struct gdb_server *server, const char *code)
{
	server_reply_reset(server);
	server_reply_text(server, code);
}


static void handle_question(struct gdb_server *server)
{
	uint8_t signal;
	uint32_t tid;

	int ret;


	signal = server->last_signal;

	if (server->pending_interrupt) {
		server->pending_interrupt = false;
		signal = 2;
		server->last_signal = signal;
	}

	if (!server->kill && server->ops.poll_stop) {
		uint8_t polled_signal;
		uint32_t polled_tid;


		polled_signal = signal;
		polled_tid    = 0;

		ret = server->ops.poll_stop(server->ops.ctx, &polled_tid, &polled_signal);
		if (ret == 1) {
			signal = polled_signal;
			server->last_signal = signal;
			if (polled_tid && server_thread_valid(server, polled_tid))
				server->stop_thread = polled_tid;
		}
	}

	if (server->kill) {
		server_reply_text(server, "W00");

		return;
	}

	tid = server->stop_thread;
	if (!tid || !server_thread_valid(server, tid)) {
		if (server->has_selected_thread)
			tid = server->selected_thread;
		else
			tid = server_current_thread(server);
	}

	server_reply_printf(server, "T%02x", signal);
	if (tid)
		server_reply_printf(server, "thread:%08x;", tid);
}


static void handle_extended(struct gdb_server *server)
{
	server->extended = true;
	server_reply_text(server, "OK");
}


static void handle_continue(struct gdb_server *server, const char *payload, size_t length,
			    bool step, bool with_signal)
{
	const char *text;
	const char *cursor;
	const char *separator;

	uint32_t address;
	uint32_t tid;
	uint32_t signal_value;

	size_t span;

	int ret;

	bool address_given;

	const char *error_malformed;
	const char *error_resume;


	text = payload + 1;
	address_given = false;
	address = 0;

	if (step) {
		error_malformed = "E25";
		error_resume    = "E26";
	} else {
		error_malformed = "E01";
		error_resume    = "E03";
	}

	if (with_signal) {
		separator = NULL;
		for (cursor = text; cursor < payload + length; cursor++) {
			if ((*cursor) == ';') {
				separator = cursor;
				break;
			}
		}

		if (separator == NULL) {
			span = (size_t)((payload + length) - text);
			if (parse_hex_span(text, span, &signal_value) != 0 ||
			    signal_value > 0xff) {
				server_reply_error(server, error_malformed);

				return;
			}

			text = payload + length;
		} else {
			span = (size_t)(separator - text);
			if (parse_hex_span(text, span, &signal_value) != 0 ||
			    signal_value > 0xff) {
				server_reply_error(server, error_malformed);

				return;
			}

			text = separator + 1;
		}

		if (text < payload + length) {
			span = (size_t)((payload + length) - text);
			if (parse_hex_span(text, span, &address) != 0) {
				server_reply_error(server, step ? "E25" : "E02");

				return;
			}

			address_given = true;
		}
	} else if (length > 1) {
		span = length - 1;
		if (parse_hex_span(text, span, &address) != 0) {
			server_reply_error(server, error_malformed);

			return;
		}

		address_given = true;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, error_resume);

		return;
	}

	ret = server_do_resume(server, tid, step, address_given, address);
	if (ret == -3)
		return;

	if (ret != 0)
		server_reply_error(server, error_resume);
}


static void handle_get_registers(struct gdb_server *server)
{
	uint32_t reg;
	uint32_t value;
	uint32_t tid;


	if (!server->ops.read_register) {
		server_reply_error(server, "E07");

		return;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E05");

		return;
	}

	for (reg = 0; reg < GDB_SERVER_SPARC_REG_COUNT; reg++) {
		if (server->ops.read_register(server->ops.ctx, tid, reg, &value) != 0) {
			server_reply_error(server, "E07");

			return;
		}

		if (server_reply_printf(server, "%08x", value) != 0) {
			server_reply_error(server, "E07");

			return;
		}
	}
}


static void handle_set_registers(struct gdb_server *server, const char *payload, size_t length)
{
	uint32_t values[GDB_SERVER_SPARC_REG_COUNT];

	uint32_t reg;
	uint32_t value;
	uint32_t tid;

	size_t offset;

	const char *text;


	if (!server->ops.write_register) {
		server_reply_error(server, "E06");

		return;
	}

	text   = payload + 1;
	offset = 0;

	if (length < 1 + GDB_SERVER_SPARC_REG_COUNT * 8) {
		server_reply_error(server, "E06");

		return;
	}

	if (length != 1 + GDB_SERVER_SPARC_REG_COUNT * 8) {
		server_reply_error(server, "E06");

		return;
	}

	for (reg = 0; reg < GDB_SERVER_SPARC_REG_COUNT; reg++) {
		if (parse_hex_span(text + offset, 8, &value) != 0) {
			server_reply_error(server, "E06");

			return;
		}

		values[reg] = value;
		offset += 8;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E05");

		return;
	}

	for (reg = 0; reg < GDB_SERVER_SPARC_REG_COUNT; reg++) {
		if (server->ops.write_register(server->ops.ctx, tid, reg, values[reg]) != 0) {
			server_reply_error(server, "E06");

			return;
		}
	}

	server_reply_text(server, "OK");
}


static void handle_read_register(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	const char *equals;

	uint32_t reg;
	uint32_t value;
	uint32_t tid;

	size_t span;


	text = payload + 1;
	if (length <= 1) {
		server_reply_error(server, "E18");

		return;
	}

	equals = NULL;

	if (payload[0] == 'P') {
		for (text = payload + 1; text < payload + length; text++) {
			if ((*text) == '=') {
				equals = text;
				break;
			}
		}

		if (!equals) {
			server_reply_error(server, "E19");

			return;
		}

		span = (size_t)(equals - (payload + 1));
		if (parse_hex_span(payload + 1, span, &reg) != 0 ||
		    reg >= GDB_SERVER_SPARC_REG_COUNT) {
			server_reply_error(server, "E18");

			return;
		}

		if (!server_resolve_thread(server, &tid)) {
			server_reply_error(server, "E17");

			return;
		}

		if (!server->ops.write_register) {
			server_reply_error(server, "E20");

			return;
		}

		text = equals + 1;
		span = (size_t)((payload + length) - text);
		if (parse_hex_span(text, span, &value) != 0) {
			server_reply_error(server, "E19");

			return;
		}

		if (server->ops.write_register(server->ops.ctx, tid, reg, value) != 0) {
			server_reply_error(server, "E20");

			return;
		}

		server_reply_text(server, "OK");

		return;
	}

	text = payload + 1;
	span = length - 1;

	if (parse_hex_span(text, span, &reg) != 0 ||
	    reg >= GDB_SERVER_SPARC_REG_COUNT) {
		server_reply_error(server, "E18");

		return;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E17");

		return;
	}

	if (!server->ops.read_register) {
		server_reply_error(server, "E21");

		return;
	}

	if (server->ops.read_register(server->ops.ctx, tid, reg, &value) != 0) {
		server_reply_error(server, "E21");

		return;
	}

	server_reply_printf(server, "%08x", value);
}


static void handle_memory_read(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	const char *comma;

	uint32_t addr;
	uint32_t len;
	uint32_t tid;

	uint8_t *buffer;

	size_t span;

	size_t i;

	int ret;

	uint32_t effective_size;

	const char *cursor;


	text = payload + 1;
	comma = NULL;

	for (cursor = text; cursor < payload + length; cursor++) {
		if ((*cursor) == ',') {
			comma = cursor;
			break;
		}
	}

	if (!comma) {
		server_reply_error(server, "E12");

		return;
	}

	span = (size_t)(comma - text);
	if (parse_hex_span(text, span, &addr) != 0) {
		server_reply_error(server, "E11");

		return;
	}

	text = comma + 1;
	span = (size_t)((payload + length) - text);
	if (parse_hex_span(text, span, &len) != 0) {
		server_reply_error(server, "E12");

		return;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E11");

		return;
	}

	effective_size = server->packet_size;
	if (effective_size > GDB_RSP_MAX_PAYLOAD)
		effective_size = GDB_RSP_MAX_PAYLOAD;

	if ((uint64_t)len * 2 > effective_size) {
		server_reply_error(server, "E15");

		return;
	}

	if (len == 0) {
		server_reply_reset(server);

		return;
	}

	buffer = malloc(len);
	if (!buffer) {
		server_reply_error(server, "E16");

		return;
	}

	ret = server_memory_read(server, tid, addr, buffer, len);
	if (ret != 0) {
		free(buffer);
		server_reply_error(server, "E16");

		return;
	}

	for (i = 0; i < len; i++) {
		if (server_reply_hex(server, &buffer[i], 1) != 0)
			break;
	}

	free(buffer);

	if (server->reply_overflow)
		server_reply_error(server, "E15");
}


static void handle_memory_write_hex(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	const char *comma;
	const char *colon;

	uint32_t addr;
	uint32_t len;
	uint32_t tid;

	uint8_t *buffer;

	size_t i;

	int ret;

	size_t data_length;

	const char *cursor;


	text = payload + 1;
	comma = NULL;

	for (cursor = text; cursor < payload + length; cursor++) {
		if ((*cursor) == ',') {
			comma = cursor;
			break;
		}
	}

	if (!comma) {
		server_reply_error(server, "E12");

		return;
	}

	if (parse_hex_span(text, (size_t)(comma - text), &addr) != 0) {
		server_reply_error(server, "E11");

		return;
	}

	colon = NULL;
	for (cursor = comma + 1; cursor < payload + length; cursor++) {
		if ((*cursor) == ':') {
			colon = cursor;
			break;
		}
	}

	if (!colon) {
		server_reply_error(server, "E13");

		return;
	}

	if (parse_hex_span(comma + 1, (size_t)(colon - (comma + 1)), &len) != 0) {
		server_reply_error(server, "E13");

		return;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E11");

		return;
	}

	data_length = (size_t)((payload + length) - (colon + 1));
	if (data_length != (size_t)len * 2) {
		server_reply_error(server, "E14");

		return;
	}

	if (!len) {
		server_reply_text(server, "OK");

		return;
	}

	buffer = malloc(len);
	if (!buffer) {
		server_reply_error(server, "E14");

		return;
	}

	for (i = 0; i < len; i++) {
		int hi;
		int lo;


		hi = hex_digit(colon[1 + i * 2]);
		lo = hex_digit(colon[2 + i * 2]);

		if (hi < 0 || lo < 0) {
			free(buffer);
			server_reply_error(server, "E14");

			return;
		}

		buffer[i] = (uint8_t)((hi << 4) | lo);
	}

	ret = server_memory_write(server, tid, addr, buffer, len);
	free(buffer);

	if (ret != 0) {
		server_reply_error(server, "E14");

		return;
	}

	server_reply_text(server, "OK");
}


static void handle_memory_write_binary(struct gdb_server *server, const char *payload,
				       size_t length)
{
	const char *text;
	const char *comma;
	const char *colon;

	uint32_t addr;
	uint32_t len;
	uint32_t tid;

	size_t data_length;

	int ret;

	const char *cursor;


	text = payload + 1;
	comma = NULL;

	for (cursor = text; cursor < payload + length; cursor++) {
		if ((*cursor) == ',') {
			comma = cursor;
			break;
		}
	}

	if (!comma) {
		server_reply_error(server, "E40");

		return;
	}

	if (parse_hex_span(text, (size_t)(comma - text), &addr) != 0) {
		server_reply_error(server, "E39");

		return;
	}

	colon = NULL;
	for (cursor = comma + 1; cursor < payload + length; cursor++) {
		if ((*cursor) == ':') {
			colon = cursor;
			break;
		}
	}

	if (!colon) {
		server_reply_error(server, "E40");

		return;
	}

	if (parse_hex_span(comma + 1, (size_t)(colon - (comma + 1)), &len) != 0) {
		server_reply_error(server, "E39");

		return;
	}

	if (!server_resolve_thread(server, &tid)) {
		server_reply_error(server, "E39");

		return;
	}

	data_length = (size_t)((payload + length) - (colon + 1));
	if (data_length != (size_t)len) {
		server_reply_error(server, "E41");

		return;
	}

	if (!len) {
		server_reply_text(server, "OK");

		return;
	}

	ret = server_memory_write(server, tid, addr, (const uint8_t *)(colon + 1), len);
	if (ret != 0) {
		server_reply_error(server, "E42");

		return;
	}

	server_reply_text(server, "OK");
}


static void handle_thread_select(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	uint32_t tid;

	size_t span;

	int ret;

	bool all;


	if (length < 3 || (payload[1] != 'g' && payload[1] != 'c')) {
		server_reply_reset(server);

		return;
	}

	text = payload + 2;
	span = length - 2;

	all = false;

	if (span == 2 && text[0] == '-' && text[1] == '1') {
		all = true;
	} else if (parse_hex_span(text, span, &tid) == 0) {
		if (tid == 0)
			all = true;
		else if (!server_thread_valid(server, tid)) {
			server_reply_error(server, "E09");

			return;
		} else if (server->ops.select_thread) {
			ret = server->ops.select_thread(server->ops.ctx, tid);
			if (ret != 0) {
				server_reply_error(server, "E09");

				return;
			}

			server->selected_thread     = tid;
			server->has_selected_thread = true;

			server_reply_text(server, "OK");

			return;
		}
	} else {
		server_reply_error(server, "E10");

		return;
	}

	if (all) {
		server->has_selected_thread = false;
		server->selected_thread     = 0;
	}

	server_reply_text(server, "OK");
}


static void handle_thread_alive(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	uint32_t tid;

	size_t span;

	int ret;


	if (length <= 1) {
		server_reply_error(server, "E10");

		return;
	}

	text = payload + 1;
	span = length - 1;

	if (span == 2 && text[0] == '-' && text[1] == '1') {
		server_reply_text(server, "OK");

		return;
	}

	if (parse_hex_span(text, span, &tid) != 0) {
		server_reply_error(server, "E29");

		return;
	}

	if (tid == 0) {
		server_reply_text(server, "OK");

		return;
	}

	if (!server_thread_valid(server, tid)) {
		server_reply_error(server, "E29");

		return;
	}

	if (server->ops.select_thread) {
		ret = server->ops.select_thread(server->ops.ctx, tid);
		if (ret != 0) {
			server_reply_error(server, "E29");

			return;
		}
	}

	server_reply_text(server, "OK");
}


static void handle_breakpoint(struct gdb_server *server, const char *payload, size_t length)
{
	const char *text;
	const char *first_comma;
	const char *second_comma;
	const char *cursor;

	uint32_t type;
	uint32_t addr;
	uint32_t kind;

	size_t span;

	int ret;

	char type_char;


	if (length < 4)
		goto malformed;

	type_char = payload[1];
	if (type_char < '0' || type_char > '9')
		goto malformed;

	type = (uint32_t)(type_char - '0');

	first_comma = NULL;
	for (cursor = payload + 2; cursor < payload + length; cursor++) {
		if ((*cursor) == ',') {
			first_comma = cursor;
			break;
		}
	}

	if (!first_comma)
		goto malformed;

	second_comma = NULL;
	for (cursor = first_comma + 1; cursor < payload + length; cursor++) {
		if ((*cursor) == ',') {
			second_comma = cursor;
			break;
		}
	}

	if (!second_comma)
		goto malformed;

	text = payload + 2;

	span = (size_t)(first_comma - text);
	if (span != 0) {
		server_reply_error(server, "E43");

		return;
	}

	if (parse_hex_span(first_comma + 1, (size_t)(second_comma - (first_comma + 1)),
			   &addr) != 0) {
		server_reply_error(server, "E44");

		return;
	}

	text = second_comma + 1;
	span = (size_t)((payload + length) - text);
	if (parse_hex_span(text, span, &kind) != 0) {
		server_reply_error(server, "E44");

		return;
	}

	if (type > 4) {
		server_reply_reset(server);

		return;
	}

	if (type != 0) {
		server_reply_reset(server);

		return;
	}

	if ((addr & 3) != 0 || kind != 4) {
		server_reply_error(server, "E46");

		return;
	}

	if (payload[0] == 'Z')
		ret = server_bp_insert(server, addr, kind);
	else
		ret = server_bp_remove(server, addr);

	if (ret == 0) {
		server_reply_text(server, "OK");
	} else if (ret == -3) {
		server_reply_error(server, "E45");
	} else {
		server_reply_error(server, "E46");
	}

	return;

malformed:
	server_reply_error(server, "E43");
}


static void handle_query_thread_info(struct gdb_server *server, bool first)
{
	uint32_t count;
	uint32_t i;

	bool emitted;

	char buffer[16];


	count = server_thread_count(server);

	if (first)
		server->stop_thread = 0;

	if (count == 0) {
		server_reply_text(server, "l");

		return;
	}

	if (first) {
		server_reply_text(server, "m");
		emitted = false;

		for (i = 1; i <= count; i++) {
			if (emitted)
				server_reply_text(server, ",");

			snprintf(buffer, sizeof(buffer), "%08x", i);
			server_reply_text(server, buffer);
			emitted = true;
		}

		return;
	}

	server_reply_text(server, "l");
}


static void handle_qthread_extra_info(struct gdb_server *server, const char *payload,
				      size_t length)
{
	const char *text;
	uint32_t tid;

	char info[256];

	const char *prefix;

	size_t prefix_length;

	int ret;


	prefix = "qThreadExtraInfo,";
	prefix_length = strlen(prefix);

	if (length <= prefix_length ||
	    strncmp(payload, prefix, prefix_length) != 0) {
		server_reply_reset(server);

		return;
	}

	text = payload + prefix_length;
	if (parse_hex_span(text, length - prefix_length, &tid) != 0 ||
	    !server_thread_valid(server, tid)) {
		server_reply_error(server, "E29");

		return;
	}

	if (server->ops.thread_info) {
		ret = server->ops.thread_info(server->ops.ctx, tid, info, sizeof(info));
		if (ret != 0) {
			server_reply_error(server, "E29");

			return;
		}
	} else {
		snprintf(info, sizeof(info), "Thread %u", tid);
	}

	if (server_reply_hex(server, (const uint8_t *)info, strlen(info)) != 0)
		server_reply_error(server, "E29");
}


static void handle_qrcmd(struct gdb_server *server, const char *payload, size_t length)
{
	const char *prefix;
	const char *text;

	size_t prefix_length;
	size_t span;

	uint8_t *buffer;

	int decoded;

	int ret;


	prefix = "qRcmd,";
	prefix_length = strlen(prefix);

	if (length < prefix_length || strncmp(payload, prefix, prefix_length) != 0)
		return;

	text = payload + prefix_length;
	span = length - prefix_length;

	if (!server->ops.monitor) {
		server_reply_error(server, "E24");

		return;
	}

	if (span & 1) {
		server_reply_error(server, "E23");

		return;
	}

	buffer = malloc(span / 2 + 1);
	if (!buffer) {
		server_reply_error(server, "E23");

		return;
	}

	decoded = gdb_rsp_hex_decode(buffer, span / 2, text, span);
	if (decoded < 0) {
		free(buffer);
		server_reply_error(server, "E23");

		return;
	}

	buffer[decoded] = '\0';

	server->monitor_had_output = false;
	server->monitor_last_char  = 0;

	ret = server->ops.monitor(server->ops.ctx, (const char *)buffer, server_monitor_emit, server);
	free(buffer);

	if (server->connection_lost)
		return;

	if (ret != 0) {
		server_reply_error(server, "E24");

		return;
	}

	if (server->monitor_had_output && server->monitor_last_char != '\n' &&
	    server->monitor_last_char != '\0')
		server_monitor_emit(server, "\n", 1);

	if (server->connection_lost)
		return;

	server_reply_text(server, "OK");
}


static void server_monitor_emit(void *emit_ctx, const char *text, size_t length)
{
	struct gdb_server *server;

	char packet[GDB_RSP_MAX_PAYLOAD + 1];

	static const char digits[] = "0123456789abcdef";

	uint32_t effective;

	size_t max_bytes;
	size_t chunk;
	size_t i;
	size_t j;


	server = emit_ctx;

	if (!server || !text || !length || server->connection_lost)
		return;

	server->monitor_had_output = true;
	server->monitor_last_char  = text[length - 1];

	effective = server->packet_size;
	if (effective > GDB_RSP_MAX_PAYLOAD)
		effective = GDB_RSP_MAX_PAYLOAD;

	max_bytes = (effective - 1) / 2;
	if (max_bytes == 0)
		max_bytes = 1;

	while (length) {
		chunk = length < max_bytes ? length : max_bytes;
		packet[0] = 'O';
		j = 1;

		for (i = 0; i < chunk; i++) {
			packet[j++] = digits[((const uint8_t *)text)[i] >> 4];
			packet[j++] = digits[((const uint8_t *)text)[i] & 0x0f];
		}

		if (server_send_payload(server, packet, j) != 0) {
			server->connection_lost = true;

			return;
		}

		text   += chunk;
		length -= chunk;
	}
}


static void handle_query(struct gdb_server *server, const char *payload, size_t length)
{
	const char *prefix;
	const char *cursor;
	const char *end;
	const char *token;
	const char *token_end;

	uint32_t value;
	uint32_t tid;

	size_t prefix_length;
	size_t span;

	const char *text;


	if (length >= 10 && strncmp(payload, "qSupported", 10) == 0 &&
	    (length == 10 || payload[10] == ':')) {
		if (length > 10) {
			cursor = payload + 11;
			end    = payload + length;

			while (cursor < end) {
				token_end = cursor;
				while (token_end < end && (*token_end) != ';')
					token_end++;

				span = (size_t)(token_end - cursor);
				token = cursor;

				if (span > 11 && strncmp(token, "PacketSize=", 11) == 0) {
					if (parse_hex_span(token + 11, span - 11, &value) == 0 &&
					    value > 0) {
						if (value < GDB_RSP_MAX_PAYLOAD)
							server->packet_size = value;
						else
							server->packet_size = GDB_RSP_MAX_PAYLOAD;
					}
				}

				cursor = token_end;
				if (cursor < end)
					cursor++;
			}
		}

		server_reply_text(server,
				  "PacketSize=4000;qXfer:features:read+;QStartNoAckMode+");

		return;
	}

	prefix = "qXfer:features:read:";
	prefix_length = strlen(prefix);

	if (length >= prefix_length &&
	    strncmp(payload, prefix, prefix_length) == 0) {
		const char *xml;
		const char *colon;
		const char *comma;

		size_t xml_length;
		size_t offset;
		size_t requested;
		size_t chunk;
		size_t remaining;

		bool last;

		uint32_t offset_value;
		uint32_t length_value;


		text  = payload + prefix_length;
		colon = NULL;

		for (cursor = text; cursor < payload + length; cursor++) {
			if ((*cursor) == ':') {
				colon = cursor;
				break;
			}
		}

		if (!colon || (size_t)(colon - text) != strlen("target.xml") ||
		    strncmp(text, "target.xml", (size_t)(colon - text)) != 0) {
			server_reply_error(server, "E00");

			return;
		}

		comma = NULL;
		for (cursor = colon + 1; cursor < payload + length; cursor++) {
			if ((*cursor) == ',') {
				comma = cursor;
				break;
			}
		}

		if (!comma ||
		    parse_hex_span(colon + 1, (size_t)(comma - (colon + 1)),
				   &offset_value) != 0 ||
		    parse_hex_span(comma + 1, (size_t)((payload + length) - (comma + 1)),
				   &length_value) != 0) {
			server_reply_error(server, "E00");

			return;
		}

		xml = gdb_sparc_target_xml(&xml_length);
		if (!xml) {
			server_reply_error(server, "E00");

			return;
		}

		offset    = offset_value;
		requested = length_value;

		if (offset >= xml_length || requested == 0) {
			server_reply_text(server, "l");

			return;
		}

		remaining = xml_length - offset;
		last = false;

		if (requested >= remaining) {
			chunk = remaining;
			last  = true;
		} else {
			chunk = requested;
		}

		if (chunk > GDB_RSP_MAX_PAYLOAD - 1) {
			chunk = GDB_RSP_MAX_PAYLOAD - 1;
			last  = false;
		}

		if (last)
			server_reply_append(server, "l", 1);
		else
			server_reply_append(server, "m", 1);

		server_reply_append(server, xml + offset, chunk);

		return;
	}

	if (length >= 9 && strncmp(payload, "qAttached", 9) == 0) {
		if (length == 9)
			server_reply_text(server, "0");
		else if (payload[9] == ';')
			server_reply_error(server, "E22");
		else
			server_reply_reset(server);

		return;
	}

	if (length == 2 && strncmp(payload, "qC", 2) == 0) {
		tid = server_current_thread(server);
		if (server->has_selected_thread)
			tid = server->selected_thread;

		server_reply_printf(server, "QC%08x", tid);

		return;
	}

	if (length == strlen("qfThreadInfo") &&
	    strncmp(payload, "qfThreadInfo", length) == 0) {
		handle_query_thread_info(server, true);

		return;
	}

	if (length == strlen("qsThreadInfo") &&
	    strncmp(payload, "qsThreadInfo", length) == 0) {
		handle_query_thread_info(server, false);

		return;
	}

	prefix = "qThreadExtraInfo,";
	prefix_length = strlen(prefix);

	if (length >= prefix_length &&
	    strncmp(payload, prefix, prefix_length) == 0) {
		handle_qthread_extra_info(server, payload, length);

		return;
	}

	prefix = "qRcmd,";
	prefix_length = strlen(prefix);

	if (length >= prefix_length &&
	    strncmp(payload, prefix, prefix_length) == 0) {
		handle_qrcmd(server, payload, length);

		return;
	}

	if (length >= 7 && strncmp(payload, "qSymbol", 7) == 0 &&
	    (length == 7 || payload[7] == ':')) {
		server_reply_text(server, "OK");

		return;
	}

	server_reply_reset(server);
}


static void handle_q_start_no_ack(struct gdb_server *server, const char *payload, size_t length)
{
	if (length == strlen("QStartNoAckMode") &&
	    strncmp(payload, "QStartNoAckMode", length) == 0) {
		server->pending_no_ack = true;
		server_reply_text(server, "OK");

		return;
	}

	server_reply_reset(server);
}


static void handle_vcont(struct gdb_server *server, const char *payload, size_t length)
{
	const char *cursor;
	const char *end;
	const char *thread_text;

	uint32_t tid;
	uint32_t parsed_tid;

	bool step;
	bool have_tid;
	bool all_threads;

	size_t span;

	int ret;

	char action;


	if (length == strlen("vCont?") && strncmp(payload, "vCont?", length) == 0) {
		server_reply_text(server, "vCont;c;s");

		return;
	}

	if (length <= 6 || strncmp(payload, "vCont;", 6) != 0) {
		server_reply_reset(server);

		return;
	}

	cursor = payload + 6;
	end    = payload + length;

	action = *cursor++;
	if (action == 'c')
		step = false;
	else if (action == 's')
		step = true;
	else if (action == 'C' || action == 'S') {
		server_reply_error(server, "E30");

		return;
	} else {
		server_reply_error(server, "E31");

		return;
	}

	have_tid    = false;
	all_threads = false;
	tid         = 0;

	if (cursor < end) {
		if ((*cursor) != ':') {
			server_reply_error(server, "E34");

			return;
		}

		cursor++;
		thread_text = cursor;

		while (cursor < end && (*cursor) != ';')
			cursor++;

		span = (size_t)(cursor - thread_text);
		if (span == 2 && thread_text[0] == '-' && thread_text[1] == '1') {
			all_threads = true;
		} else if (parse_hex_span(thread_text, span, &parsed_tid) != 0) {
			server_reply_error(server, "E34");

			return;
		} else if (parsed_tid == 0) {
			all_threads = true;
		} else if (!server_thread_valid(server, parsed_tid)) {
			server_reply_error(server, "E34");

			return;
		} else {
			tid = parsed_tid;
			have_tid = true;
			if (server->ops.select_thread) {
				ret = server->ops.select_thread(server->ops.ctx, tid);
				if (ret != 0) {
					server_reply_error(server, "E34");

					return;
				}
			}

			server->selected_thread     = tid;
			server->has_selected_thread = true;
		}

		if (cursor < end) {
			server_reply_error(server, "E34");

			return;
		}
	}

	if (!have_tid) {
		if (!server_resolve_thread(server, &tid)) {
			server_reply_error(server, "E34");

			return;
		}
	}

	(void)all_threads;

	ret = server_do_resume(server, tid, step, false, 0);
	if (ret == -3)
		return;

	if (ret != 0)
		server_reply_error(server, step ? "E33" : "E32");
}


static void handle_v(struct gdb_server *server, const char *payload, size_t length)
{
	if (length >= 6 && strncmp(payload, "vCont", 5) == 0)
		handle_vcont(server, payload, length);
	else if (length >= 8 && strncmp(payload, "vStopped", 8) == 0)
		server_reply_text(server, "OK");
	else if (length >= 5 && strncmp(payload, "vKill", 5) == 0 &&
		 (length == 5 || payload[5] == ';')) {
		server->kill = true;
		server_clear_breakpoints(server);
		server_reply_text(server, "OK");
	} else
		server_reply_reset(server);
}


static void handle_detach(struct gdb_server *server)
{
	server_clear_breakpoints(server);

	if (server->ops.detach)
		(void)server->ops.detach(server->ops.ctx);

	server->has_selected_thread = false;
	server->selected_thread     = 0;
	server->kill                = false;
	server->pending_interrupt   = false;
	server->last_signal         = 5;

	server_reply_text(server, "OK");
}


static void handle_kill(struct gdb_server *server)
{
	server->kill = true;
	server_clear_breakpoints(server);
	server->skip_reply = true;
}


static void handle_restart(struct gdb_server *server)
{
	server_clear_breakpoints(server);

	if (server->ops.reset)
		(void)server->ops.reset(server->ops.ctx);

	if (server->ops.postload)
		(void)server->ops.postload(server->ops.ctx);

	server->has_selected_thread = false;
	server->selected_thread     = 0;
	server->kill                = false;
	server->pending_interrupt   = false;
	server->last_signal         = 5;

	server->skip_reply = true;
}


static void server_dispatch_packet(struct gdb_server *server, const char *payload, size_t length)
{
	bool pending_no_ack;


	server_reply_reset(server);

	if (length && payload) {
		switch (payload[0]) {
		case '?':
			handle_question(server);
			break;
		case '!':
			if (length == 1)
				handle_extended(server);
			break;
		case 'c':
			handle_continue(server, payload, length, false, false);
			break;
		case 'C':
			handle_continue(server, payload, length, false, true);
			break;
		case 's':
			handle_continue(server, payload, length, true, false);
			break;
		case 'S':
			handle_continue(server, payload, length, true, true);
			break;
		case 'g':
			if (length == 1)
				handle_get_registers(server);
			else
				server_reply_reset(server);
			break;
		case 'G':
			handle_set_registers(server, payload, length);
			break;
		case 'p':
		case 'P':
			handle_read_register(server, payload, length);
			break;
		case 'm':
			handle_memory_read(server, payload, length);
			break;
		case 'M':
			handle_memory_write_hex(server, payload, length);
			break;
		case 'X':
			handle_memory_write_binary(server, payload, length);
			break;
		case 'H':
			handle_thread_select(server, payload, length);
			break;
		case 'T':
			handle_thread_alive(server, payload, length);
			break;
		case 'Z':
		case 'z':
			handle_breakpoint(server, payload, length);
			break;
		case 'D':
			handle_detach(server);
			break;
		case 'k':
			if (length == 1)
				handle_kill(server);
			break;
		case 'R':
			if (length == 1)
				handle_restart(server);
			break;
		case 'q':
			handle_query(server, payload, length);
			break;
		case 'Q':
			handle_q_start_no_ack(server, payload, length);
			break;
		case 'v':
			handle_v(server, payload, length);
			break;
		default:
			break;
		}
	}

	if (server->connection_lost)
		return;

	if (server->skip_reply)
		return;

	if (server->reply_overflow) {
		server_reply_reset(server);
		server_reply_text(server, "E01");
	}

	pending_no_ack = server->pending_no_ack;

	if (server_send_payload(server, server->reply, server->reply_length) != 0) {
		server->connection_lost = true;

		return;
	}

	if (pending_no_ack) {
		server->no_ack         = true;
		server->pending_no_ack = false;
	}
}


/**
 * @brief check whether a TCP port is in the GDB server range
 *
 * @param port: TCP port number
 *
 * @return true when the port is 1024 through 65535
 */

bool gdb_server_port_valid(int port)
{
	return port >= GDB_SERVER_MIN_PORT && port <= GDB_SERVER_MAX_PORT;
}


/**
 * @brief resolve the requested port, environment override and default
 *
 * An explicit non-negative requested port is used as given; a negative
 * requested port selects the UVIEMON_GDB_PORT environment variable when
 * it is set and otherwise the default 2222. The result is range-checked.
 *
 * @param requested: requested port, or negative when none was given
 * @param port: receives the resolved port
 *
 * @return GDB_SERVER_OK or GDB_SERVER_ERROR_PORT
 */

int gdb_server_resolve_port(int requested, int *port)
{
	const char *environment;

	char *end;
	long value;

	int resolved;


	if (!port)
		return GDB_SERVER_ERROR_PORT;

	resolved = requested;

	if (resolved < 0) {
		environment = getenv(GDB_SERVER_PORT_ENV);
		if (environment && environment[0]) {
			errno = 0;
			value = strtol(environment, &end, 10);
			if (errno != 0 || end == environment || (*end) != '\0' ||
			    value < GDB_SERVER_MIN_PORT || value > GDB_SERVER_MAX_PORT)
				return GDB_SERVER_ERROR_PORT;

			resolved = (int)value;
		} else {
			resolved = GDB_SERVER_DEFAULT_PORT;
		}
	}

	if (!gdb_server_port_valid(resolved))
		return GDB_SERVER_ERROR_PORT;

	(*port) = resolved;

	return GDB_SERVER_OK;
}


/**
 * @brief create a GDB server instance
 *
 * @param ops: target callback table copied into the server
 *
 * @return the server object, or NULL when out of memory
 */

struct gdb_server *gdb_server_create(const struct gdb_target_ops *ops)
{
	struct gdb_server *server;


	server = calloc(1, sizeof(*server));
	if (!server)
		return NULL;

	if (ops)
		server->ops = (*ops);

	server->state       = GDB_SERVER_STOPPED;
	server->listen_fd   = -1;
	server->client_fd   = -1;
	server->packet_size = GDB_RSP_MAX_PAYLOAD;
	server->last_signal = 5;

	server_reset_connection(server);

	return server;
}


/**
 * @brief stop and destroy a GDB server instance
 *
 * @param server: the server, may be NULL
 */

void gdb_server_destroy(struct gdb_server *server)
{
	struct gdb_breakpoint *bp;
	struct gdb_breakpoint *next;


	if (!server)
		return;

	if (server->state != GDB_SERVER_STOPPED)
		(void)gdb_server_stop(server);

	bp = server->breakpoints;
	server->breakpoints = NULL;

	while (bp) {
		next = bp->next;
		free(bp);
		bp = next;
	}

	server_close_client(server);

	if (server->listen_fd >= 0)
		close(server->listen_fd);

	free(server);
}


/**
 * @brief start listening for a GDB client
 *
 * @param server: the server
 * @param port: explicit port, or a negative value for environment/default
 *
 * @return GDB_SERVER_OK or a GDB_SERVER_ERROR_* code
 */

int gdb_server_start(struct gdb_server *server, int port)
{
	struct sockaddr_in address;

	int resolved;
	int fd;
	int one;
	int ret;


	if (!server)
		return GDB_SERVER_ERROR_START;

	if (server->state != GDB_SERVER_STOPPED)
		return GDB_SERVER_ERROR_RUNNING;

	ret = gdb_server_resolve_port(port, &resolved);
	if (ret != GDB_SERVER_OK)
		return ret;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		server->last_errno = errno;

		return GDB_SERVER_ERROR_SOCKET;
	}

	one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	if (server_set_nonblocking(fd) != 0) {
		server->last_errno = errno;
		close(fd);

		return GDB_SERVER_ERROR_SOCKET;
	}

	memset(&address, 0, sizeof(address));
	address.sin_family      = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	address.sin_port        = htons((uint16_t)resolved);

	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
		server->last_errno = errno;
		close(fd);

		return GDB_SERVER_ERROR_BIND;
	}

	if (listen(fd, 1) < 0) {
		server->last_errno = errno;
		close(fd);

		return GDB_SERVER_ERROR_LISTEN;
	}

	server->listen_fd   = fd;
	server->client_fd   = -1;
	server->port        = resolved;
	server->state       = GDB_SERVER_WAITING;
	server->last_errno  = 0;

	server_reset_connection(server);

	return GDB_SERVER_OK;
}


/**
 * @brief stop the listening server and any client connection
 *
 * @param server: the server
 *
 * @return 0 when stopped, -1 when no service was running
 */

int gdb_server_stop(struct gdb_server *server)
{
	if (!server || server->state == GDB_SERVER_STOPPED)
		return -1;

	server_clear_breakpoints(server);
	server_close_client(server);

	if (server->listen_fd >= 0) {
		close(server->listen_fd);
		server->listen_fd = -1;
	}

	server->state = GDB_SERVER_STOPPED;
	server->port  = 0;

	server_reset_connection(server);

	return 0;
}


/**
 * @brief accept a pending client and service available protocol input
 *
 * The call is nonblocking except while a continue or single-step packet
 * waits for the target to stop. It returns once all currently readable
 * client bytes have been processed.
 *
 * @param server: the server
 *
 * @return 1 when a client was accepted or bytes/packets were serviced,
 *         0 when there was no activity
 */

int gdb_server_poll(struct gdb_server *server)
{
	int ret;
	int activity;

	uint8_t byte;

	enum gdb_rsp_event event;


	if (!server || server->state == GDB_SERVER_STOPPED)
		return 0;

	activity = 0;

	if (server->state == GDB_SERVER_WAITING) {
		ret = server_accept(server);
		if (ret <= 0)
			return 0;

		activity = 1;
	}

	if (server->state != GDB_SERVER_CONNECTED)
		return activity;

	while (1) {
		if (server->connection_lost) {
			server_disconnect(server);
			server->last_errno = errno;

			return 1;
		}

		ret = server_fill_input(server);
		if (ret < 0) {
			server_disconnect(server);

			return 1;
		}

		if (ret == 0)
			break;

		while (server->input_pos < server->input_length) {
			byte = server->input[server->input_pos++];
			event = gdb_rsp_parser_byte(&server->parser, byte);
			activity = 1;

			if (event == GDB_RSP_EVENT_CHECKSUM_ERROR ||
			    event == GDB_RSP_EVENT_ERROR) {
				if (!server->no_ack) {
					if (server_send_raw(server, '-') != 0) {
						server_disconnect(server);

						return 1;
					}
				}

				continue;
			}

			if (event == GDB_RSP_EVENT_INTERRUPT) {
				server->pending_interrupt = true;
				continue;
			}

			if (event == GDB_RSP_EVENT_PACKET) {
				if (!server->no_ack) {
					if (server_send_raw(server, '+') != 0) {
						server_disconnect(server);

						return 1;
					}
				}

				server_dispatch_packet(server, server->parser.payload,
						       server->parser.length);

				if (server->connection_lost) {
					server_disconnect(server);

					return 1;
				}

				gdb_rsp_parser_reset(&server->parser);
			}
		}
	}

	return activity;
}


/**
 * @brief return the lifecycle state of a server
 *
 * @param server: the server
 *
 * @return the state, or GDB_SERVER_STOPPED for a NULL server
 */

enum gdb_server_state gdb_server_get_state(const struct gdb_server *server)
{
	if (!server)
		return GDB_SERVER_STOPPED;

	return server->state;
}


/**
 * @brief return the listening port of a server
 *
 * @param server: the server
 *
 * @return the port, or 0 when stopped
 */

int gdb_server_get_port(const struct gdb_server *server)
{
	if (!server)
		return 0;

	return server->port;
}


/**
 * @brief return the last socket error recorded by a server
 *
 * @param server: the server
 *
 * @return the errno value from the failed socket operation
 */

int gdb_server_get_last_errno(const struct gdb_server *server)
{
	if (!server)
		return 0;

	return server->last_errno;
}


/**
 * @brief reset the target for the GDB reset command
 *
 * Breakpoints are restored and cleared, PC and NPC are saved before the
 * target reset and written back afterwards, and CPU 0 is selected.
 *
 * @param server: the server
 *
 * @return 0 on success, -1 on a target access or reset failure
 */

int gdb_server_reset(struct gdb_server *server)
{
	uint32_t pc;
	uint32_t npc;


	if (!server || !server->ops.read_register || !server->ops.write_register ||
	    !server->ops.reset)
		return -1;

	server_clear_breakpoints(server);

	if (server->ops.read_register(server->ops.ctx, 1, GDB_SPARC_REG_PC, &pc) != 0)
		return -1;

	if (server->ops.read_register(server->ops.ctx, 1, GDB_SPARC_REG_NPC, &npc) != 0)
		return -1;

	if (server->ops.reset(server->ops.ctx) != 0)
		return -1;

	if (server->ops.select_thread)
		(void)server->ops.select_thread(server->ops.ctx, 1);

	server->has_selected_thread = false;
	server->selected_thread     = 0;
	server->kill                = false;
	server->pending_interrupt   = false;
	server->last_signal         = 5;
	server->stop_signal         = 5;
	server->stop_thread         = 1;

	if (server->ops.write_register(server->ops.ctx, 1, GDB_SPARC_REG_PC, pc) != 0)
		return -1;

	if (server->ops.write_register(server->ops.ctx, 1, GDB_SPARC_REG_NPC, npc) != 0)
		return -1;

	return 0;
}


/**
 * @brief synchronize caches and PC state after a GDB upload
 *
 * @param server: the server
 *
 * @return 0 on success, -1 when the target hook fails
 */

int gdb_server_postload(struct gdb_server *server)
{
	if (!server || !server->ops.postload)
		return -1;

	if (server->ops.postload(server->ops.ctx) != 0)
		return -1;

	return 0;
}
