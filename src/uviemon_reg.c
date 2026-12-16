/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

#include <stdio.h>
#include <string.h>

#include <disasm.h>
#include <target.h>
#include <uviemon_reg.h>


static int parse_register_number(const char * const reg, uint32_t * const reg_num, uint32_t highest_register);

static int parse_special_register(const char *reg, struct register_desc *desc);
static int parse_asr_register(const char *reg, struct register_desc *desc);
static int parse_window_register(char reg, const char *param, struct register_desc *desc);
static int parse_window_family(const char *reg, struct register_desc *desc);
static int parse_alias_register(const char *reg, struct register_desc *desc);
static int parse_numbered_reg(char reg, const char *param, uint32_t highest_register,
			      enum register_type type, struct register_desc *desc);

/* special purpose registers */

static uint32_t get_reg_psr(struct register_desc desc);
static void set_reg_psr(struct register_desc desc, uint32_t value);

static uint32_t get_reg_tbr(struct register_desc desc);
static void set_reg_tbr(struct register_desc desc, uint32_t value);

static uint32_t get_reg_wim(struct register_desc desc);
static void set_reg_wim(struct register_desc desc, uint32_t value);

static uint32_t get_reg_y(struct register_desc desc);
static void set_reg_y(struct register_desc desc, uint32_t value);

static uint32_t get_reg_pc(struct register_desc desc);
static void set_reg_pc(struct register_desc desc, uint32_t value);

static uint32_t get_reg_npc(struct register_desc desc);
static void set_reg_npc(struct register_desc desc, uint32_t value);

static uint32_t get_reg_fsr(struct register_desc desc);
static void set_reg_fsr(struct register_desc desc, uint32_t value);

static uint32_t get_reg_sp(struct register_desc desc);
static void set_reg_sp(struct register_desc desc, uint32_t value);

static uint32_t get_reg_fp(struct register_desc desc);
static void set_reg_fp(struct register_desc desc, uint32_t value);

static uint32_t get_reg_asr(struct register_desc desc);
static void set_reg_asr(struct register_desc desc, uint32_t value);

/* window registers */

static uint32_t get_reg_global(struct register_desc desc);
static void set_reg_global(struct register_desc desc, uint32_t value);

static uint32_t get_reg_input(struct register_desc desc);
static void set_reg_input(struct register_desc desc, uint32_t value);

static uint32_t get_reg_output(struct register_desc desc);
static void set_reg_output(struct register_desc desc, uint32_t value);

static uint32_t get_reg_local(struct register_desc desc);
static void set_reg_local(struct register_desc desc, uint32_t value);

/* floating point registers */

static union float_value get_reg_float(struct register_desc desc);
static void set_reg_float(struct register_desc desc, union float_value value);

static union double_value get_reg_double(struct register_desc desc);
static void set_reg_double(struct register_desc desc, union double_value value);


static const struct register_func_standard function_handler[] = {
	{"inv", NONE,         NULL,            NULL},
	{"psr", STANDARD_REG, &get_reg_psr,    &set_reg_psr},
	{"tbr", STANDARD_REG, &get_reg_tbr,    &set_reg_tbr},
	{"wim", STANDARD_REG, &get_reg_wim,    &set_reg_wim},
	{"y",   STANDARD_REG, &get_reg_y,      &set_reg_y},
	{"pc",  STANDARD_REG, &get_reg_pc,     &set_reg_pc},
	{"npc", STANDARD_REG, &get_reg_npc,    &set_reg_npc},
	{"fsr", STANDARD_REG, &get_reg_fsr,    &set_reg_fsr},
	{"sp",  STANDARD_REG, &get_reg_sp,     &set_reg_sp},
	{"fp",  STANDARD_REG, &get_reg_fp,     &set_reg_fp},
	{"asr", STANDARD_REG, &get_reg_asr,    &set_reg_asr},
	{"g",   STANDARD_REG, &get_reg_global, &set_reg_global},
	{"i",   STANDARD_REG, &get_reg_input,  &set_reg_input},
	{"o",   STANDARD_REG, &get_reg_output, &set_reg_output},
	{"l",   STANDARD_REG, &get_reg_local,  &set_reg_local}
};

