/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/reg.c
 *
 * @brief reg command
 *
 * The 'reg' verb of the console command line interface: prints or
 * writes the CPU and FPU registers of an active CPU core.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <cli.h>
#include <leon_dsu.h>
#include <target.h>
#include <uviemon_reg.h>


struct register_value {
	uint32_t standard;
	union float_value single;
	union double_value dbl;
};

static void print_register_error_msg(const char * const reg);


static bool reg_parse_cpu(const char *token, long *cpu)
{
	char *end;


	if (strncmp(token, "cpu", 3) != 0)
		return false;

	(*cpu) = strtol(token + 3, &end, 10);

	if (end == token + 3 || (*end) != '\0')
		return false;

	return true;
}


static bool reg_window_index(const char *token, uint32_t *index)
{
	uint32_t value;

	size_t i;


	if (token[0] != 'w' || token[1] == '\0')
		return false;

	value = 0;

	for (i = 1; token[i] != '\0'; i++) {
		if (token[i] < '0' || token[i] > '9')
			return false;

		if (value < 8)
			value = value * 10 + (uint32_t)(token[i] - '0');
	}

	(*index) = value;

	return true;
}


static bool reg_window_token(const char *token)
{
	return token[0] == 'w' && token[1] >= '0' && token[1] <= '9';
}


static bool reg_window_value(const char *value)
{
	char *end;


	strtod(value, &end);

	return (*end) == '\0';
}


static int parse_integer_value(const char *value, uint64_t *result)
{
	uint64_t parsed;

	char *end;

	const char *digits;


	digits = value;
	if ((*digits) == '+' || (*digits) == '-')
		digits++;

	if (digits[0] == '0') {
		if (digits[1] == 'b' || digits[1] == 'B' || digits[1] == 'o' || digits[1] == 'O')
			return -1;
	}

	errno = 0;
	parsed = strtoull(value, &end, 0);

	if (end == value || (*end) != '\0')
		return -1;

	(*result) = parsed;

	return 0;
}


static int parse_float_value(const char *value, int single, float *float_result, double *double_result)
{
	char *end;


	if (single) {
		errno = 0;
		(*float_result) = strtof(value, &end);

		if (end == value)
			return -1;

		if ((*end) != '\0' && !((*end) == 'f' && end[1] == '\0'))
			return -1;
	} else {
		errno = 0;
		(*double_result) = strtod(value, &end);

		if (end == value || (*end) != '\0')
			return -1;
	}

	return 0;
}


static int reg_parse_value(const struct register_desc desc, const char *value, struct register_value *result)
{
	int single;

	uint64_t input_wide;

	size_t length;

	union double_value double_input;

	union float_value float_input;


	if (!parse_integer_value(value, &input_wide)) {
		switch (desc.type) {
		case STANDARD_REG:
			result->standard = (uint32_t)input_wide;

			return 0;

		case FLOAT_REG:
			result->single.u = (uint32_t)input_wide;

			return 0;

		case DOUBLE_REG:
			result->dbl.u = input_wide;

			return 0;

		default:
			return -1;
		}
	}

	if (desc.type == STANDARD_REG)
		return -1;

	length = strlen(value);
	single = desc.type == FLOAT_REG || (length > 0 && value[length - 1] == 'f');

	if (parse_float_value(value, single, &float_input.f, &double_input.d))
		return -1;

	if (desc.type == STANDARD_REG)
		return -1;

	if (desc.type == FLOAT_REG) {
		result->single = float_input;

		return 0;
	}

	if (single)
		double_input.u = ((uint64_t)0xffffffff << 32) | float_input.u;

	result->dbl = double_input;

	return 0;
}


static void reg_apply_value(const struct register_desc desc,
			    const struct register_func *handler,
			    const struct register_value *value)
{
	switch (desc.type) {
	case STANDARD_REG:
		((struct register_func_standard *)handler)->set_value(desc, value->standard);
		break;

	case FLOAT_REG:
		((struct register_func_float *)handler)->set_value(desc, value->single);
		break;

	case DOUBLE_REG:
		((struct register_func_double *)handler)->set_value(desc, value->dbl);
		break;

	default:
		break;
	}
}


