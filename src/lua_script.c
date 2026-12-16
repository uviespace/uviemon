/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    lua_script.c
 *
 * @brief optional Lua scripting integration
 *
 * The state creation, library subset, runner and error handling of the
 * lua command. Every invocation creates a fresh interpreter with the
 * base, table, string, math, utf8 and coroutine libraries, a bounded
 * allocator and a count hook that checks for SIGINT.
 */

#include <dirent.h>
#include <errno.h>
#include <lauxlib.h>
#include <lualib.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <lua_script.h>


#define LUA_MEMORY_BUDGET	(64u * 1024u * 1024u)

#define LUA_HOOK_INSTRUCTIONS	100000

#define LUA_STDIN_LIMIT		(1024u * 1024u)

enum script_read_status {
	SCRIPT_READ_OK,
	SCRIPT_READ_TOO_LARGE,
	SCRIPT_READ_ERROR,
};

struct lua_budget {
	size_t used;
	size_t limit;
};

static volatile sig_atomic_t lua_interrupt;

static jmp_buf *panic_jump;
static char panic_text[512];

static struct sigaction saved_actions[LUA_CAPTURE_MAX_DEPTH + 1];
static uint32_t sigint_depth;

static bool lua_failed;

static lua_State *extension_state;
static struct lua_budget extension_budget;

static const luaL_Reg libraries[] = {
	{LUA_GNAME,       luaopen_base},
	{LUA_TABLIBNAME,  luaopen_table},
	{LUA_STRLIBNAME,  luaopen_string},
	{LUA_MATHLIBNAME, luaopen_math},
	{LUA_UTF8LIBNAME, luaopen_utf8},
	{LUA_COLIBNAME,   luaopen_coroutine},
	{NULL,            NULL}
};


static void *script_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
	struct lua_budget *budget;

	void *result;


	budget = ud;

	if (nsize == 0) {
		free(ptr);

		if (budget->used >= osize)
			budget->used -= osize;
		else
			budget->used = 0;

		return NULL;
	}

	if (ptr == NULL) {
		if (nsize > budget->limit - budget->used)
			return NULL;

		result = malloc(nsize);
		if (result)
			budget->used += nsize;

		return result;
	}

	if (nsize > osize && nsize - osize > budget->limit - budget->used)
		return NULL;

	result = realloc(ptr, nsize);
	if (result == NULL)
		return NULL;

	budget->used = budget->used - osize + nsize;

	return result;
}


static int script_panic(lua_State *state)
{
	const char *message;


	message = lua_tostring(state, -1);
	if (message == NULL)
		message = "unprotected error";

	snprintf(panic_text, sizeof(panic_text), "%s", message);

	if (panic_jump != NULL)
		longjmp((*panic_jump), 1);

	return 0;
}


static void script_sigint(int sig)
{
	(void)sig;

	lua_interrupt = 1;
}


static void script_sigint_install(void)
{
	struct sigaction act;


	sigemptyset(&act.sa_mask);
	act.sa_handler = script_sigint;
	act.sa_flags   = 0;

	sigaction(SIGINT, &act, &saved_actions[sigint_depth]);
	sigint_depth++;
}


static void script_sigint_remove(void)
{
	if (sigint_depth == 0)
		return;

	sigint_depth--;
	sigaction(SIGINT, &saved_actions[sigint_depth], NULL);
}


static void script_hook(lua_State *state, lua_Debug *debug)
{
	(void)debug;

	if (lua_interrupt)
		luaL_error(state, "interrupted");
}


static void script_report(lua_State *state)
{
	const char *message;


	message = lua_tostring(state, -1);
	if (message == NULL)
		message = "unknown error";

	fprintf(stderr, "lua: %s\n", message);

	lua_pop(state, 1);
}