static struct register_func_float function_handler_float = {
	"f", FLOAT_REG, &get_reg_float, &set_reg_float
};
static struct register_func_double function_handler_double = {
	"d", DOUBLE_REG, &get_reg_double, &set_reg_double
};


static void register_print_window_table(uint32_t cpu, uint32_t cwp)
{
	size_t i;

	uint32_t ins[8], locals[8], outs[8], globals[8];


	dsu_get_input_reg_window(cpu, cwp, ins);
	dsu_get_local_reg_window(cpu, cwp, locals);
	dsu_get_output_reg_window(cpu, cwp, outs);
	dsu_get_global_reg(cpu, globals);
	globals[0] = 0;

	printf("         INS        LOCALS     OUTS       GLOBALS\n");

	for (i = 0; i < 8; i++) {
		printf("     %zu:  %08x   %08x   %08x   %08x\n", i,
		       ins[i], locals[i], outs[i], globals[i]);
	}
}


static int parse_register_number(const char * const reg, uint32_t * const reg_num, uint32_t highest_register)
{
	size_t i;


	(*reg_num) = 0;

	for (i = 0; reg[i] != '\0'; i++) {
		if (reg[i] < '0' || reg[i] > '9')
			return -1;

		if ((*reg_num) <= highest_register)
			(*reg_num) = ((*reg_num) * 10) + (reg[i] - '0');
	}

	if ((*reg_num) > highest_register)
		return -1;

	return 0;
}


static int parse_special_register(const char *reg, struct register_desc *desc)
{
	size_t i;

	static const char * const names[] = {
		"psr", "tbr", "wim", "y", "pc", "npc", "fsr", "sp", "fp"
	};


	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(reg, names[i]) == 0) {
			strcpy(desc->name, names[i]);
			return 0;
		}
	}

	return -1;
}


static int parse_asr_register(const char *reg, struct register_desc *desc)
{
	uint32_t reg_num;


	if (strncmp(reg, "asr", 3) != 0)
		return -1;

	if (parse_register_number(reg + 3, &reg_num, 31) == -1)
		return -1;

	if (reg_num < 16)
		return -1;

	desc->reg_num = reg_num;
	strcpy(desc->name, "asr");

	return 0;
}


static int parse_window_register(char reg, const char *param, struct register_desc *desc)
{
	if (parse_register_number(param + 1, &desc->reg_num, 7) == -1)
		return -1;

	desc->name[0] = reg;
	desc->name[1] = '\0';

	return 0;
}


static int parse_window_family(const char *reg, struct register_desc *desc)
{
	char name;

	uint32_t window;
	uint32_t reg_num;

	size_t i;


	i = 1;
	window = 0;

	while (reg[i] >= '0' && reg[i] <= '9') {
		if (window < NWINDOWS)
			window = (window * 10) + (uint32_t)(reg[i] - '0');

		i++;
	}

	if (i == 1)
		return -1;

	if (reg[i] == '\0') {
		if (reg[0] != 'w' || window >= NWINDOWS)
			return -1;

		desc->window = window;
		strcpy(desc->name, "w");

		return 0;
	}

	name = reg[i];
	if (name >= 'A' && name <= 'Z')
		name = (char)(name - 'A' + 'a');

	if (name != 'g' && name != 'i' && name != 'l' && name != 'o')
		return -1;

	i++;

	if (reg[i] == '\0')
		return -1;

	if (parse_register_number(reg + i, &reg_num, 7) == -1)
		return -1;

	if (window >= NWINDOWS)
		return -1;

	desc->window  = window;
	desc->reg_num = reg_num;
	desc->name[0] = name;
	desc->name[1] = '\0';

	return 0;
}


static int parse_alias_register(const char *reg, struct register_desc *desc)
{
	char name;

	uint32_t reg_num;


	if (parse_register_number(reg + 1, &reg_num, 31) == -1)
		return -1;

	if (reg_num < 8)
		name = 'g';
	else if (reg_num < 16)
		name = 'o';
	else if (reg_num < 24)
		name = 'l';
	else
		name = 'i';

	desc->reg_num = reg_num & 7;
	desc->name[0] = name;
	desc->name[1] = '\0';
	desc->type    = STANDARD_REG;

	return 0;
}


