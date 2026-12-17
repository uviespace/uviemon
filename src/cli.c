/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    cli.c
 *
 * @brief command line interface of uviemon
 *
 * The console shell of uviemon: the command dispatch table, the
 * command stream runner for batch files and the shared parameter
 * parsing. The individual commands are implemented in the command
 * files under verbs/, one per verb.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cli.h>
#include <lua_script.h>
#include <timelock.h>
#include <uviemon_io.h>


/* set by uvie_set_command_echo() for batch files */

static bool echo_commands;

/* set by uvie_set_command_echo_prefix() */

static char echo_prefix[MAX_PARAM_LENGTH + 1];

/* set while the interactive loop reads stdin */

static bool standard_input_owned;

static const struct command commands[] = {
	{"help",	&cli_help},
	{"scan",	&cli_scan},
	{"reset",	&cli_reset},
	{"ambapp",	&cli_ambapp},
	{"info",	&cli_info},
	{"irq",		&cli_irq},
	{"mmu",		&cli_mmu},
	{"timer",	&cli_timer},
	{"grcg",	&cli_grcg},

	{"mcfg1",	&cli_mcfg1},
	{"mcfg2",	&cli_mcfg2},
	{"mcfg3",	&cli_mcfg3},

	{"mem",		&cli_mem},
	{"memh",	&cli_memh},
	{"memb",	&cli_memb},

	{"wmem",	&cli_wmem},
	{"wmemh",	&cli_wmemh},
	{"icache",	&cli_icache},
	{"dcache",	&cli_dcache},
	{"l2cache",	&cli_l2cache},
	{"shell",	&cli_shell},
	{"nolog",	&cli_nolog},
	{"usrsh",	&cli_usrsh},
	{"sdcfg1",	&cli_sdcfg1},

	{"wmemb",	&cli_wmemb},
	{"wmems",	&cli_wmems},

	{"bdump",	&cli_bdump},
	{"bload",	&cli_bload},
	{"dump",	&cli_dump},

	{"inst",	&cli_inst},
	{"ahb",		&cli_ahb},
	{"hist",	&cli_hist},
	{"tmode",	&cli_tmode},
	{"leon",	&cli_leon},
	{"cctrl",	&cli_cctrl},
	{"iccfg",	&cli_iccfg},
	{"dccfg",	&cli_dccfg},
	{"reg",		&cli_reg},
	{"float",	&cli_float},
	{"cpu",		&cli_cpu},

	{"symbols",	&cli_symbols},

	{"spwrtr",	&cli_spwrtr},

	{"phyaddr",	&cli_phyaddr},
	{"edcl",	&cli_edcl},
	{"mdio",	&cli_mdio},
	{"wmdio",	&cli_wmdio},

	{"at",		&cli_at},
	{"bt",		&cli_bt},
	{"perf",	&cli_perf},

	{"scrub",	&cli_scrub},
	{"iommu",	&cli_iommu},

	{"wash",	&cli_washc},

	{"load",	&cli_load},
	{"verify",	&cli_verify},
	{"run",		&cli_run},
	{"stack",	&cli_stack},
	{"ep",		&cli_ep},

	{"batch",	&cli_batch},
	{"cont",	&cli_cont},
	{"step",	&cli_step},
	{"attach",	&cli_attach},
	{"detach",	&cli_detach},
	{"go",		&cli_go},
	{"va",		&cli_va},
	{"walk",	&cli_walk},
	{"vmem",	&cli_vmem},
	{"vmemb",	&cli_vmemb},
	{"vmemh",	&cli_vmemh},
	{"vwmem",	&cli_vwmem},
	{"vwmemb",	&cli_vwmemb},
	{"vwmemh",	&cli_vwmemh},
	{"vwmems",	&cli_vwmems},
	{"disassemble",	&cli_disassemble},
	{"forward",	&cli_forward},
	{"echo",	&cli_echo},
	{"gdb",		&cli_gdb},
#ifdef UVIEMON_LUA
	{"import",	&cli_import},
	{"lua",		&cli_lua},
#endif
};


static bool next_token(const char **s, const char **token, size_t *length)
{
	char quote;

	const char *p;


	p = (*s);

	while ((*p) == ' ' || (*p) == '\t')
		p++;

	if ((*p) == '\0')
		return false;

	(*token) = p;

	/* a token that opens with a quote runs to its matching quote and
	 * may hold spaces; the quotes are removed in place so the caller
	 * sees the bare value
	 */
	if ((*p) == '"' || (*p) == '\'') {
		quote = (*p);
		(*((char *)p)) = ' ';
		(*token) = (*token) + 1;
		p++;

		while ((*p) != '\0' && (*p) != quote)
			p++;

		if ((*p) == quote)
			(*((char *)p)) = '\0';

		(*s) = p;
		(*length) = (size_t)(p - (*token));

		return true;
	}

	p += strcspn(p, " \t");

	(*s) = p;
	(*length) = (size_t)(p - (*token));

	return true;
}