static void script_open_libraries(lua_State *state)
{
	size_t i;


	for (i = 0; libraries[i].name != NULL; i++) {
		luaL_requiref(state, libraries[i].name, libraries[i].func, 1);
		lua_pop(state, 1);
	}

	lua_pushnil(state);
	lua_setglobal(state, "dofile");

	lua_pushnil(state);
	lua_setglobal(state, "loadfile");
}


static void script_push_arg(lua_State *state, const char *path, int argc, char **argv)
{
	int i;


	lua_createtable(state, argc + 1, 1);

	lua_pushstring(state, path);
	lua_rawseti(state, -2, 0);

	for (i = 1; i <= argc; i++) {
		lua_pushstring(state, argv[i - 1]);
		lua_rawseti(state, -2, i);
	}

	lua_setglobal(state, "arg");
}


static enum script_read_status script_read_stdin(char **text, size_t *length)
{
	size_t used;
	size_t chunk;
	size_t capacity;

	char *bigger;
	char *buffer;


	capacity = 4096;

	used = 0;

	buffer = malloc(capacity);
	if (buffer == NULL)
		return SCRIPT_READ_ERROR;

	while (1) {
		if (used == capacity) {
			if (capacity == LUA_STDIN_LIMIT) {
				free(buffer);

				return SCRIPT_READ_TOO_LARGE;
			}

			capacity *= 2;
			if (capacity > LUA_STDIN_LIMIT)
				capacity = LUA_STDIN_LIMIT;

			bigger = realloc(buffer, capacity);
			if (bigger == NULL) {
				free(buffer);

				return SCRIPT_READ_ERROR;
			}

			buffer = bigger;
		}

		chunk = fread(buffer + used, 1, capacity - used, stdin);
		used += chunk;

		if (chunk == 0) {
			if (ferror(stdin)) {
				free(buffer);

				return SCRIPT_READ_ERROR;
			}

			break;
		}
	}

	(*text)   = buffer;
	(*length) = used;

	return SCRIPT_READ_OK;
}


static int lua_script_run(const char *path, const char *name,
			  const char *chunk, size_t length, bool push_arg,
			  int argc, char **argv)
{
	int status;
	int load_status;

	volatile uint32_t capture_before;

	volatile bool sigint_installed;

	jmp_buf frame;

	volatile sig_atomic_t interrupt_before;

	struct lua_budget budget;

	jmp_buf *outer_jump;

	lua_State *closing;

	lua_State *volatile state;


	budget.used  = 0;
	budget.limit = LUA_MEMORY_BUDGET;

	outer_jump = panic_jump;
	panic_jump = &frame;

	panic_text[0] = '\0';
	sigint_installed = false;

	interrupt_before = lua_interrupt;
	lua_interrupt = 0;

	capture_before = lua_capture_depth();

	state = NULL;

	if (setjmp(frame) != 0) {
		const char *message;


		if (panic_text[0] != '\0')
			message = panic_text;
		else
			message = "unprotected error";

		fprintf(stderr, "lua: %s\n", message);

		if (sigint_installed)
			script_sigint_remove();

		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);

		if (state != NULL) {
			closing = state;
			state = NULL;
			lua_close(closing);
		}

		lua_capture_restore_to(capture_before);

		lua_failed = true;
		panic_jump = outer_jump;

		return -1;
	}

#if LUA_VERSION_NUM >= 505
	state = lua_newstate(script_alloc, &budget, 0);
#else
	state = lua_newstate(script_alloc, &budget);
