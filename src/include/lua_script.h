/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    lua_script.h
 *
 * @brief optional Lua scripting integration
 *
 * The runner of the lua command, the output capture shared by the uv
 * command bridge and the registration hook of the uv table.
 */

#ifndef UVIEMON_LUA_SCRIPT_H
#define UVIEMON_LUA_SCRIPT_H

#ifdef UVIEMON_LUA

#include <cli.h>
#include <lua.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>


#define LUA_CAPTURE_LIMIT	(8u * 1024u * 1024u)

#define LUA_CAPTURE_MAX_DEPTH	8

#define LUA_COMMAND_REGISTRY	"uviemon.commands"

struct lua_capture {
	int saved_stdout;
	int saved_stderr;
	FILE *file;
	size_t limit;
	bool active;
};

bool lua_capture_begin(struct lua_capture *capture, size_t limit);
char *lua_capture_end(struct lua_capture *capture, size_t *length);
uint32_t lua_capture_depth(void);
void lua_capture_restore_to(uint32_t depth);

void lua_api_register(lua_State *state);
void lua_api_register_extension(lua_State *state);

bool lua_script_interrupted(void);

int lua_script_run_file(const char *path, int argc, char **argv);
int lua_script_run_chunk(const char *chunk);
int lua_script_run_stdin(int argc, char **argv);
int lua_script_import_directory(const char *directory);
bool lua_script_command_run(const char *command, int param_count,
			    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
bool lua_script_failed(void);

#endif /* UVIEMON_LUA */

#endif /* UVIEMON_LUA_SCRIPT_H */
