/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    lua_capture.c
 *
 * @brief output capture for the Lua command bridge
 *
 * The descriptor capture of uv.command: file descriptors 1 and 2 are
 * redirected to an unlinked temporary file for the duration of a
 * console command and read back afterwards. Nested captures are kept on
 * a bounded stack, and every path that leaves a script restores the
 * descriptors of the enclosing console.
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <lua_script.h>


#define TRUNCATION_MARKER "\n[lua: output truncated]\n"

static struct lua_capture *capture_stack[LUA_CAPTURE_MAX_DEPTH];
static uint32_t capture_depth;


static void capture_restore_descriptors(struct lua_capture *capture)
{
	if (capture->saved_stdout >= 0)
		dup2(capture->saved_stdout, STDOUT_FILENO);

	if (capture->saved_stderr >= 0)
		dup2(capture->saved_stderr, STDERR_FILENO);

	if (capture->saved_stdout >= 0) {
		close(capture->saved_stdout);
		capture->saved_stdout = -1;
	}

	if (capture->saved_stderr >= 0) {
		close(capture->saved_stderr);
		capture->saved_stderr = -1;
	}
}


static void capture_restore(struct lua_capture *capture)
{
	capture_restore_descriptors(capture);

	if (capture->file) {
		fclose(capture->file);
		capture->file = NULL;
	}

	capture->active = false;
}


bool lua_capture_begin(struct lua_capture *capture, size_t limit)
{
	int result;


	if (capture == NULL || capture->active)
		return false;

	if (capture_depth >= LUA_CAPTURE_MAX_DEPTH)
		return false;

	capture->saved_stdout = -1;
	capture->saved_stderr = -1;
	capture->file         = NULL;

	fflush(NULL);

	capture->saved_stdout = dup(STDOUT_FILENO);
	if (capture->saved_stdout < 0)
		return false;

	capture->saved_stderr = dup(STDERR_FILENO);
	if (capture->saved_stderr < 0) {
		close(capture->saved_stdout);
		capture->saved_stdout = -1;

		return false;
	}

	capture->file = tmpfile();
	if (capture->file == NULL) {
		close(capture->saved_stdout);
		close(capture->saved_stderr);
		capture->saved_stdout = -1;
		capture->saved_stderr = -1;

		return false;
	}

	result = dup2(fileno(capture->file), STDOUT_FILENO);
	if (result < 0) {
		capture_restore(capture);

		return false;
	}

	result = dup2(fileno(capture->file), STDERR_FILENO);
	if (result < 0) {
		capture_restore(capture);

		return false;
	}

	capture->limit  = limit;
	capture->active = true;

	capture_stack[capture_depth++] = capture;

	return true;
}


char *lua_capture_end(struct lua_capture *capture, size_t *length)
{
	int fd;

	size_t done;
	size_t size;
	size_t marker;

	ssize_t result;

	struct stat status;

	char *text;


	if (capture == NULL || !capture->active) {
		if (length)
			(*length) = 0;

		return NULL;
	}

	fflush(NULL);

	if (capture_depth > 0 && capture_stack[capture_depth - 1] == capture)
		capture_depth--;

	fd = fileno(capture->file);

	capture_restore_descriptors(capture);

	if (fstat(fd, &status) != 0) {
		fclose(capture->file);
		capture->file   = NULL;
		capture->active = false;

		if (length)
			(*length) = 0;

		return NULL;
	}

	size = (size_t)status.st_size;
	if (size > capture->limit)
		size = capture->limit;

	marker = 0;

	if ((size_t)status.st_size > size)
		marker = strlen(TRUNCATION_MARKER);

	text = malloc(size + marker + 1);
	if (text == NULL) {
		fclose(capture->file);
		capture->file   = NULL;
		capture->active = false;

		if (length)
			(*length) = 0;

		return NULL;
	}

	done = 0;

	if (lseek(fd, 0, SEEK_SET) == (off_t)-1) {
		fclose(capture->file);
		capture->file   = NULL;
		capture->active = false;
		free(text);

		if (length)
			(*length) = 0;

		return NULL;
	}

	while (done < size) {
		result = read(fd, text + done, size - done);
		if (result < 0 && errno == EINTR)
			continue;

		if (result <= 0)
			break;

		done += (size_t)result;
	}

	fclose(capture->file);
	capture->file   = NULL;
	capture->active = false;

	if (marker) {
		memcpy(text + done, TRUNCATION_MARKER, marker);
		done += marker;
	}

	text[done] = '\0';

	if (length)
		(*length) = done;

	return text;
}


uint32_t lua_capture_depth(void)
{
	return capture_depth;
}


/* restore every capture above the given depth, the panic path of a
 * nested interpreter leaves the captures of its caller in place
 *
 * @param depth the capture depth of the caller
 */

void lua_capture_restore_to(uint32_t depth)
{
	if (depth > capture_depth)
		depth = capture_depth;

	while (capture_depth > depth) {
		capture_depth--;

		fflush(NULL);
		capture_restore(capture_stack[capture_depth]);
	}
}
