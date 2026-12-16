/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/info.c
 *
 * @brief info command family
 */

#include <string.h>

#include <cli.h>
#include <info_drivers.h>
#include <info_mkprom2.h>
#include <info_reg.h>
#include <info_sys.h>


struct info_reg_args {
	const char *selectors[MAX_PARAMETERS];
	uint64_t values[MAX_PARAMETERS];
	uint32_t count;
	bool all_devices;
	bool first_required;
	bool constant;
	bool all;
	bool verbose;
	bool list;
};


static bool info_reg_digit(char c, uint32_t base, uint32_t *digit)
{
	uint32_t d;


	if (c >= '0' && c <= '9')
		d = (uint32_t)(c - '0');
	else if (c >= 'a' && c <= 'f')
		d = (uint32_t)(c - 'a') + 10;
	else if (c >= 'A' && c <= 'F')
		d = (uint32_t)(c - 'A') + 10;
	else
		return false;

	if (d >= base)
		return false;

	(*digit) = d;

	return true;
}


static bool info_reg_integer(const char *text, bool binary, uint64_t *value)
{
	uint32_t d;
	uint32_t base;

	uint64_t v;
	uint64_t limit;

	bool any;
	bool negative;

	const char *p;


	p = text;
	negative = false;
	base = 10;

	if ((*p) == '+' || (*p) == '-') {
		negative = (*p) == '-';
		p++;
	}

	if (binary && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (binary && p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
		base = 2;
		p += 2;
	} else if (binary && p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
		base = 8;
		p += 2;
	} else if (p[0] == '0' && p[1]) {
		base = 8;
	}

	if (negative)
		limit = ((uint64_t)1 << 63);
	else
		limit = UINT64_MAX;

	v = 0;
	any = false;

	while ((*p)) {
		if (!info_reg_digit((*p), base, &d))
			return false;

		if (v > (limit - d) / base)
			return false;

		v = v * base + d;
		any = true;
		p++;
	}

	if (!any)
		return false;

	if (negative)
		v = (uint64_t)0 - v;

	(*value) = v;

	return true;
}


static bool info_reg_option(const char *param, struct info_reg_args *args)
{
	if (!strcmp(param, "-all")) {
		args->all = true;
		return true;
	}

	if (!strcmp(param, "-l")) {
		args->list = true;
		return true;
	}

	if (!strcmp(param, "-v")) {
		args->verbose = true;
		return true;
	}

	if (!strcmp(param, "-x")) {
		args->constant = true;
		return true;
	}

	return false;
}


static int info_reg_parse_constant(const char *const *params, uint32_t count, struct info_reg_args *args)
{
	uint32_t i;

	uint64_t value;

	bool expect;
	bool endopts;

	const char *selector;


	selector = NULL;
	endopts = false;
	expect = false;

	for (i = 0; i < count; i++) {
		const char *param;


		param = params[i];

		if (expect) {
			if (info_reg_integer(param, true, &value)) {
				args->selectors[args->count] = selector;
				args->values[args->count]    = value;
				args->count++;
				expect = false;
				continue;
			}

			if (!endopts && param[0] == '-') {
				printf("  wrong # args: should be \"info reg  "
				       "?options? ?device value...?\"\n");

				return -1;
			}

			printf("  Bad argument \"%s\" : Argument is not a "
			       "valid integer\n", selector);

			return -1;
		}

		if (!endopts && param[0] == '-' && !info_reg_integer(param, false, &value)) {
			if (!strcmp(param, "--")) {
				endopts = true;
				continue;
			}

			if (info_reg_option(param, args))
				continue;

			printf("  bad reg option \"%s\": must be --, -all, -l, -v, or -x\n", param);

			return -1;
		}

		selector = param;
		expect = true;
	}

	if (expect) {
		printf("  wrong # args: should be \"info reg  ?options? ?device value...?\"\n");

		return -1;
	}

	return 0;
}


static int info_reg_parse(const char *const *params, uint32_t count, struct info_reg_args *args)
{
	uint32_t i;
	uint32_t position;

	uint64_t value;

	bool first;
	bool endopts;


	args->constant = false;
	for (i = 0; i < count; i++) {
		if (!strcmp(params[i], "--"))
			break;

		if (!strcmp(params[i], "-x"))
			args->constant = true;
	}

	if (args->constant)
		return info_reg_parse_constant(params, count, args);

	endopts = false;
	first = true;
	position = 0;

	for (i = 0; i < count; i++) {
		const char *param;


		param = params[i];
		if (!endopts && !strcmp(param, "--")) {
			endopts = true;
			continue;
		}

		if (!endopts && param[0] == '-' && !info_reg_integer(param, false, &value)) {
			if (info_reg_option(param, args))
				continue;

			printf("  bad reg option \"%s\": must be --, -all, -l, -v, or -x\n", param);

			return -1;
		}

		if (first) {
			args->all_devices    = false;
			args->first_required = false;
			first = false;
		}

		position++;

		if (info_reg_integer(param, false, &value))
			continue;

		if (position == 1)
			args->first_required = true;

		args->selectors[args->count++] = param;
	}

	if (!position)
		args->all_devices = true;

	return 0;
}


void cli_info(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t i;
	uint32_t count;

	bool list;
	bool endopts;

	struct info_reg_args reg_args;

	const char *names[MAX_PARAMETERS];
	const char *reg_params[MAX_PARAMETERS];


	count = 0;
	endopts = false;
	list = false;

	if (param_count == 0) {
		printf("  wrong # args: should be \"info subcommand ?argument ...?\"\n");

		return;
	}

	if (strcmp(params[0], "sys") == 0) {
		for (i = 1; i < (uint32_t)param_count; i++) {
			const char *param;


			param = params[i];
			if (!endopts && param[0] == '-') {
				if (!strcmp(param, "--")) {
					endopts = true;
					continue;
				}

				if (!strcmp(param, "-l")) {
					list = true;
					continue;
				}

				if (!param[1]) {
					printf("  ambiguous sys option \"%s\": "
					       "must be -- or -l\n", param);
				} else {
					printf("  bad sys option \"%s\": must "
					       "be -- or -l\n", param);
				}

				return;
			}

			names[count++] = param;
		}

		info_sys(names, count, list);
		return;
	}

	if (strcmp(params[0], "drivers") == 0) {
		info_drivers();
		return;
	}

	if (strcmp(params[0], "mkprom2") == 0) {
		info_mkprom2();
		return;
	}

	if (strcmp(params[0], "reg") == 0) {
		for (i = 1; i < (uint32_t)param_count; i++)
			reg_params[i - 1] = params[i];

		memset(&reg_args, 0, sizeof(reg_args));

		result = info_reg_parse(reg_params, (uint32_t)param_count - 1, &reg_args);
		if (result)
			return;

		if (reg_args.constant) {
			if (reg_args.count) {
				info_reg_x(reg_args.selectors,
					   reg_args.values, reg_args.count,
					   reg_args.all, reg_args.verbose,
					   reg_args.list);
			} else {
				info_reg(NULL, 0, false, reg_args.all,
					 reg_args.verbose, reg_args.list);
			}

			return;
		}

		if (reg_args.all_devices) {
			info_reg(NULL, 0, false, reg_args.all, reg_args.verbose, reg_args.list);
		} else if (reg_args.count) {
			info_reg(reg_args.selectors, reg_args.count,
				 reg_args.first_required, reg_args.all,
				 reg_args.verbose, reg_args.list);
		}

		return;
	}

	printf("Usage: info sys\n");
}
