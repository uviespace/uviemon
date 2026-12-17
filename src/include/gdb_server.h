/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_server.h
 *
 * @brief GDB Remote Serial Protocol server core
 *
 * The server owns one listening TCP socket and one accepted client
 * connection and drives the target through the callback table in
 * struct gdb_target_ops. All socket and target state stays in the
 * calling thread: gdb_server_poll() accepts clients and services
 * packets, and a continue or single-step packet runs a bounded polling
 * loop that watches the client for the out-of-band Ctrl-C byte and the
 * target for its stop state.
 *
 * Target memory access is byte-addressed; the server handles the
 * software breakpoint list, SPARC trap 1 patching and the original-byte
 * overlay for memory reads and writes that overlap a breakpoint.
 */

#ifndef GDB_SERVER_H
#define GDB_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


#define GDB_SERVER_DEFAULT_PORT		2222

#define GDB_SERVER_MIN_PORT		1024

#define GDB_SERVER_MAX_PORT		65535

#define GDB_SERVER_PORT_ENV		"UVIEMON_GDB_PORT"

#define GDB_SERVER_SPARC_REG_COUNT	72

enum gdb_server_state {
	GDB_SERVER_STOPPED = 0,
	GDB_SERVER_WAITING,
	GDB_SERVER_CONNECTED,
};

enum gdb_server_error {
	GDB_SERVER_OK = 0,
	GDB_SERVER_ERROR_START = 1,
	GDB_SERVER_ERROR_SOCKET = 4,
	GDB_SERVER_ERROR_BIND = 5,
	GDB_SERVER_ERROR_LISTEN = 6,
	GDB_SERVER_ERROR_NOMEM = 8,
	GDB_SERVER_ERROR_PORT = 9,
	GDB_SERVER_ERROR_RUNNING = 10,
};

/**
 * Target operations used by the GDB server.
 *
 * A memory read/write, register access or resume failure returns a
 * non-zero value. poll_stop returns 1 when the target has stopped and
 * fills the signal and stopped thread id, 0 while it is still running
 * and -1 on an error. Optional callbacks may be NULL.
 */

struct gdb_target_ops {
	void *ctx;
	int (*attach)(void *ctx);
	int (*detach)(void *ctx);
	uint32_t (*thread_count)(void *ctx);
	uint32_t (*current_thread)(void *ctx);
	int (*select_thread)(void *ctx, uint32_t thread_id);
	int (*thread_info)(void *ctx, uint32_t thread_id, char *buffer, size_t size);
	int (*read_memory)(void *ctx, uint32_t thread_id, uint32_t addr, uint8_t *buffer, size_t length);
	int (*write_memory)(void *ctx, uint32_t thread_id, uint32_t addr, const uint8_t *buffer,
			    size_t length);
	int (*read_register)(void *ctx, uint32_t thread_id, uint32_t regnum, uint32_t *value);
	int (*write_register)(void *ctx, uint32_t thread_id, uint32_t regnum, uint32_t value);
	int (*resume)(void *ctx, uint32_t thread_id, bool step);
	int (*poll_stop)(void *ctx, uint32_t *thread_id, uint8_t *signal);
	void (*interrupt)(void *ctx);
	int (*sync_instruction_cache)(void *ctx);
	int (*reset)(void *ctx);
	int (*postload)(void *ctx);
	int (*monitor)(void *ctx, const char *command,
		       void (*emit)(void *emit_ctx, const char *text, size_t length),
		       void *emit_ctx);
};

struct gdb_server;

struct gdb_server *gdb_server_create(const struct gdb_target_ops *ops);
void gdb_server_destroy(struct gdb_server *server);

bool gdb_server_port_valid(int port);
int gdb_server_resolve_port(int requested, int *port);

int gdb_server_start(struct gdb_server *server, int port);
int gdb_server_stop(struct gdb_server *server);
int gdb_server_poll(struct gdb_server *server);

enum gdb_server_state gdb_server_get_state(const struct gdb_server *server);
int gdb_server_get_port(const struct gdb_server *server);
int gdb_server_get_last_errno(const struct gdb_server *server);

int gdb_server_reset(struct gdb_server *server);
int gdb_server_postload(struct gdb_server *server);

#endif /* GDB_SERVER_H */
