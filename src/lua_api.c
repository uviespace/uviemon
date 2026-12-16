/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    lua_api.c
 *
 * @brief the uv scripting API
 *
 * The typed Lua API over the command dispatcher and the target layer:
 * uv.command runs a console command and returns its printed text, and
 * uv.mem, uv.wmem, uv.reg, uv.cpu, uv.target, uv.symbols, uv.file,
 * uv.devices, uv.dsu, uv.trace and uv.mmu read and write the same state the
 * console commands use.
 */

#include <lauxlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <address_map.h>
#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <lua_script.h>
#include <mmu_walk.h>
#include <target.h>
#include <uviemon.h>
#include <uviemon_reg.h>


#define API_MAX_ELEMENTS	(16u * 1024u * 1024u)

static const char * const api_mmu_status_names[] = {
	"valid",
	"invalid",
	"disabled",
	"past_end",
};


static int api_error(lua_State *state, const char *format, ...)
{
	va_list args;

	char message[256];


	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);

	lua_pushnil(state);
	lua_pushstring(state, message);

	return 2;
}


static bool api_integer(lua_State *state, int index, lua_Integer *value)
{
	int is_number;

	lua_Integer result;


	result = lua_tointegerx(state, index, &is_number);

	if (!is_number)
		return false;

	(*value) = result;

	return true;
}


static bool api_optional_integer(lua_State *state, int index, lua_Integer *value, lua_Integer fallback)
{
	if (lua_isnoneornil(state, index)) {
		(*value) = fallback;

		return true;
	}

	return api_integer(state, index, value);
}


static bool api_settings_bool(lua_State *state, const char *name, bool fallback)
{
	int type;

	bool value;


	value = fallback;

	lua_getglobal(state, "uv");

	type = lua_type(state, -1);
	if (type == LUA_TTABLE) {
		lua_getfield(state, -1, "settings");

		type = lua_type(state, -1);
		if (type == LUA_TTABLE) {
			lua_getfield(state, -1, name);

			if (!lua_isnil(state, -1))
				value = lua_toboolean(state, -1);

			lua_pop(state, 1);
		}

		lua_pop(state, 1);
	}

	lua_pop(state, 1);

	return value;
}


static char *api_capture(const char *line, bool *unknown, size_t *length)
{
	struct lua_capture capture;

	char *output;


	capture.saved_stdout = -1;
	capture.saved_stderr = -1;
	capture.file         = NULL;
	capture.limit        = 0;
	capture.active       = false;

	if (!lua_capture_begin(&capture, LUA_CAPTURE_LIMIT))
		return NULL;

	if (unknown != NULL)
		(*unknown) = 0;

	(void)uvie_run_input(line, unknown);

	output = lua_capture_end(&capture, length);

	return output;
}


static int api_command(lua_State *state)
{
	size_t length;
	size_t output_length;

	bool echo;
	bool unknown;
	bool captured;

	char *output;

	const char *line;


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a command string");

	line = lua_tolstring(state, 1, &length);
	if (uvie_input_requests_exit(line)) {
		lua_pushnil(state);
		lua_pushliteral(state, "not allowed from lua");

		return 2;
	}

	unknown = false;

	captured = api_settings_bool(state, "captured", true);
	echo     = api_settings_bool(state, "echo_result", false);

	if (!captured) {
		(void)uvie_run_input(line, &unknown);

		lua_pushliteral(state, "");

		if (unknown)
			lua_pushinteger(state, 1);
		else
			lua_pushinteger(state, 0);

		return 2;
	}

	output = api_capture(line, &unknown, &output_length);
	if (output == NULL) {
		lua_pushnil(state);
		lua_pushliteral(state, "capture unavailable");

		return 2;
	}

	lua_pushlstring(state, output, output_length);

	if (unknown)
		lua_pushinteger(state, 1);
	else
		lua_pushinteger(state, 0);

	if (echo) {
		fwrite(output, 1, output_length, stdout);
		fflush(stdout);
	}

	free(output);

	return 2;
}