/* find the first occurrence of ch that is outside a single or double
 * quoted run; the console keeps a quoted path together, so a separator
 * or comment character inside the quotes is literal. line is the line
 * to scan, ch the character to look for; returns the position of the
 * character, or NULL when it is not found
 */

static char *find_unquoted(char *line, char ch)
{
	char quote;

	char *p;


	quote = '\0';

	for (p = line; (*p) != '\0'; p++) {
		if (quote != '\0') {
			if ((*p) == quote)
				quote = '\0';

			continue;
		}

		if ((*p) == '"' || (*p) == '\'') {
			quote = (*p);
			continue;
		}

		if ((*p) == ch)
			return p;
	}

	return NULL;
}


/* cut a command line at a '#' that starts a word: like a shell, the rest
 * of the line is a comment, while a '#' inside a word is part of it; a
 * '#' inside a quoted run is literal; line is truncated in place
 */

static void strip_comment(char *line)
{
	char *p;


	for (p = line; (p = find_unquoted(p, '#')) != NULL; p++) {
		if (p != line && p[-1] != ' ' && p[-1] != '\t')
			continue;

		(*p) = '\0';

		return;
	}
}


static bool is_exit_token(const char *token)
{
	int result;


	result = strncmp(token, "exit", 4);
	if (result)
		result = strncmp(token, "quit", 4);

	return !result;
}


static int parse_command(char *input, bool *unknown)
{
	int param_count;

	size_t i;
	size_t len;

	bool found;
	bool command_found;

	const char *p;
	const char *token;

	char params[MAX_PARAMETERS][MAX_PARAM_LENGTH];
	char command[MAX_PARAM_LENGTH];


	p = input;
	param_count = 0;
	command_found = false;

	found = next_token(&p, &token, &len);
	/* an empty line and a line that is all comment hold no command */
	if (!found)
		return 0;

	if (len >= sizeof(command) - 1)
		len = sizeof(command) - 1;

	memcpy(command, token, len);
	command[len] = '\0';

	if (strcmp(command, "exit") == 0 || strcmp(command, "quit") == 0)
		return -1;

	while (param_count < MAX_PARAMETERS) {
		if (!next_token(&p, &token, &len))
			break;

		if (len >= MAX_PARAM_LENGTH - 1)
			len = MAX_PARAM_LENGTH - 1;

		memcpy(params[param_count], token, len);

		params[param_count][len] = '\0';
		param_count++;
	}

	/* if the number of commands ever becomes so large that a simple
	 * naive search won't be enough. This part has to be rewritten.
	 */
	for (i = 0; i < (sizeof(commands) / sizeof(commands[0])); i++) {
		if (strcmp(command, commands[i].command_name) == 0) {
			commands[i].function(command, param_count, params);
			command_found = true;
		}
	}

#ifdef UVIEMON_LUA
	if (!command_found && lua_script_command_run(command, param_count, params))
		command_found = true;
#endif

	if (!command_found) {
		if (unknown != NULL)
			(*unknown) = true;

		printf("Command '%s' not recognized. Type 'help' to get a list of commands.\n", command);
	}

	return 0;
}


static bool run_shell_line(char *line)
{
	char *p;


	p = line;

	while ((*p) == ' ' || (*p) == '\t')
		p++;

	if (strncmp(p, "shell", 5) != 0)
		return false;

	if (p[5] != '\0' && p[5] != ' ' && p[5] != '\t')
		return false;

	cli_shell_line(p + 5);

	return true;
}


/* run the commands of one line: a line may hold several commands, the
 * ones a batch file was written with as well as the ones pasted into the
 * console, separated by a semicolon. A '#' that starts a word comments
 * the rest of the line, and an empty line runs nothing. A separator or
 * comment character inside a quoted run is literal. line is split in
 * place and unknown is set when a command was not recognised; returns -1
 * when a command asked the console to exit, 0 otherwise
 */

static int run_command_line(char *line, bool *unknown)
{
	char *rest;


	if (run_shell_line(line))
		return 0;

	while (1) {
		rest = find_unquoted(line, ';');
		if (rest != NULL)
			(*rest++) = '\0';

		strip_comment(line);

		if (parse_command(line, unknown) == -1)
			return -1;

		if (rest == NULL)
			return 0;

		line = rest;
	}
}


/* run the commands of a command string: a block pasted into the console
 * holds one command per line, a line may hold several commands separated
 * by a semicolon, and a '#' that starts a word comments the rest of its
 * line. The string is split in place. input is the command string and
 * unknown is set when a command was not recognised; returns -1 when a
 * command asked the console to exit, 0 otherwise
 */