static int parse_numbered_reg(char reg, const char *param, uint32_t highest_register,
			      enum register_type type, struct register_desc *desc)
{
	if (parse_register_number(param + 1, &desc->reg_num, highest_register) == -1)
		return -1;

	desc->type    = type;
	desc->name[0] = reg;
	desc->name[1] = '\0';

	return 0;
}


/* special purpose registers */

static uint32_t get_reg_psr(struct register_desc desc)
{
	return dsu_get_reg_psr(desc.cpu);
}


static void set_reg_psr(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_psr(desc.cpu, value);
}


static uint32_t get_reg_tbr(struct register_desc desc)
{
	return dsu_get_reg_tbr(desc.cpu);
}


static void set_reg_tbr(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_tbr(desc.cpu, value);
}


static uint32_t get_reg_wim(struct register_desc desc)
{
	return dsu_get_reg_wim(desc.cpu);
}


static void set_reg_wim(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_wim(desc.cpu, value);
}


static uint32_t get_reg_y(struct register_desc desc)
{
	return dsu_get_reg_y(desc.cpu);
}


static void set_reg_y(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_y(desc.cpu, value);
}


static uint32_t get_reg_pc(struct register_desc desc)
{
	return dsu_get_reg_pc(desc.cpu);
}


static void set_reg_pc(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_pc(desc.cpu, value);
}


static uint32_t get_reg_npc(struct register_desc desc)
{
	return dsu_get_reg_npc(desc.cpu);
}


static void set_reg_npc(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_npc(desc.cpu, value);
}


static uint32_t get_reg_fsr(struct register_desc desc)
{
	return dsu_get_reg_fsr(desc.cpu);
}


static void set_reg_fsr(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_fsr(desc.cpu, value);
}


static uint32_t get_reg_sp(struct register_desc desc)
{
	return dsu_get_reg_sp(desc.cpu, desc.window);
}


static void set_reg_sp(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_sp(desc.cpu, desc.window, value);
}


static uint32_t get_reg_fp(struct register_desc desc)
{
	return dsu_get_reg_fp(desc.cpu, desc.window);
}


static void set_reg_fp(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_fp(desc.cpu, desc.window, value);
}


static uint32_t get_reg_asr(struct register_desc desc)
{
	return dsu_get_reg_asr(desc.cpu, desc.reg_num);
}


static void set_reg_asr(struct register_desc desc, uint32_t value)
{
	dsu_set_reg_asr(desc.cpu, desc.reg_num, value);
}


/* window register */

static uint32_t get_reg_global(struct register_desc desc)
{
	if (desc.reg_num == 0)
		return 0;

	return dsu_get_global_reg_single(desc.cpu, desc.reg_num);
}


static void set_reg_global(struct register_desc desc, uint32_t value)
{
	dsu_set_global_reg(desc.cpu, desc.reg_num, value);
}


static uint32_t get_reg_input(struct register_desc desc)
{
	return dsu_get_input_reg_single(desc.cpu, desc.window, desc.reg_num);
}


static void set_reg_input(struct register_desc desc, uint32_t value)
{
	dsu_set_input_reg(desc.cpu, desc.window, desc.reg_num, value);
}


static uint32_t get_reg_output(struct register_desc desc)
{
	return dsu_get_output_reg_single(desc.cpu, desc.window, desc.reg_num);
}


static void set_reg_output(struct register_desc desc, uint32_t value)
{
	dsu_set_output_reg(desc.cpu, desc.window, desc.reg_num, value);
}


static uint32_t get_reg_local(struct register_desc desc)
{
	return dsu_get_local_reg_single(desc.cpu, desc.window, desc.reg_num);
}


static void set_reg_local(struct register_desc desc, uint32_t value)
{
	dsu_set_local_reg(desc.cpu, desc.window, desc.reg_num, value);
}


/* floating point register */

static union float_value get_reg_float(struct register_desc desc)
{
	return dsu_get_float_reg(desc.cpu, desc.reg_num);
}