static int api_file_load(lua_State *state)
{
	int used;
	int written;

	uint32_t cpu;
	uint32_t entry;

	size_t text_length;

	bool ok;

	lua_Integer address;

	char *output;

	const char *path;

	char line[1024];
	char object[256];


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a file path");

	path = lua_tostring(state, 1);

	used = snprintf(line, sizeof(line), "load %s", path);
	if (used < 0 || (size_t)used >= sizeof(line))
		return api_error(state, "path too long");

	if (!lua_isnoneornil(state, 2)) {
		if (!api_integer(state, 2, &address))
			return api_error(state, "expected an integer address");

		if (address < 0 || address > (lua_Integer)UINT32_MAX)
			return api_error(state, "address out of range");

		written = snprintf(line + used, sizeof(line) - (size_t)used,
				   " 0x%08x", (uint32_t)address);
		if (written < 0 || (size_t)written >= sizeof(line) - (size_t)used)
			return api_error(state, "path too long");

		used += written;
	}

	if (!lua_isnoneornil(state, 3)) {
		if (!api_integer(state, 3, &address))
			return api_error(state, "expected an integer cpu");

		if (address < 0 || address > (lua_Integer)UINT32_MAX)
			return api_error(state, "cpu out of range");

		written = snprintf(line + used, sizeof(line) - (size_t)used,
				   " %u", (uint32_t)address);
		if (written < 0 || (size_t)written >= sizeof(line) - (size_t)used)
			return api_error(state, "path too long");

		used += written;
	}

	output = api_capture(line, NULL, &text_length);
	if (output == NULL)
		return api_error(state, "capture unavailable");

	ok = target_get_loaded_object(object, sizeof(object), &entry, &cpu) &&
	     strcmp(object, path) == 0;
	if (!ok) {
		lua_pushnil(state);
		lua_pushlstring(state, output, text_length);

		free(output);

		return 2;
	}

	free(output);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_file_save(lua_State *state)
{
	int used;

	size_t text_length;

	bool ok;
	bool binary;
	bool existed;

	lua_Integer address;
	lua_Integer length_bytes;

	struct stat after;
	struct stat before;

	char *output;

	const char *path;
	const char *command;

	char line[1024];


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a file path");

	path = lua_tostring(state, 1);

	if (!api_integer(state, 2, &address))
		return api_error(state, "expected an integer address");

	if (!api_integer(state, 3, &length_bytes))
		return api_error(state, "expected an integer length");

	if (address < 0 || address > (lua_Integer)UINT32_MAX)
		return api_error(state, "address out of range");

	if (length_bytes <= 0 || (uint64_t)address + (uint64_t)length_bytes > 0x100000000ull)
		return api_error(state, "length out of range");

	if (lua_isnoneornil(state, 4))
		binary = false;
	else if (lua_type(state, 4) != LUA_TBOOLEAN)
		return api_error(state, "expected a boolean format");
	else
		binary = lua_toboolean(state, 4) != 0;

	if (binary)
		command = "bdump";
	else
		command = "dump";

	used = snprintf(line, sizeof(line), "%s 0x%08x %u %s", command,
			(uint32_t)address, (uint32_t)length_bytes, path);
	if (used < 0 || (size_t)used >= sizeof(line))
		return api_error(state, "path too long");

	existed = stat(path, &before) == 0;

	output = api_capture(line, NULL, &text_length);
	if (output == NULL)
		return api_error(state, "capture unavailable");

	ok = stat(path, &after) == 0 && after.st_size > 0;
	if (ok && existed) {
		ok = before.st_size != after.st_size ||
		     before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
		     before.st_mtim.tv_nsec != after.st_mtim.tv_nsec;
	}

	if (!ok) {
		lua_pushnil(state);
		lua_pushlstring(state, output, text_length);

		free(output);

		return 2;
	}

	free(output);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_mem(lua_State *state)
{
	uint32_t last;
	uint32_t first;
	uint32_t words;

	size_t i;
	size_t step;
	size_t bytes;
	size_t elements;

	lua_Integer cpu;
	lua_Integer addr;
	lua_Integer count;
	lua_Integer width;

	uint32_t *buffer;


	if (!api_integer(state, 1, &addr))
		return api_error(state, "expected an integer address");

	if (!api_integer(state, 2, &count))
		return api_error(state, "expected an integer element count");

	if (!api_optional_integer(state, 3, &width, 32))
		return api_error(state, "expected an integer width");

	if (!api_optional_integer(state, 4, &cpu, (lua_Integer)target_get_active_cpu()))
		return api_error(state, "expected an integer cpu");

	if (addr < 0 || addr > (lua_Integer)UINT32_MAX)
		return api_error(state, "address out of range");

	if (count < 0 || count > (lua_Integer)API_MAX_ELEMENTS)
		return api_error(state, "element count out of range");

	if (width != 8 && width != 16 && width != 32)
		return api_error(state, "width must be 8, 16 or 32");

	if (cpu < 0 || cpu > (lua_Integer)UINT32_MAX)
		return api_error(state, "cpu out of range");

	lua_createtable(state, (int)count, 0);

	if (count == 0)
		return 1;

	elements = (size_t)count;
	step = (size_t)width / 8;
	bytes = elements * step;
	if ((uint64_t)addr + bytes - 1 > UINT32_MAX)
		return api_error(state, "range out of range");

	if (width == 32) {
		buffer = malloc(elements * sizeof(uint32_t));
		if (buffer == NULL)
			return api_error(state, "out of memory");

		mem_read_words_cpu((uint32_t)addr, buffer, (uint32_t)elements, -1, (uint32_t)cpu);

		for (i = 0; i < elements; i++) {
			lua_pushinteger(state, (lua_Integer)buffer[i]);
			lua_rawseti(state, -2, (lua_Integer)i + 1);
		}

		free(buffer);

		return 1;
	}

	first = (uint32_t)addr & ~0x3u;
	last = (uint32_t)((uint64_t)addr + bytes - 1) & ~0x3u;
	words = (last - first) / 4 + 1;

	buffer = malloc((size_t)words * sizeof(uint32_t));
	if (buffer == NULL)
		return api_error(state, "out of memory");

	mem_read_words_cpu(first, buffer, words, -1, (uint32_t)cpu);

	for (i = 0; i < elements; i++) {
		uint32_t word;
		uint32_t offset;

		lua_Integer value;


		offset = (uint32_t)((uint64_t)addr + i * step) - first;
		word = buffer[offset / 4];

		if (width == 16) {
			if (offset & 0x2)
				value = (lua_Integer)(word & 0xFFFF);
			else
				value = (lua_Integer)(word >> 16);
		} else {
			value = (lua_Integer)((word >> (8 * (3 - (offset & 0x3)))) & 0xFF);
		}

		lua_pushinteger(state, value);
		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	free(buffer);

	return 1;
}


static int api_wmem(lua_State *state)
{
	uint32_t last;
	uint32_t first;
	uint32_t words;

	size_t i;
	size_t step;
	size_t bytes;
	size_t elements;

	lua_Integer cpu;
	lua_Integer addr;
	lua_Integer value;
	lua_Integer width;

	uint32_t *buffer;


	if (!api_integer(state, 1, &addr))
		return api_error(state, "expected an integer address");

	if (!lua_istable(state, 2))
		return api_error(state, "expected a table of values");

	if (!api_optional_integer(state, 3, &width, 32))
		return api_error(state, "expected an integer width");

	if (!api_optional_integer(state, 4, &cpu, (lua_Integer)target_get_active_cpu()))
		return api_error(state, "expected an integer cpu");

	if (addr < 0 || addr > (lua_Integer)UINT32_MAX)
		return api_error(state, "address out of range");

	if (width != 8 && width != 16 && width != 32)
		return api_error(state, "width must be 8, 16 or 32");

	if (cpu < 0 || cpu > (lua_Integer)UINT32_MAX)
		return api_error(state, "cpu out of range");

	elements = lua_rawlen(state, 2);
	if (elements > API_MAX_ELEMENTS)
		return api_error(state, "element count out of range");

	if (elements == 0) {
		lua_pushinteger(state, 0);

		return 1;
	}

	step = (size_t)width / 8;
	bytes = elements * step;
	if ((uint64_t)addr + bytes - 1 > UINT32_MAX)
		return api_error(state, "range out of range");

	for (i = 0; i < elements; i++) {
		lua_rawgeti(state, 2, (lua_Integer)i + 1);

		if (!api_integer(state, -1, &value)) {
			lua_pop(state, 1);

			return api_error(state, "value %zu is not an integer", i + 1);
		}

		lua_pop(state, 1);
	}

	first = (uint32_t)addr & ~0x3u;
	last = (uint32_t)((uint64_t)addr + bytes - 1) & ~0x3u;
	words = (last - first) / 4 + 1;

	if (width == 32) {
		buffer = malloc(elements * sizeof(uint32_t));
		if (buffer == NULL)
			return api_error(state, "out of memory");

		for (i = 0; i < elements; i++) {
			lua_rawgeti(state, 2, (lua_Integer)i + 1);
			(void)api_integer(state, -1, &value);
			lua_pop(state, 1);

			buffer[i] = (uint32_t)value;
		}

		mem_write_words_cpu((uint32_t)addr, buffer, (uint32_t)elements, -1, (uint32_t)cpu);

		free(buffer);

		lua_pushinteger(state, (lua_Integer)elements);

		return 1;
	}

	buffer = malloc((size_t)words * sizeof(uint32_t));
	if (buffer == NULL)
		return api_error(state, "out of memory");

	mem_read_words_cpu(first, buffer, words, -1, (uint32_t)cpu);

	for (i = 0; i < elements; i++) {
		uint32_t lane;
		uint32_t index;
		uint32_t offset;


		lua_rawgeti(state, 2, (lua_Integer)i + 1);
		(void)api_integer(state, -1, &value);
		lua_pop(state, 1);

		offset = (uint32_t)((uint64_t)addr + i * step) - first;
		index = offset / 4;

		if (width == 16) {
			if (offset & 0x2) {
				buffer[index] =
					(buffer[index] & 0xFFFF0000u) |
					((uint32_t)value & 0xFFFFu);
			} else {
				buffer[index] =
					(buffer[index] & 0x0000FFFFu) |
					(((uint32_t)value & 0xFFFFu) << 16);
			}
		} else {
			lane = 3 - (offset & 0x3);
			buffer[index] =
				(buffer[index] & ~(0xFFu << (8 * lane))) |
				(((uint32_t)value & 0xFFu) << (8 * lane));
		}
	}

	mem_write_words_cpu(first, buffer, words, -1, (uint32_t)cpu);

	free(buffer);

	lua_pushinteger(state, (lua_Integer)elements);

	return 1;
}


static int api_reg_get(lua_State *state)
{
	lua_Integer cpu;

	struct register_desc desc;

	const char *name;

	struct register_func_double *double_handler;

	struct register_func_float *float_handler;

	struct register_func_standard *handler;


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a register name");

	name = lua_tostring(state, 1);

	if (!api_optional_integer(state, 2, &cpu, (lua_Integer)target_get_active_cpu()))
		return api_error(state, "expected an integer cpu");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	desc = parse_register(name, (uint32_t)cpu);
	if (strcmp(desc.name, "inv") == 0)
		return api_error(state, "unknown register \"%s\"", name);

	if (strcmp(desc.name, "w") == 0)
		return api_error(state, "register \"%s\" has no single value", name);

	if (desc.type == FLOAT_REG) {
		float_handler = (struct register_func_float *)get_register_functions(desc);

		lua_pushnumber(state, (lua_Number)float_handler->get_value(desc).f);

		return 1;
	}

	if (desc.type == DOUBLE_REG) {
		double_handler = (struct register_func_double *)get_register_functions(desc);

		lua_pushnumber(state, (lua_Number)double_handler->get_value(desc).d);

		return 1;
	}

	if (desc.type != STANDARD_REG)
		return api_error(state, "register \"%s\" is not a register", name);

	handler = (struct register_func_standard *)get_register_functions(desc);

	lua_pushinteger(state, (lua_Integer)handler->get_value(desc));

	return 1;
}


static int api_reg_set(lua_State *state)
{
	lua_Integer cpu;
	lua_Integer value;

	union double_value double_value;

	union float_value float_value;

	struct register_desc desc;

	const char *name;

	struct register_func_double *double_handler;

	struct register_func_float *float_handler;

	struct register_func_standard *handler;


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a register name");

	name = lua_tostring(state, 1);

	if (!api_optional_integer(state, 3, &cpu, (lua_Integer)target_get_active_cpu()))
		return api_error(state, "expected an integer cpu");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	desc = parse_register(name, (uint32_t)cpu);
	if (strcmp(desc.name, "inv") == 0)
		return api_error(state, "unknown register \"%s\"", name);

	if (strcmp(desc.name, "w") == 0)
		return api_error(state, "register \"%s\" has no single value", name);

	if (desc.type == FLOAT_REG) {
		float_handler = (struct register_func_float *)get_register_functions(desc);

		if (!lua_isnumber(state, 2))
			return api_error(state, "expected a number value");

		float_value.f = (float)lua_tonumber(state, 2);
		float_handler->set_value(desc, float_value);

		lua_pushboolean(state, 1);

		return 1;
	}

	if (desc.type == DOUBLE_REG) {
		double_handler = (struct register_func_double *)get_register_functions(desc);

		if (!lua_isnumber(state, 2))
			return api_error(state, "expected a number value");

		double_value.d = (double)lua_tonumber(state, 2);
		double_handler->set_value(desc, double_value);

		lua_pushboolean(state, 1);

		return 1;
	}

	if (desc.type != STANDARD_REG)
		return api_error(state, "register \"%s\" is not a register", name);

	if (!api_integer(state, 2, &value))
		return api_error(state, "expected an integer value");

	handler = (struct register_func_standard *)get_register_functions(desc);

	handler->set_value(desc, (uint32_t)value);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_cpu_count(lua_State *state)
{
	lua_pushinteger(state, (lua_Integer)target_get_cpu_count());

	return 1;
}


static int api_cpu_active(lua_State *state)
{
	lua_pushinteger(state, (lua_Integer)target_get_active_cpu());

	return 1;
}


static int api_cpu_enabled(lua_State *state)
{
	lua_Integer cpu;


	if (!api_integer(state, 1, &cpu))
		return api_error(state, "expected an integer cpu");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	lua_pushboolean(state, target_get_cpu_enabled((uint32_t)cpu));

	return 1;
}


static int api_cpu_set_active(lua_State *state)
{
	lua_Integer cpu;


	if (!api_integer(state, 1, &cpu))
		return api_error(state, "expected an integer cpu");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	target_set_active_cpu((uint32_t)cpu);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_cpu_set_enabled(lua_State *state)
{
	lua_Integer cpu;


	if (!api_integer(state, 1, &cpu))
		return api_error(state, "expected an integer cpu");

	if (lua_type(state, 2) != LUA_TBOOLEAN)
		return api_error(state, "expected a boolean state");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	target_set_cpu_enabled((uint32_t)cpu, lua_toboolean(state, 2) != 0);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_target_cpu_type(lua_State *state)
{
	switch (target_get_connected_cpu_type()) {
	case GR712RC:
		lua_pushliteral(state, "GR712RC");
		break;
	case GR740:
		lua_pushliteral(state, "GR740");
		break;
	case GR716:
		lua_pushliteral(state, "GR716");
		break;
	default:
		lua_pushnil(state);
		lua_pushliteral(state, "unknown cpu type");

		return 2;
	}

	return 1;
}


static int api_target_clock(lua_State *state)
{
	lua_pushinteger(state, (lua_Integer)target_get_clock_frequency());

	return 1;
}


static const char *api_bank_kind(enum ram_bank_kind kind)
{
	switch (kind) {
	case RAM_BANK_SRAM:
		return "sram";
	case RAM_BANK_SDRAM:
		return "sdram";
	case RAM_BANK_AHB_SRAM:
		return "ahb_sram";
	default:
		return "generic";
	}
}


static int api_target_ram_banks(lua_State *state)
{
	uint32_t i;
	uint32_t count;

	struct target_ram_bank banks[8];


	count = target_get_ram_banks(banks, 8);

	lua_createtable(state, (int)count, 0);

	for (i = 0; i < count; i++) {
		lua_createtable(state, 0, 4);

		lua_pushinteger(state, (lua_Integer)banks[i].start);
		lua_setfield(state, -2, "base");

		lua_pushinteger(state, (lua_Integer)banks[i].size);
		lua_setfield(state, -2, "size");

		lua_pushstring(state, api_bank_kind(banks[i].kind));
		lua_setfield(state, -2, "kind");

		lua_pushboolean(state, banks[i].cacheable);
		lua_setfield(state, -2, "cacheable");

		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	return 1;
}


static int api_target_sdram(lua_State *state)
{
	uint32_t count;
	uint32_t size_mb;


	count = 0;
	size_mb = target_get_sdram_bank_size(&count);
	if (size_mb == 0) {
		lua_pushnil(state);

		return 1;
	}

	lua_createtable(state, 0, 2);

	lua_pushinteger(state, (lua_Integer)count);
	lua_setfield(state, -2, "count");

	lua_pushinteger(state, (lua_Integer)size_mb);
	lua_setfield(state, -2, "size_mb");

	return 1;
}


static int api_target_entry_point(lua_State *state)
{
	uint32_t entry;

	lua_Integer cpu;


	if (!api_integer(state, 1, &cpu))
		return api_error(state, "expected an integer cpu");

	if (cpu < 0 || cpu >= (lua_Integer)target_get_cpu_count())
		return api_error(state, "CPU not found");

	if (!target_get_entry_point((uint32_t)cpu, &entry)) {
		lua_pushnil(state);
		lua_pushliteral(state, "no entry point");

		return 2;
	}

	lua_pushinteger(state, (lua_Integer)entry);

	return 1;
}


static int api_symbols_lookup(lua_State *state)
{
	uint32_t address;

	const char *name;


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a symbol name");

	name = lua_tostring(state, 1);
	if (!symbols_resolve(name, &address)) {
		lua_pushnil(state);
		lua_pushliteral(state, "symbol not found");

		return 2;
	}

	lua_pushinteger(state, (lua_Integer)address);

	return 1;
}


static int api_symbols_list(lua_State *state)
{
	uint8_t type;

	uint32_t address;

	size_t cursor;

	lua_Integer index;

	const char *name;


	cursor = 0;
	index = 1;

	lua_createtable(state, 0, 0);

	while (symbols_next(&cursor, &name, &address, &type)) {
		lua_createtable(state, 0, 3);

		lua_pushinteger(state, (lua_Integer)address);
		lua_setfield(state, -2, "address");

		lua_pushinteger(state, (lua_Integer)type);
		lua_setfield(state, -2, "type");

		lua_pushstring(state, name);
		lua_setfield(state, -2, "name");

		lua_rawseti(state, -2, index++);
	}

	return 1;
}


static const char *api_device_kind(uint8_t type)
{
	switch (type) {
	case AMBAPP_VISIT_AHBMASTER:
		return "ahb_master";
	case AMBAPP_VISIT_AHBSLAVE:
		return "ahb_slave";
	case AMBAPP_VISIT_APBSLAVE:
		return "apb_slave";
	default:
		return "unknown";
	}
}


static int api_devices_list(lua_State *state)
{
	uint32_t i;
	uint32_t count;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	count = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	lua_createtable(state, (int)count, 0);

	for (i = 0; i < count; i++) {
		lua_createtable(state, 0, 10);

		lua_pushstring(state, info_sys_device_name(devs[i].vendor, devs[i].device));
		lua_setfield(state, -2, "name");

		lua_pushstring(state, info_sys_vendor(devs[i].vendor));
		lua_setfield(state, -2, "vendor_name");

		lua_pushinteger(state, (lua_Integer)devs[i].vendor);
		lua_setfield(state, -2, "vendor");

		lua_pushinteger(state, (lua_Integer)devs[i].device);
		lua_setfield(state, -2, "device");

		lua_pushinteger(state, (lua_Integer)devs[i].ver);
		lua_setfield(state, -2, "version");

		lua_pushinteger(state, (lua_Integer)devs[i].irq);
		lua_setfield(state, -2, "irq");

		lua_pushinteger(state, (lua_Integer)devs[i].base);
		lua_setfield(state, -2, "base");

		lua_pushstring(state, api_device_kind(devs[i].type));
		lua_setfield(state, -2, "kind");

		lua_pushinteger(state, (lua_Integer)devs[i].index);
		lua_setfield(state, -2, "index");

		lua_pushinteger(state, (lua_Integer)devs[i].bus);
		lua_setfield(state, -2, "bus");

		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	return 1;
}


static bool api_cpu_argument(lua_State *state, int index, lua_Integer fallback, uint32_t *cpu)
{
	lua_Integer value;


	if (!api_optional_integer(state, index, &value, fallback))
		return false;

	if (value < 0 || value >= (lua_Integer)target_get_cpu_count())
		return false;

	(*cpu) = (uint32_t)value;

	return true;
}


static int api_dsu_base(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushinteger(state, (lua_Integer)dsu_get_base(cpu));

	return 1;
}


static int api_dsu_ctrl(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushinteger(state, (lua_Integer)dsu_get_dsu_ctrl(cpu));

	return 1;
}


static int api_dsu_powered_down(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushboolean(state, dsu_get_cpu_state(cpu) != 0);

	return 1;
}


static int api_dsu_asi(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushinteger(state, (lua_Integer)dsu_get_asi_reg(cpu));

	return 1;
}


static int api_dsu_set_asi(lua_State *state)
{
	uint32_t cpu;

	lua_Integer asi;


	if (!api_integer(state, 1, &asi))
		return api_error(state, "expected an integer asi");

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	dsu_set_asi_reg(cpu, (uint32_t)asi);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_dsu_read(lua_State *state)
{
	uint32_t cpu;

	lua_Integer address;


	if (!api_integer(state, 1, &address))
		return api_error(state, "expected an integer address");

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, (uint32_t)address));

	return 1;
}


static int api_dsu_write(lua_State *state)
{
	uint32_t cpu;

	lua_Integer value;
	lua_Integer address;


	if (!api_integer(state, 1, &address))
		return api_error(state, "expected an integer address");

	if (!api_integer(state, 2, &value))
		return api_error(state, "expected an integer value");

	if (!api_cpu_argument(state, 3, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	dsu_asi_write(cpu, (uint32_t)address, (uint32_t)value);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_dsu_window(lua_State *state)
{
	uint32_t i;
	uint32_t cpu;

	lua_Integer cwp;

	const char *kind;

	uint32_t window[NWINDOWS];


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a window kind");

	kind = lua_tostring(state, 1);

	if (!api_optional_integer(state, 2, &cwp, 0))
		return api_error(state, "expected an integer window");

	if (cwp < 0 || cwp >= NWINDOWS)
		return api_error(state, "window %d is not available", (int)cwp);

	if (!api_cpu_argument(state, 3, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	if (strcmp(kind, "in") == 0)
		dsu_get_input_reg_window(cpu, (uint32_t)cwp, window);
	else if (strcmp(kind, "out") == 0)
		dsu_get_output_reg_window(cpu, (uint32_t)cwp, window);
	else if (strcmp(kind, "local") == 0)
		dsu_get_local_reg_window(cpu, (uint32_t)cwp, window);
	else if (strcmp(kind, "global") == 0)
		dsu_get_global_reg(cpu, window);
	else
		return api_error(state, "unknown window kind \"%s\"", kind);

	lua_createtable(state, NWINDOWS, 0);

	for (i = 0; i < NWINDOWS; i++) {
		lua_pushinteger(state, (lua_Integer)window[i]);
		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	return 1;
}


static int api_trace_enabled(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushboolean(state, (dsu_get_dsu_ctrl(cpu) & DSU_CTRL_TE) != 0);

	return 1;
}


static int api_trace_set_enabled(lua_State *state)
{
	uint32_t cpu;


	if (lua_type(state, 1) != LUA_TBOOLEAN)
		return api_error(state, "expected a boolean state");

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	if (lua_toboolean(state, 1))
		dsu_set_cpu_trace(cpu);
	else
		dsu_clear_cpu_trace(cpu);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_trace_ahb_ctrl(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	lua_pushinteger(state, (lua_Integer)dsu_get_ahb_trace_ctrl(cpu));

	return 1;
}


static int api_trace_set_ahb_ctrl(lua_State *state)
{
	uint32_t cpu;

	lua_Integer value;


	if (!api_integer(state, 1, &value))
		return api_error(state, "expected an integer value");

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	dsu_set_ahb_trace_ctrl(cpu, (uint32_t)value);

	lua_pushboolean(state, 1);

	return 1;
}


static int api_trace_instruction(lua_State *state)
{
	uint32_t i;
	uint32_t cpu;
	uint32_t buf_lines;

	lua_Integer count;

	struct instr_trace_buffer_line lines[DSU_INST_TRCE_BUF_LINES_MAX];


	buf_lines = dsu_get_instr_trace_buf_lines();

	if (!api_optional_integer(state, 1, &count, 10))
		return api_error(state, "expected a positive integer");

	if (count < 0)
		return api_error(state, "expected a positive integer");

	if ((lua_Integer)buf_lines < count)
		count = (lua_Integer)buf_lines;

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	if (!(dsu_get_dsu_ctrl(cpu) & DSU_CTRL_TE)) {
		lua_pushnil(state);
		lua_pushliteral(state, "trace is disabled");

		return 2;
	}

	lua_createtable(state, (int)count, 0);

	if (count == 0)
		return 1;

	dsu_get_instr_trace_buffer(cpu, lines, (uint32_t)count, 0);

	for (i = 0; i < (uint32_t)count; i++) {
		lua_createtable(state, 0, 7);

		lua_pushinteger(state, (lua_Integer)(lines[i].field[0] & 0x3fffffff));
		lua_setfield(state, -2, "time");

		lua_pushinteger(state, (lua_Integer)(lines[i].field[2] & 0xfffffffc));
		lua_setfield(state, -2, "pc");

		lua_pushinteger(state, (lua_Integer)lines[i].load_store_param);
		lua_setfield(state, -2, "parameter");

		lua_pushinteger(state, (lua_Integer)lines[i].field[3]);
		lua_setfield(state, -2, "opcode");

		lua_pushboolean(state, (lines[i].field[2] & 0x2) != 0);
		lua_setfield(state, -2, "trapped");

		lua_pushboolean(state, (lines[i].field[2] & 0x1) != 0);
		lua_setfield(state, -2, "error");

		lua_pushboolean(state, (lines[i].field[0] & 0x40000000) != 0);
		lua_setfield(state, -2, "multi_cycle");

		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	return 1;
}


static void api_trace_ahb_data(lua_State *state, const struct ahb_trace_buffer_line *line)
{
	if (target_get_connected_cpu_type() == GR740) {
		lua_createtable(state, 4, 0);

		lua_pushinteger(state, (lua_Integer)line->load_store_data_127_96);
		lua_rawseti(state, -2, 1);

		lua_pushinteger(state, (lua_Integer)line->load_store_data_95_64);
		lua_rawseti(state, -2, 2);

		lua_pushinteger(state, (lua_Integer)line->load_store_data_63_32);
		lua_rawseti(state, -2, 3);

		lua_pushinteger(state, (lua_Integer)line->load_store_data);
		lua_rawseti(state, -2, 4);

		return;
	}

	lua_createtable(state, 1, 0);

	lua_pushinteger(state, (lua_Integer)line->load_store_data);
	lua_rawseti(state, -2, 1);
}


static int api_trace_ahb(lua_State *state)
{
	uint32_t i;
	uint32_t cpu;
	uint32_t first;

	lua_Integer length;

	struct ahb_trace_buffer_line line;


	if (!api_optional_integer(state, 1, &length, (lua_Integer)DSU_AHB_TRCE_BUF_LINES))
		return api_error(state, "expected a positive integer");

	if (length < 0)
		return api_error(state, "expected a positive integer");

	if ((lua_Integer)DSU_AHB_TRCE_BUF_LINES < length)
		length = (lua_Integer)DSU_AHB_TRCE_BUF_LINES;

	if (!api_cpu_argument(state, 2, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	if (!(dsu_get_ahb_trace_ctrl(cpu) & DSU_AHB_TRACE_CTRL_EN)) {
		lua_pushnil(state);
		lua_pushliteral(state, "trace is disabled");

		return 2;
	}

	lua_createtable(state, (int)length, 0);

	if (length == 0)
		return 1;

	first = (dsu_get_ahb_trace_idx(cpu) >> 4) & (DSU_AHB_TRCE_BUF_LINES - 1);
	first -= (uint32_t)length;

	for (i = 0; i < (uint32_t)length; i++) {
		dsu_get_ahb_trace_line(cpu, (first + i) & (DSU_AHB_TRCE_BUF_LINES - 1), &line);

		lua_createtable(state, 0, 11);

		lua_pushinteger(state, (lua_Integer)line.field[0]);
		lua_setfield(state, -2, "time");

		lua_pushinteger(state, (lua_Integer)line.load_store_addr);
		lua_setfield(state, -2, "address");

		api_trace_ahb_data(state, &line);
		lua_setfield(state, -2, "data");

		lua_pushboolean(state, line.hwrite != 0);
		lua_setfield(state, -2, "write");

		lua_pushinteger(state, (lua_Integer)line.htrans);
		lua_setfield(state, -2, "trans");

		lua_pushinteger(state, (lua_Integer)line.hsize);
		lua_setfield(state, -2, "size");

		lua_pushinteger(state, (lua_Integer)line.hburst);
		lua_setfield(state, -2, "burst");

		lua_pushinteger(state, (lua_Integer)line.hmaster);
		lua_setfield(state, -2, "master");

		lua_pushboolean(state, line.hmastlock != 0);
		lua_setfield(state, -2, "lock");

		lua_pushinteger(state, (lua_Integer)line.hresp);
		lua_setfield(state, -2, "resp");

		lua_pushinteger(state, (lua_Integer)line.hirq);
		lua_setfield(state, -2, "irq");

		lua_rawseti(state, -2, (lua_Integer)i + 1);
	}

	return 1;
}


static int api_mmu_translate(lua_State *state)
{
	uint32_t pa;
	uint32_t cpu;
	uint32_t pte;

	lua_Integer ctx;
	lua_Integer address;

	enum mmu_translate_status status;


	if (!api_integer(state, 1, &address))
		return api_error(state, "expected an integer address");

	if (!api_optional_integer(state, 2, &ctx, -1))
		return api_error(state, "expected an integer context");

	if (ctx < INT32_MIN || ctx > INT32_MAX)
		return api_error(state, "expected an integer context");

	if (!api_cpu_argument(state, 3, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	pa = 0;
	pte = 0;

	status = mmu_translate(cpu, (uint32_t)address, (int32_t)ctx, ctx >= 0, false, &pa, &pte);

	lua_createtable(state, 0, 4);

	lua_pushinteger(state, (lua_Integer)(uint32_t)address);
	lua_setfield(state, -2, "va");

	lua_pushstring(state, api_mmu_status_names[status]);
	lua_setfield(state, -2, "status");

	if (status == MMU_TRANSLATE_VALID) {
		lua_pushinteger(state, (lua_Integer)pa);
		lua_setfield(state, -2, "pa");

		lua_pushinteger(state, (lua_Integer)pte);
		lua_setfield(state, -2, "pte");
	}

	return 1;
}


static int api_mmu_registers(lua_State *state)
{
	uint32_t cpu;


	if (!api_cpu_argument(state, 1, (lua_Integer)target_get_active_cpu(), &cpu))
		return api_error(state, "CPU not found");

	dsu_set_asi_reg(cpu, MMU_ASI);

	lua_createtable(state, 0, 5);

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, MMU_CTRL_OFFSET));
	lua_setfield(state, -2, "ctrl");

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, MMU_CTX_OFFSET));
	lua_setfield(state, -2, "ctx");

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, MMU_CTAB_PTR_OFFSET));
	lua_setfield(state, -2, "ctp");

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, MMU_FAULT_STATUS_OFFSET));
	lua_setfield(state, -2, "fsr");

	lua_pushinteger(state, (lua_Integer)dsu_asi_read(cpu, MMU_FAULT_ADDR_OFFSET));
	lua_setfield(state, -2, "far");

	return 1;
}


static int api_version(lua_State *state)
{
	lua_pushliteral(state, VERSION);

	return 1;
}


static int api_index(lua_State *state)
{
	const char *key;


	key = lua_tostring(state, 2);
	if (key != NULL && strcmp(key, "interrupted") == 0) {
		lua_pushboolean(state, lua_script_interrupted());

		return 1;
	}

	lua_pushnil(state);

	return 1;
}


static int api_newindex(lua_State *state)
{
	const char *key;


	key = lua_tostring(state, 2);
	if (key != NULL && strcmp(key, "interrupted") == 0)
		return luaL_error(state, "uv.interrupted is read-only");

	lua_rawset(state, 1);

	return 0;
}


static bool api_command_name_valid(const char *name, size_t length)
{
	size_t i;


	if (length == 0 || length >= MAX_PARAM_LENGTH)
		return false;

	for (i = 0; i < length; i++) {
		char c;


		c = name[i];

		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')
			continue;

		return false;
	}

	return true;
}


static int api_register_command(lua_State *state)
{
	size_t length;

	const char *name;


	if (lua_type(state, 1) != LUA_TSTRING)
		return api_error(state, "expected a command name");

	name = lua_tolstring(state, 1, &length);
	if (!api_command_name_valid(name, length))
		return api_error(state, "invalid command name");

	if (lua_type(state, 2) != LUA_TFUNCTION)
		return api_error(state, "expected a handler function");

	if (cli_command_exists(name))
		return api_error(state, "command \"%s\" is already a built-in command", name);

	lua_getfield(state, LUA_REGISTRYINDEX, LUA_COMMAND_REGISTRY);
	if (!lua_istable(state, -1)) {
		lua_pop(state, 1);
		return api_error(state, "command registry unavailable");
	}

	lua_getfield(state, -1, name);
	if (!lua_isnil(state, -1)) {
		lua_pop(state, 2);
		return api_error(state, "command \"%s\" is already registered", name);
	}

	lua_pop(state, 1);
	lua_pushvalue(state, 2);
	lua_setfield(state, -2, name);
	lua_pop(state, 1);

	lua_pushboolean(state, 1);

	return 1;
}


static void api_set_function(lua_State *state, const char *name, lua_CFunction function)
{
	lua_pushcfunction(state, function);
	lua_setfield(state, -2, name);
}


void lua_api_register(lua_State *state)
{
	lua_newtable(state);

	api_set_function(state, "command", api_command);
	api_set_function(state, "mem", api_mem);
	api_set_function(state, "wmem", api_wmem);
	api_set_function(state, "version", api_version);

	lua_newtable(state);
	api_set_function(state, "get", api_reg_get);
	api_set_function(state, "set", api_reg_set);
	lua_setfield(state, -2, "reg");

	lua_newtable(state);
	api_set_function(state, "count", api_cpu_count);
	api_set_function(state, "active", api_cpu_active);
	api_set_function(state, "enabled", api_cpu_enabled);
	api_set_function(state, "set_active", api_cpu_set_active);
	api_set_function(state, "set_enabled", api_cpu_set_enabled);
	lua_setfield(state, -2, "cpu");

	lua_newtable(state);
	api_set_function(state, "cpu_type", api_target_cpu_type);
	api_set_function(state, "clock", api_target_clock);
	api_set_function(state, "ram_banks", api_target_ram_banks);
	api_set_function(state, "sdram", api_target_sdram);
	api_set_function(state, "entry_point", api_target_entry_point);
	lua_setfield(state, -2, "target");

	lua_newtable(state);
	api_set_function(state, "lookup", api_symbols_lookup);
	api_set_function(state, "list", api_symbols_list);
	lua_setfield(state, -2, "symbols");

	lua_newtable(state);
	api_set_function(state, "load", api_file_load);
	api_set_function(state, "save", api_file_save);
	lua_setfield(state, -2, "file");

	lua_newtable(state);
	api_set_function(state, "list", api_devices_list);
	lua_setfield(state, -2, "devices");

	lua_newtable(state);
	api_set_function(state, "base", api_dsu_base);
	api_set_function(state, "ctrl", api_dsu_ctrl);
	api_set_function(state, "powered_down", api_dsu_powered_down);
	api_set_function(state, "asi", api_dsu_asi);
	api_set_function(state, "set_asi", api_dsu_set_asi);
	api_set_function(state, "read", api_dsu_read);
	api_set_function(state, "write", api_dsu_write);
	api_set_function(state, "window", api_dsu_window);
	lua_setfield(state, -2, "dsu");

	lua_newtable(state);
	api_set_function(state, "enabled", api_trace_enabled);
	api_set_function(state, "set_enabled", api_trace_set_enabled);
	api_set_function(state, "ahb_ctrl", api_trace_ahb_ctrl);
	api_set_function(state, "set_ahb_ctrl", api_trace_set_ahb_ctrl);
	api_set_function(state, "instruction", api_trace_instruction);
	api_set_function(state, "ahb", api_trace_ahb);
	lua_setfield(state, -2, "trace");

	lua_newtable(state);
	api_set_function(state, "translate", api_mmu_translate);
	api_set_function(state, "registers", api_mmu_registers);
	lua_setfield(state, -2, "mmu");

	lua_newtable(state);
	lua_pushboolean(state, 0);
	lua_setfield(state, -2, "echo_result");
	lua_pushboolean(state, 1);
	lua_setfield(state, -2, "captured");
	lua_setfield(state, -2, "settings");

	lua_newtable(state);
	lua_pushcfunction(state, api_index);
	lua_setfield(state, -2, "__index");
	lua_pushcfunction(state, api_newindex);
	lua_setfield(state, -2, "__newindex");
	lua_setmetatable(state, -2);

	lua_setglobal(state, "uv");
}


void lua_api_register_extension(lua_State *state)
{
	lua_api_register(state);

	lua_getglobal(state, "uv");
	api_set_function(state, "register_command", api_register_command);
	lua_pop(state, 1);
}