#endif

	if (state == NULL) {
		fprintf(stderr, "lua: cannot create interpreter\n");

		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);
		lua_failed = true;

		panic_jump = outer_jump;

		return -1;
	}

	lua_atpanic(state, script_panic);

	luaL_checkversion(state);

	script_open_libraries(state);
	lua_api_register(state);

	if (path != NULL) {
		load_status = luaL_loadfile(state, path);
		if (load_status == LUA_OK && push_arg)
			script_push_arg(state, path, argc, argv);
	} else if (name != NULL) {
		load_status = luaL_loadbuffer(state, chunk, length, name);
		if (load_status == LUA_OK && push_arg)
			script_push_arg(state, name, argc, argv);
	} else {
		load_status = luaL_loadstring(state, chunk);
	}

	if (load_status != LUA_OK) {
		script_report(state);

		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);
		lua_failed = true;

		closing = state;
		state = NULL;
		lua_close(closing);

		panic_jump = outer_jump;

		return -1;
	}

	lua_sethook(state, script_hook, LUA_MASKCOUNT, LUA_HOOK_INSTRUCTIONS);

	script_sigint_install();
	sigint_installed = true;

	status = lua_pcall(state, 0, 0, 0);

	lua_sethook(state, NULL, 0, 0);
	script_sigint_remove();
	sigint_installed = false;

	lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);

	if (status != LUA_OK) {
		script_report(state);

		lua_failed = true;

		closing = state;
		state = NULL;
		lua_close(closing);

		panic_jump = outer_jump;

		return -1;
	}

	closing = state;
	state = NULL;
	lua_close(closing);

	panic_jump = outer_jump;

	return 0;
}


static int script_name_compare(const void *a, const void *b)
{
	const char *const *left;
	const char *const *right;


	left = a;
	right = b;

	return strcmp((*left), (*right));
}


static void script_names_free(char **names, size_t count)
{
	size_t i;


	for (i = 0; i < count; i++)
		free(names[i]);

	free(names);
}


static char *script_path_join(const char *directory, const char *name)
{
	size_t length;

	char *path;


	length = strlen(directory) + strlen(name) + 2;

	path = malloc(length);
	if (path == NULL)
		return NULL;

	snprintf(path, length, "%s/%s", directory, name);

	return path;
}


static bool script_extension_open(void)
{
	jmp_buf frame;
	jmp_buf *outer_jump;

	lua_State *volatile state;


	if (extension_state != NULL)
		return true;

	extension_budget.used  = 0;
	extension_budget.limit = LUA_MEMORY_BUDGET;

	outer_jump = panic_jump;
	panic_jump = &frame;

	panic_text[0] = '\0';

	state = NULL;

	if (setjmp(frame) != 0) {
		const char *message;


		if (panic_text[0] != '\0')
			message = panic_text;
		else
			message = "unprotected error";

		fprintf(stderr, "lua: %s\n", message);

		if (state != NULL)
			lua_close(state);

		panic_jump = outer_jump;
		lua_failed = true;

		return false;
	}

#if LUA_VERSION_NUM >= 505
	state = lua_newstate(script_alloc, &extension_budget, 0);
#else
	state = lua_newstate(script_alloc, &extension_budget);
#endif

	if (state == NULL) {
		fprintf(stderr, "lua: cannot create interpreter\n");

		panic_jump = outer_jump;
		lua_failed = true;

		return false;
	}

	lua_atpanic(state, script_panic);
	luaL_checkversion(state);
	script_open_libraries(state);
	lua_api_register_extension(state);
	lua_sethook(state, script_hook, LUA_MASKCOUNT, LUA_HOOK_INSTRUCTIONS);

	lua_newtable(state);
	lua_setfield(state, LUA_REGISTRYINDEX, LUA_COMMAND_REGISTRY);

	extension_state = state;
	panic_jump = outer_jump;

	return true;
}


static uint32_t script_extension_command_count(void)
{
	uint32_t count;


	if (extension_state == NULL)
		return 0;

	count = 0;

	lua_getfield(extension_state, LUA_REGISTRYINDEX, LUA_COMMAND_REGISTRY);
	lua_pushnil(extension_state);

	while (lua_next(extension_state, -2) != 0) {
		count++;
		lua_pop(extension_state, 1);
	}

	lua_pop(extension_state, 1);

	return count;
}