static void reg_print_value(const struct register_desc desc,
			    const struct register_func *handler,
			    const char *name)
{
	uint32_t reg_value;

	union double_value reg_value_double;

	union float_value single_value;
	union float_value reg_value_float;


	switch (desc.type) {
	case STANDARD_REG:
		reg_value = ((struct register_func_standard *)handler)->get_value(desc);
		printf("    %7s = %u (0x%08x) \n", name, reg_value, reg_value);
		break;

	case FLOAT_REG:
		reg_value_float = ((struct register_func_float *)handler)->get_value(desc);
		printf("    %7s = %e (0x%08x) \n", name, reg_value_float.f, reg_value_float.u);
		break;

	case DOUBLE_REG:
		reg_value_double = ((struct register_func_double *)handler)->get_value(desc);
		if ((uint32_t)(reg_value_double.u >> 32) == 0xffffffff) {
			single_value.u = (uint32_t)reg_value_double.u;
			printf("    %7s = %e (0x%016lx) \n",
			       name, single_value.f, reg_value_double.u);
		} else {
			printf("    %7s = %e (0x%016lx) \n",
			       name, reg_value_double.d, reg_value_double.u);
		}

		break;

	case NONE:
		print_register_error_msg(name);
		break;
	}
}


static void print_register_error_msg(const char * const reg)
{
	printf("  No such register: %s\n", reg);
}


void cli_reg(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int i;
	int count;
	int reads;

	long cpu_index;

	uint32_t cpu;
	uint32_t cwp;
	uint32_t window;

	bool selected;

	struct register_desc desc;

	struct register_value value;

	struct register_func *func_handler;

	const char *read_names[MAX_PARAMETERS];


	count = param_count;
	cpu_index = target_get_active_cpu();
	reads = 0;

	selected = count > 0 && reg_parse_cpu(params[count - 1], &cpu_index);
	if (selected) {
		count--;

		if (cpu_index < 0 || (uint64_t)cpu_index >= target_get_cpu_count()) {
			printf("  CPU not found!\n");

			return;
		}
	}

	cpu = (uint32_t)cpu_index;

	if (count == 0) {
		cwp = dsu_get_reg_psr(cpu) & 0x1F;
		register_print_summary(cpu, cwp);

		return;
	}

	for (i = 0; i < count; ) {
		if (i == count - 1) {
			read_names[reads++] = params[i];
			break;
		}

		desc = parse_register(params[i], cpu);
		if (strcmp(desc.name, "inv") == 0) {
			if (!reg_window_token(params[i])) {
				print_register_error_msg(params[i]);

				return;
			}

			if (reg_window_index(params[i], &window)) {
				if (!reg_window_value(params[i + 1])) {
					read_names[reads++] = params[i];
					i++;
					continue;
				}
			}

			printf("  Failed to write %s\n", params[i]);

			return;
		}

		if (reg_parse_value(desc, params[i + 1], &value)) {
			read_names[reads++] = params[i];
			i++;
			continue;
		}

		if (strcmp(desc.name, "w") == 0) {
			printf("  Failed to write %s\n", params[i]);

			return;
		}

		func_handler = get_register_functions(desc);
		reg_apply_value(desc, func_handler, &value);
		read_names[reads++] = params[i];

		i += 2;
	}

	for (i = 0; i < reads; i++) {
		desc = parse_register(read_names[i], cpu);
		if (strcmp(desc.name, "inv") == 0) {
			if (reg_window_index(read_names[i], &window)) {
				printf("  Window not available (%s)\n", read_names[i]);

				return;
			}

			if (reg_window_token(read_names[i])) {
				printf("  Failed to read %s\n", read_names[i]);

				return;
			}

			print_register_error_msg(read_names[i]);

			return;
		}

		if (strcmp(desc.name, "w") == 0) {
			register_print_window(cpu, desc.window);
			continue;
		}

		func_handler = get_register_functions(desc);
		reg_print_value(desc, func_handler, read_names[i]);
	}
}
