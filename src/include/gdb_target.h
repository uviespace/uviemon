/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_target.h
 *
 * @brief uviemon target bindings and console service for the GDB server
 */

#ifndef GDB_TARGET_H
#define GDB_TARGET_H

#include <stddef.h>

#include <gdb_server.h>


int gdb_service_start(int port);
int gdb_service_stop(void);
int gdb_service_poll(void);
enum gdb_server_state gdb_service_get_state(void);
int gdb_service_get_port(void);
int gdb_service_reset(void);
int gdb_service_postload(void);
void gdb_service_shutdown(void);
const char *gdb_service_error_text(int error, char *buffer, size_t size);

#endif /* GDB_TARGET_H */
