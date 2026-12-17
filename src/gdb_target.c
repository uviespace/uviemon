/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_target.c
 *
 * @brief uviemon target bindings and console service for the GDB server
 */

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cli.h>
#include <gdb_sparc.h>
#include <gdb_target.h>
#include <leon_dsu.h>
#include <target.h>


static struct gdb_server *gdb_service;


static uint32_t gdb_target_thread_count(void *ctx)
{
	(void)ctx;

	return target_get_cpu_count();
}


static uint32_t gdb_target_current_thread(void *ctx)
{
	(void)ctx;

	return target_get_active_cpu() + 1;
}


static int gdb_target_select_thread(void *ctx, uint32_t tid)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	target_set_active_cpu(tid - 1);

	return 0;
}


static int gdb_target_thread_info(void *ctx, uint32_t tid, char *buffer, size_t size)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	snprintf(buffer, size, "cpu%u%s", tid - 1,
		 target_get_active_cpu() == tid - 1 ? " active" : "");

	return 0;
}


static int gdb_target_read_memory(void *ctx, uint32_t tid, uint32_t addr, uint8_t *buffer,
				  size_t length)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	if (target_mem_read(tid - 1, addr, buffer, length) != JTAG_STATUS_OK)
		return -1;

	return 0;
}


static int gdb_target_write_memory(void *ctx, uint32_t tid, uint32_t addr,
				   const uint8_t *buffer, size_t length)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	if (target_mem_write(tid - 1, addr, buffer, length) != JTAG_STATUS_OK)
		return -1;

	return 0;
}


static int gdb_target_read_register(void *ctx, uint32_t tid, uint32_t regnum, uint32_t *value)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	return gdb_sparc_read_register(tid - 1, regnum, value);
}


static int gdb_target_write_register(void *ctx, uint32_t tid, uint32_t regnum, uint32_t value)
{
	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	return gdb_sparc_write_register(tid - 1, regnum, value);
}


static int gdb_target_resume(void *ctx, uint32_t tid, bool step)
{
	jtag_status status;


	(void)ctx;

	if (tid < 1 || tid > target_get_cpu_count())
		return -1;

	target_set_active_cpu(tid - 1);

	if (step)
		status = target_step(tid - 1);
	else
		status = target_continue(tid - 1);

	return status == JTAG_STATUS_OK ? 0 : -1;
}


static int gdb_target_poll_stop(void *ctx, uint32_t *tid, uint8_t *signal)
{
	struct target_stop_info info;

	uint32_t cpu;

	int ret;


	(void)ctx;

	cpu = target_get_active_cpu();
	ret = target_poll_stop(cpu, &info);
	if (ret <= 0)
		return ret;

	if (tid)
		(*tid) = info.cpu + 1;

	if (signal)
		(*signal) = info.signal;

	return 1;
}


static void gdb_target_interrupt(void *ctx)
{
	(void)ctx;

	target_run_interrupt();
}


static void gdb_flush_cpu_cache(uint32_t cpu)
{
	uint32_t ctrl;


	dsu_set_asi_reg(cpu, 0x02);
	ctrl = dsu_asi_read(cpu, 0x00);
	dsu_asi_write(cpu, 0x00, ctrl | (1u << 21) | (1u << 22));
}


static int gdb_target_sync_instruction_cache(void *ctx)
{
	uint32_t cpu;

	uint32_t count;
	uint32_t i;


	(void)ctx;

	count = target_get_cpu_count();
	cpu   = target_get_active_cpu();

	if (cpu < count && !dsu_get_cpu_state(cpu))
		gdb_flush_cpu_cache(cpu);

	for (i = 0; i < count; i++) {
		if (i == cpu || dsu_get_cpu_state(i))
			continue;

		if (!dsu_get_cpu_in_debug_mode(i))
			continue;

		gdb_flush_cpu_cache(i);
	}

	return 0;
}


static int gdb_target_reset(void *ctx)
{
	(void)ctx;

	target_reset_all();
	target_set_active_cpu(0);

	return 0;
}