static int parse_command_string(char *input, bool *unknown)
{
	char *line;
	char *rest;


	line = input;

	while (1) {
		if (timelock_expired())
			return -1;

		rest = strchr(line, '\n');
		if (rest != NULL)
			(*rest++) = '\0';

		if (run_command_line(line, unknown) == -1)
			return -1;

		if (rest == NULL)
			return 0;

		line = rest;
	}
}


bool cli_command_exists(const char *name)
{
	size_t i;


	if (strcmp(name, "exit") == 0 || strcmp(name, "quit") == 0)
		return true;

	for (i = 0; i < (sizeof(commands) / sizeof(commands[0])); i++) {
		if (strcmp(name, commands[i].command_name) == 0)
			return true;
	}

	return false;
}


void uvie_set_command_echo(bool echo)
{
	echo_commands = echo;
}


/**
 * @brief set the string printed in front of every echoed command line
 *
 * The prefix is the one the batch command takes with -prefix.
 *
 * @param prefix: the prefix, an empty string clears it
 */

void uvie_set_command_echo_prefix(const char *prefix)
{
	if (prefix != NULL)
		snprintf(echo_prefix, sizeof(echo_prefix), "%s", prefix);
	else
		snprintf(echo_prefix, sizeof(echo_prefix), "%s", "");
}


/**
 * @brief record whether the console itself reads standard input
 *
 * The lua stdin form is refused while it does.
 *
 * @param owned: set when the interactive loop owns the stream
 */

void uvie_set_standard_input_owned(bool owned)
{
	standard_input_owned = owned;
}


/**
 * @brief report whether a script may read standard input
 *
 * True while the console runs a batch file or an execute string instead
 * of its own input loop.
 *
 * @return true when standard input is not the console's stream
 */

bool uvie_standard_input_available(void)
{
	return !standard_input_owned;
}


int uvie_run_command_stream(FILE *file)
{
	int line_ret;
	int read_length;

	char buffer[512];


	do {
		if (timelock_expired())
			return -1;

		line_ret = uvie_readline(file, buffer, sizeof(buffer), &read_length);

		if (read_length > 0) {
			if (echo_commands)
				printf("  %s%s\n", echo_prefix, buffer);

			if (parse_input(buffer) == -1)
				return -1;
		}
	} while (line_ret);

	return 0;
}


int uvie_run_input(const char *input, bool *unknown)
{
	int result;

	size_t len;

	char *copy;


	if (unknown != NULL)
		(*unknown) = false;

	/* the separators are replaced where they stand, so the string is
	 * run on a copy of its own
	 */
	len = strlen(input);

	copy = malloc(len + 1);
	if (copy == NULL) {
		fprintf(stderr, "Out of memory, the command was not run.\n");

		return 0;
	}

	memcpy(copy, input, len + 1);

	result = parse_command_string(copy, unknown);

	free(copy);

	return result;
}


int parse_input(const char *input)
{
	return uvie_run_input(input, NULL);
}


/**
 * @brief scan a command string for an exit or quit command
 *
 * The console recognises both before it consults the verb table; the
 * scan is used by the Lua command bridge, which must not end the console
 * from a script.
 *
 * @param input: the command string
 *
 * @return true when the string holds an exit or quit command
 */

bool uvie_input_requests_exit(const char *input)
{
	size_t len;
	size_t token_length;

	bool found;
	bool result;

	char *copy;
	char *line;
	char *rest;
	char *segment;
	char *separator;

	const char *p;
	const char *token;


	len = strlen(input);

	copy = malloc(len + 1);
	if (copy == NULL)
		return false;

	memcpy(copy, input, len + 1);

	line = copy;
	result = false;

	while (1) {
		rest = strchr(line, '\n');
		if (rest != NULL)
			(*rest++) = '\0';

		segment = line;

		while (1) {
			separator = find_unquoted(segment, ';');
			if (separator != NULL)
				(*separator++) = '\0';

			strip_comment(segment);

			p = segment;
			found = next_token(&p, &token, &token_length);
			if (found && token_length == 4 && is_exit_token(token)) {
				result = true;
				break;
			}

			if (separator == NULL)
				break;

			segment = separator;
		}

		if (result || rest == NULL)
			break;

		line = rest;
	}

	free(copy);

	return result;
}


uint32_t parse_parameter(char *param)
{
	int base;

	long result;

	char *end_ptr;


	end_ptr = NULL;
	base = 10;
	errno = 0;

	if (param[0] == '0' && param[1] == 'x') {
		base = 16;
		param = param + 2;
	}

	result = strtol(param, &end_ptr, base);
	if (errno != 0 || end_ptr == param || (*end_ptr) != '\0' || result < 0 ||
	    result > UINT32_MAX) {
		errno = EINVAL;

		return 0;
	}

	return (uint32_t)result;
}