static void set_reg_float(struct register_desc desc, union float_value value)
{
	dsu_set_float_reg(desc.cpu, desc.reg_num, value);
}


static union double_value get_reg_double(struct register_desc desc)
{
	return dsu_get_double_reg(desc.cpu, desc.reg_num);
}


static void set_reg_double(struct register_desc desc, union double_value value)
{
	dsu_set_double_reg(desc.cpu, desc.reg_num, value);
}


struct register_desc parse_register(const char * const reg, uint32_t cpu)
{
	char lead;

	uint32_t param_length;

	struct register_desc desc;


	param_length = strlen(reg);

	/* start name is invalid in case parsing doesn't work */
	strcpy(desc.name, "inv");
	desc.type    = STANDARD_REG;
	desc.cpu     = cpu;
	desc.reg_num = 0;
	desc.window  = dsu_get_reg_psr(cpu) & 0x1F;

	/* special purpose registers */
	if (parse_special_register(reg, &desc) == 0)
		return desc;

	if (parse_asr_register(reg, &desc) == 0)
		return desc;

	/* length must be at least two from here on out */
	if (param_length < 2)
		return desc;

	lead = reg[0];
	if (lead >= 'A' && lead <= 'Z')
		lead = (char)(lead - 'A' + 'a');

	/* window registers */
	switch (lead) {
	case 'g':
		if (parse_window_register(lead, reg, &desc) == -1)
			return desc;

		break;

	case 'i':
		if (parse_window_register(lead, reg, &desc) == -1)
			return desc;

		break;

	case 'l':
		if (parse_window_register(lead, reg, &desc) == -1)
			return desc;

		break;

	case 'o':
		if (parse_window_register(lead, reg, &desc) == -1)
			return desc;

		break;

	case 'f':
		if (parse_numbered_reg(lead, reg, 31, FLOAT_REG, &desc) == -1)
			return desc;

		break;

	case 'd':
		if (parse_numbered_reg(lead, reg, 15, DOUBLE_REG, &desc) == -1)
			return desc;

		break;

	case 'r':
		if (parse_alias_register(reg, &desc) == -1)
			return desc;

		break;

	case 'w':
		if (parse_window_family(reg, &desc) == -1)
			return desc;

		break;
	}

	return desc;
}


struct register_func *get_register_functions(const struct register_desc desc)
{
	size_t i;


	switch (desc.type) {
	case STANDARD_REG:
		for (i = 1; i < (sizeof(function_handler) / sizeof(function_handler[0])); i++) {
			if (strcmp(desc.name, function_handler[i].name) == 0)
				return (struct register_func *)&function_handler[i];
		}

		return (struct register_func *)&function_handler[0];

		break;

	case FLOAT_REG:
		return (struct register_func *)&function_handler_float;
		break;

	case DOUBLE_REG:
		return (struct register_func *)&function_handler_double;
		break;

	case NONE:
		return (struct register_func *)&function_handler[0];
		break;
	}

	/* should never reach here, but removes warning */
	return (struct register_func *)&function_handler[0];
}


void register_print_summary(uint32_t cpu, uint32_t cwp)
{
	uint32_t pc;
	uint32_t npc;

	char text[DISASM_STRING_MAX];


	register_print_window_table(cpu, cwp);
	printf("\n");

	printf("   psr: %08x   wim: %08x   tbr: %08x   y: %08x\n", dsu_get_reg_psr(cpu),
	       dsu_get_reg_wim(cpu), dsu_get_reg_tbr(cpu), dsu_get_reg_y(cpu));
	printf("\n");

	pc = dsu_get_reg_pc(cpu);
	disasm_string(ioread32(pc), pc, text, sizeof(text));
	printf("   pc:   %08x  %-28s\n", pc, text);

	npc = dsu_get_reg_npc(cpu);
	disasm_string(ioread32(npc), npc, text, sizeof(text));
	printf("   npc:  %08x  %-28s\n", npc, text);
	printf("\n");
}


void register_print_window(uint32_t cpu, uint32_t cwp)
{
	printf("\n");
	register_print_window_table(cpu, cwp);
}