static int script_call(lua_State *state, int nargs)
{
	int status;

	jmp_buf frame;
	jmp_buf *outer_jump;

	volatile bool sigint_installed;

	volatile sig_atomic_t interrupt_before;


	outer_jump = panic_jump;
	panic_jump = &frame;

	panic_text[0] = '\0';
	sigint_installed = false;

	interrupt_before = lua_interrupt;
	lua_interrupt = 0;

	if (setjmp(frame) != 0) {
		const char *message;


		if (panic_text[0] != '\0')
			message = panic_text;
		else
			message = "unprotected error";

		fprintf(stderr, "lua: %s\n", message);

		if (sigint_installed)
			script_sigint_remove();

		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);
		lua_failed = true;
		panic_jump = outer_jump;

		return -1;
	}

	script_sigint_install();
	sigint_installed = true;

	status = lua_pcall(state, nargs, 0, 0);

	script_sigint_remove();
	sigint_installed = false;

	lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);

	if (status != LUA_OK) {
		script_report(state);
		lua_failed = true;
		panic_jump = outer_jump;

		return -1;
	}

	panic_jump = outer_jump;

	return 0;
}


static int script_extension_import_file(const char *path)
{
	int load_status;
	int status;

	jmp_buf frame;
	jmp_buf *outer_jump;

	lua_State *state;


	state = extension_state;

	outer_jump = panic_jump;
	panic_jump = &frame;

	panic_text[0] = '\0';

	if (setjmp(frame) != 0) {
		const char *message;


		if (panic_text[0] != '\0')
			message = panic_text;
		else
			message = "unprotected error";

		fprintf(stderr, "lua: %s\n", message);

		lua_failed = true;
		lua_settop(state, 0);
		panic_jump = outer_jump;

		return -1;
	}

	load_status = luaL_loadfile(state, path);
	if (load_status == LUA_OK)
		script_push_arg(state, path, 0, NULL);

	if (load_status != LUA_OK) {
		script_report(state);
		lua_failed = true;
		lua_settop(state, 0);
		panic_jump = outer_jump;

		return -1;
	}

	status = script_call(state, 0);
	if (status != 0)
		lua_settop(state, 0);

	panic_jump = outer_jump;

	return status;
}


static int script_extension_invoke(const char *command, int param_count,
				   char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;
	int base;
	int status;

	jmp_buf frame;
	jmp_buf *outer_jump;

	volatile bool sigint_installed;

	volatile sig_atomic_t interrupt_before;

	lua_State *state;


	state = extension_state;
	base  = lua_gettop(state);

	outer_jump = panic_jump;
	panic_jump = &frame;

	panic_text[0] = '\0';
	sigint_installed = false;

	interrupt_before = lua_interrupt;
	lua_interrupt = 0;

	if (setjmp(frame) != 0) {
		const char *message;


		if (panic_text[0] != '\0')
			message = panic_text;
		else
			message = "unprotected error";

		fprintf(stderr, "lua: %s\n", message);

		if (sigint_installed)
			script_sigint_remove();

		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);
		lua_settop(state, base);
		lua_failed = true;
		panic_jump = outer_jump;

		return 1;
	}

	lua_getfield(state, LUA_REGISTRYINDEX, LUA_COMMAND_REGISTRY);
	lua_getfield(state, -1, command);

	if (!lua_isfunction(state, -1)) {
		lua_settop(state, base);
		lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);
		panic_jump = outer_jump;

		return 0;
	}

	lua_remove(state, -2);
	lua_pushstring(state, command);
	lua_createtable(state, param_count, 0);

	for (i = 0; i < param_count; i++) {
		lua_pushstring(state, params[i]);
		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	script_sigint_install();
	sigint_installed = true;

	status = lua_pcall(state, 2, 0, 0);

	script_sigint_remove();
	sigint_installed = false;

	lua_interrupt = (sig_atomic_t)(lua_interrupt | interrupt_before);

	if (status != LUA_OK) {
		script_report(state);
		lua_failed = true;
	}

	lua_settop(state, base);
	panic_jump = outer_jump;

	return 1;
}


bool lua_script_interrupted(void)
{
	return lua_interrupt != 0;
}