/**
 * @brief parse one integer
 *
 * Accepts the decimal, 0x, 0b, 0o and leading zero octal bases; a
 * leading sign and surrounding whitespace are accepted.
 *
 * @return 0 on success, -1 on a malformed integer, -2 on overflow
 */

int parse_integer(const char *text, uint64_t *value)
{
	uint32_t d;
	uint32_t base;

	uint64_t v;

	bool any;
	bool negative;

	const char *p;


	p = text;
	negative = false;
	base = 10;

	while (isspace((uint8_t)(*p)))
		p++;

	if ((*p) == '+' || (*p) == '-') {
		negative = (*p) == '-';
		p++;
	}

	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
		base = 2;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
		base = 8;
		p += 2;
	} else if (p[0] == '0' && p[1]) {
		base = 8;
	}

	v = 0;
	any = false;

	while ((*p) && !isspace((uint8_t)(*p))) {
		if ((*p) >= '0' && (*p) <= '9')
			d = (uint32_t)((*p) - '0');
		else if ((*p) >= 'a' && (*p) <= 'f')
			d = (uint32_t)((*p) - 'a') + 10;
		else if ((*p) >= 'A' && (*p) <= 'F')
			d = (uint32_t)((*p) - 'A') + 10;
		else
			return -1;

		if (d >= base)
			return -1;

		if (v > (UINT64_MAX - d) / base)
			return -2;

		v = v * base + d;
		any = true;
		p++;
	}

	while (isspace((uint8_t)(*p)))
		p++;

	if ((*p) || !any)
		return -1;

	if (negative)
		v = (uint64_t)0 - v;

	(*value) = v;

	return 0;
}


/**
 * @brief parse one integer and wrap it to the 32-bit signed range
 *
 * The range is the one used by the selector indexes; a value is rejected
 * only when neither it nor its two's complement fits in 32 bits.
 *
 * @return 0 on success, -1 on a malformed integer, -2 on overflow, -3
 * when the value does not fit in 32 bits either way
 */

int parse_integer32(const char *text, int32_t *index)
{
	int result;

	uint64_t value;


	result = parse_integer(text, &value);
	if (result < 0)
		return result;

	if (value > 0xffffffffULL && (uint64_t)(0 - value) > 0xffffffffULL)
		return -3;

	(*index) = (int32_t)(uint32_t)value;

	return 0;
}


/**
 * @brief parse an address parameter
 *
 * A 32-bit integer or the name of a symbol in the loaded symbol table.
 *
 * @return 0 on success, -1 after the printed error
 */

int parse_address(const char *text, uint32_t *address)
{
	uint64_t value;


	if (parse_integer(text, &value) == 0 && value <= UINT32_MAX) {
		(*address) = (uint32_t)value;

		return 0;
	}

	if (symbols_resolve(text, address))
		return 0;

	printf("  Expected integer or symbol but got \"%s\"\n", text);

	return -1;
}


/**
 * @brief recognize a cpu selector of the form cpu<N>
 *
 * Returns its index; the index is not range-checked, the caller compares
 * it against the number of CPUs of the connected target.
 *
 * @return true when the parameter is a cpu selector
 */

bool parse_cpu_selector(const char *param, uint32_t *cpu)
{
	long index;

	char *end_ptr;


	end_ptr = NULL;

	if (strncmp(param, "cpu", 3) != 0)
		return false;

	errno = 0;

	index = strtol(param + 3, &end_ptr, 10);
	if (errno != 0 || end_ptr == param + 3 || (*end_ptr) != '\0' || index < 0)
		return false;

	if (cpu != NULL)
		(*cpu) = (uint32_t)index;

	return true;
}


/**
 * @brief recognize a boolean parameter
 *
 * Written as enable/disable, on/off, true/false, yes/no or as a number;
 * the number is true when it is non-zero.
 *
 * @return 0 when the parameter was a boolean, -1 when it was not
 */

int parse_boolean(const char *param, bool *result)
{
	long number;

	char *end_ptr;


	end_ptr = NULL;

	if (strcmp(param, "enable") == 0) {
		(*result) = true;

		return 0;
	}

	if (strcmp(param, "disable") == 0) {
		(*result) = false;

		return 0;
	}

	if (!strcasecmp(param, "on") || !strcasecmp(param, "true") || !strcasecmp(param, "yes")) {
		(*result) = true;

		return 0;
	}

	if (!strcasecmp(param, "off") || !strcasecmp(param, "false") || !strcasecmp(param, "no")) {
		(*result) = false;

		return 0;
	}

	errno = 0;

	number = strtol(param, &end_ptr, 0);

	if (errno != 0 || end_ptr == param || (*end_ptr) != '\0')
		return -1;

	(*result) = number != 0;

	return 0;
}