static int gdb_target_postload(void *ctx)
{
	uint32_t count;
	uint32_t i;
	uint32_t pc;
	uint32_t npc;

	uint32_t active;


	(void)ctx;

	count  = target_get_cpu_count();
	active = target_get_active_cpu();

	for (i = 0; i < count; i++) {
		if (dsu_get_cpu_state(i))
			continue;

		if (i != active && !dsu_get_cpu_in_debug_mode(i))
			continue;

		if (gdb_sparc_read_register(i, GDB_SPARC_REG_PC, &pc) != 0)
			return -1;

		if (gdb_sparc_read_register(i, GDB_SPARC_REG_NPC, &npc) != 0)
			return -1;

		gdb_flush_cpu_cache(i);

		if (gdb_sparc_write_register(i, GDB_SPARC_REG_PC, pc) != 0)
			return -1;

		if (gdb_sparc_write_register(i, GDB_SPARC_REG_NPC, npc) != 0)
			return -1;
	}

	return 0;
}


static bool gdb_command_has_token(const char *command, const char *token)
{
	const char *p;
	const char *start;

	size_t token_length;
	size_t length;

	char quote;


	token_length = strlen(token);
	p = command;

	while (*p) {
		if (*p == '#')
			return false;

		if (*p == '"' || *p == '\'') {
			quote = *p++;
			while (*p && *p != quote)
				p++;

			if (*p)
				p++;

			continue;
		}

		if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ';') {
			p++;
			continue;
		}

		start = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
		       *p != ';' && *p != '"' && *p != '\'' && *p != '#')
			p++;

		length = (size_t)(p - start);
		if (length == token_length && strncmp(start, token, token_length) == 0)
			return true;
	}

	return false;
}


static int gdb_target_monitor(void *ctx, const char *command,
			      void (*emit)(void *emit_ctx, const char *text, size_t length),
			      void *emit_ctx)
{
	FILE *capture;

	char buffer[256];

	int saved_fd;
	int ret;

	size_t n;


	(void)ctx;

	if (!command || !emit)
		return -1;

	if (uvie_input_requests_exit(command))
		return -1;

	if (gdb_command_has_token(command, "gdb"))
		return -1;

	fflush(stdout);

	saved_fd = dup(STDOUT_FILENO);
	if (saved_fd < 0)
		return -1;

	capture = tmpfile();
	if (!capture) {
		close(saved_fd);

		return -1;
	}

	if (dup2(fileno(capture), STDOUT_FILENO) < 0) {
		fclose(capture);
		close(saved_fd);

		return -1;
	}

	ret = uvie_run_input(command, NULL);
	fflush(stdout);

	if (dup2(saved_fd, STDOUT_FILENO) < 0)
		ret = -1;

	close(saved_fd);

	if (ret == -1) {
		fclose(capture);

		return -1;
	}

	rewind(capture);

	while ((n = fread(buffer, 1, sizeof(buffer), capture)) > 0)
		emit(emit_ctx, buffer, n);

	fclose(capture);

	return 0;
}


static struct gdb_target_ops gdb_target_operations(void)
{
	struct gdb_target_ops ops;


	memset(&ops, 0, sizeof(ops));
	ops.ctx = NULL;
	ops.attach = NULL;
	ops.detach = NULL;
	ops.thread_count = gdb_target_thread_count;
	ops.current_thread = gdb_target_current_thread;
	ops.select_thread = gdb_target_select_thread;
	ops.thread_info = gdb_target_thread_info;
	ops.read_memory = gdb_target_read_memory;
	ops.write_memory = gdb_target_write_memory;
	ops.read_register = gdb_target_read_register;
	ops.write_register = gdb_target_write_register;
	ops.resume = gdb_target_resume;
	ops.poll_stop = gdb_target_poll_stop;
	ops.interrupt = gdb_target_interrupt;
	ops.sync_instruction_cache = gdb_target_sync_instruction_cache;
	ops.reset = gdb_target_reset;
	ops.postload = gdb_target_postload;
	ops.monitor = gdb_target_monitor;

	return ops;
}


static int gdb_target_attach_callback(void *ctx)
{
	uint32_t cpu;


	(void)ctx;

	cpu = target_get_active_cpu();

	return target_attach_cpu(cpu) == JTAG_STATUS_OK ? 0 : -1;
}


static int gdb_target_detach_callback(void *ctx)
{
	(void)ctx;

	target_detach_cpu(target_get_active_cpu());

	return 0;
}


/**
 * @brief start the GDB service on an explicit or default port
 *
 * @param port: explicit port, or negative for the environment/default
 *
 * @return GDB_SERVER_OK or a GDB_SERVER_ERROR_* code
 */