bool lua_script_failed(void)
{
	return lua_failed;
}


int lua_script_run_file(const char *path, int argc, char **argv)
{
	return lua_script_run(path, NULL, NULL, 0, true, argc, argv);
}


int lua_script_run_chunk(const char *chunk)
{
	return lua_script_run(NULL, NULL, chunk, 0, false, 0, NULL);
}


int lua_script_run_stdin(int argc, char **argv)
{
	int status;

	size_t length;

	char *text;


	switch (script_read_stdin(&text, &length)) {
	case SCRIPT_READ_OK:
		break;
	case SCRIPT_READ_TOO_LARGE:
		fprintf(stderr, "lua: script on standard input is larger than "
			"%u bytes\n", LUA_STDIN_LIMIT);
		lua_failed = true;

		return -1;
	default:
		fprintf(stderr, "lua: cannot read the script from standard input\n");
		lua_failed = true;

		return -1;
	}

	status = lua_script_run(NULL, "-", text, length, true, argc, argv);

	free(text);

	return status;
}


int lua_script_import_directory(const char *directory)
{
	DIR *dir;
	size_t count;
	size_t capacity;
	size_t i;

	struct dirent *entry;

	char **names;

	uint32_t before;
	uint32_t after;


	if (directory == NULL) {
		fprintf(stderr, "lua: import: no directory given\n");
		lua_failed = true;

		return -1;
	}

	names    = NULL;
	count    = 0;
	capacity = 0;

	dir = opendir(directory);
	if (dir == NULL) {
		fprintf(stderr, "lua: import: cannot open directory \"%s\": %s\n",
			directory, strerror(errno));
		lua_failed = true;

		return -1;
	}

	while (1) {
		size_t length;

		struct stat status;

		char *copy;
		char *path;


		entry = readdir(dir);
		if (entry == NULL)
			break;

		length = strlen(entry->d_name);
		if (length <= 4 || strcmp(entry->d_name + length - 4, ".lua") != 0)
			continue;

		path = script_path_join(directory, entry->d_name);
		if (path == NULL) {
			fprintf(stderr, "lua: out of memory\n");
			closedir(dir);
			script_names_free(names, count);
			lua_failed = true;

			return -1;
		}

		if (stat(path, &status) != 0 || !S_ISREG(status.st_mode)) {
			free(path);
			continue;
		}

		free(path);

		if (count == capacity) {
			size_t new_capacity;

			char **bigger;


			if (capacity == 0)
				new_capacity = 8;
			else
				new_capacity = capacity * 2;

			bigger = realloc(names, new_capacity * sizeof((*bigger)));
			if (bigger == NULL) {
				fprintf(stderr, "lua: out of memory\n");
				closedir(dir);
				script_names_free(names, count);
				lua_failed = true;

				return -1;
			}

			names    = bigger;
			capacity = new_capacity;
		}

		copy = strdup(entry->d_name);
		if (copy == NULL) {
			fprintf(stderr, "lua: out of memory\n");
			closedir(dir);
			script_names_free(names, count);
			lua_failed = true;

			return -1;
		}

		names[count++] = copy;
	}

	closedir(dir);

	if (count > 1)
		qsort(names, count, sizeof((*names)), script_name_compare);

	if (count == 0) {
		free(names);

		return 0;
	}

	if (!script_extension_open()) {
		script_names_free(names, count);

		return -1;
	}

	before = script_extension_command_count();

	for (i = 0; i < count; i++) {
		char *path;


		path = script_path_join(directory, names[i]);
		if (path == NULL) {
			fprintf(stderr, "lua: out of memory\n");
			lua_failed = true;
			continue;
		}

		(void)script_extension_import_file(path);

		free(path);
	}

	after = script_extension_command_count();

	script_names_free(names, count);

	return (int)(after - before);
}


bool lua_script_command_run(const char *command, int param_count,
			    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	if (extension_state == NULL)
		return false;

	return script_extension_invoke(command, param_count, params) != 0;
}