int gdb_service_start(int port)
{
	struct gdb_target_ops ops;
	int ret;


	if (!gdb_service) {
		ops = gdb_target_operations();
		ops.attach = gdb_target_attach_callback;
		ops.detach = gdb_target_detach_callback;

		gdb_service = gdb_server_create(&ops);
		if (!gdb_service)
			return GDB_SERVER_ERROR_NOMEM;
	}

	ret = gdb_server_start(gdb_service, port);
	if (ret != GDB_SERVER_OK)
		return ret;

	return GDB_SERVER_OK;
}


/**
 * @brief stop the GDB service listener and client connection
 *
 * @return 0 on success, -1 when no service is running
 */

int gdb_service_stop(void)
{
	if (!gdb_service)
		return -1;

	return gdb_server_stop(gdb_service);
}


/**
 * @brief service the GDB listener/client for one cooperative poll
 *
 * @return the gdb_server_poll() activity count
 */

int gdb_service_poll(void)
{
	if (!gdb_service)
		return 0;

	return gdb_server_poll(gdb_service);
}


/**
 * @brief return the current GDB service state
 *
 * @return the server state, or GDB_SERVER_STOPPED when not created
 */

enum gdb_server_state gdb_service_get_state(void)
{
	if (!gdb_service)
		return GDB_SERVER_STOPPED;

	return gdb_server_get_state(gdb_service);
}


/**
 * @brief return the active GDB TCP port
 *
 * @return the port, or 0 when stopped
 */

int gdb_service_get_port(void)
{
	if (!gdb_service)
		return 0;

	return gdb_server_get_port(gdb_service);
}


/**
 * @brief reset the target for the console gdb reset subcommand
 *
 * @return 0 on success, -1 when unavailable or target reset failed
 */

int gdb_service_reset(void)
{
	if (!gdb_service || gdb_server_get_state(gdb_service) == GDB_SERVER_STOPPED)
		return -1;

	return gdb_server_reset(gdb_service);
}


/**
 * @brief run the post-load synchronization hook for the console gdb
 * postload subcommand
 *
 * @return 0 on success, -1 when unavailable or failed
 */

int gdb_service_postload(void)
{
	if (!gdb_service || gdb_server_get_state(gdb_service) == GDB_SERVER_STOPPED)
		return -1;

	return gdb_server_postload(gdb_service);
}


/**
 * @brief stop and destroy the GDB service before closing the target
 */

void gdb_service_shutdown(void)
{
	if (!gdb_service)
		return;

	if (gdb_server_get_state(gdb_service) != GDB_SERVER_STOPPED)
		(void)gdb_server_stop(gdb_service);

	gdb_server_destroy(gdb_service);
	gdb_service = NULL;
}


/**
 * @brief format a GDB service start error for the console
 *
 * @param error: the GDB_SERVER_ERROR_* code
 * @param buffer: output buffer
 * @param size: output buffer size
 *
 * @return buffer
 */

const char *gdb_service_error_text(int error, char *buffer, size_t size)
{
	int last_errno;
	int port;


	if (!buffer || !size)
		return "";

	last_errno = gdb_service ?
		     gdb_server_get_last_errno(gdb_service) : 0;
	port = gdb_service ? gdb_server_get_port(gdb_service) : 0;

	switch (error) {
	case GDB_SERVER_ERROR_SOCKET:
		snprintf(buffer, size, "Failed to create socket (%s)", strerror(last_errno));
		break;
	case GDB_SERVER_ERROR_BIND:
		snprintf(buffer, size, "Failed to bind socket (%s)", strerror(last_errno));
		break;
	case GDB_SERVER_ERROR_LISTEN:
		snprintf(buffer, size, "Failed to listen to socket (%s)", strerror(last_errno));
		break;
	case GDB_SERVER_ERROR_NOMEM:
		snprintf(buffer, size, "Out of memory");
		break;
	case GDB_SERVER_ERROR_PORT:
		snprintf(buffer, size, "The GDB port must be between 1024 and 65535");
		break;
	case GDB_SERVER_ERROR_RUNNING:
		snprintf(buffer, size, "The GDB service is already running on port %d", port);
		break;
	case GDB_SERVER_ERROR_START:
	default:
		snprintf(buffer, size, "Failed to start the GDB service");
		break;
	}

	return buffer;
}
