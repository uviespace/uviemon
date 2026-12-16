/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/cctrl.c
 *
 * @brief cctrl command
 *
 * The 'cctrl' verb of the console command line interface: display or
 * set the cache control register of a CPU and flush its instruction
 * and data caches. The register is accessed through ASI 2 offset 0
 * (GR712RC-UM v2.17 ch. 4.5.6). The cache configuration registers
 * 'iccfg' and 'dccfg' (verbs/iccfg.c, verbs/dccfg.c) share the display
 * and set path of this file, and the 'icache' and 'dcache' verbs
 * (verbs/icache.c, verbs/dcache.c) share its state, flush and way paths.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <ambapp.h>
#include <cli.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <target.h>


#define CACHE_ASI		0x02	/* system register address space */

#define CACHE_CTRL_OFFSET	0x00	/* cache control register */

#define CACHE_CTRL_FI		(1 << 21)	/* flush instruction cache */

#define CACHE_CTRL_FD		(1 << 22)	/* flush data cache */

#define CACHE_STATE_MASK	0x03	/* two state bits per cache */

#define CACHE_STATE_ICACHE	0x00	/* instruction cache state field */

#define CACHE_STATE_DCACHE	0x02	/* data cache state field */

#define CACHE_STATE_ENABLED	0x03	/* 00 disabled, 01 frozen, 11 enabled */

#define CACHE_WAY_WORDS_MAX	(L1_CACHE_LINE_SIZE_MAX / 4)

struct cache_way_layout {
	uint32_t tag_asi;
	uint32_t data_asi;
	uint32_t snoop_asi;
	const char *header;
	uint32_t continuation;
};

static const struct cache_way_layout cache_way_layouts[] = {
	{
		0x0c,
		0x0d,
		0,
		"  CPU WAY LINE ADDRESS  V   INSTRUCTIONS",
		28,
	},
	{
		0x0e,
		0x0f,
		0x1e,
		"  CPU WAY LINE ADDRESS  PHYSICAL V   DATA",
		37,
	},
};

struct cctrl_field {
	uint8_t msb;
	uint8_t lsb;
	const char *name;
	const char *desc;
};

static const struct cctrl_field cctrl_fields[] = {
	{29, 29, "rft", "Register file test select"},
	{28, 28, "ps",  "Parity Select"},
	{27, 24, "tb",  "Test Bits"},
	{23, 23, "ds",  "Data cache snoop enable"},
	{22, 22, "fd",  "Flush data cache"},
	{21, 21, "fi",  "Flush Instruction cache"},
	{20, 19, "ft",  "FT scheme"},
	{17, 17, "st",  "Separate snoop tags"},
	{16, 16, "ib",  "Instruction burst fetch"},
	{15, 15, "ip",  "Instruction cache flush pending"},
	{14, 14, "dp",  "Data cache flush pending"},
	{13, 12, "ite", "Instruction Tag Errors"},
	{11, 10, "ide", "Instruction Data Errors"},
	{9,  8,  "dte", "Data Tag Errors"},
	{7,  6,  "dde", "Data Data Errors"},
	{5,  5,  "df",  "Data Cache Freeze on Interrupt"},
	{4,  4,  "if",  "Inst. Cache Freeze on Interrupt"},
	{3,  2,  "dcs", "Data Cache state"},
	{1,  0,  "ics", "Instruction Cache state"},
};

#define CCTRL_FIELD_COUNT	(sizeof(cctrl_fields) / sizeof(cctrl_fields[0]))


static bool cctrl_cpu_token(const char *text, uint32_t *cpu)
{
	long long index;

	char *end;


	if (strncmp(text, "cpu", 3) != 0)
		return false;

	index = strtoll(text + 3, &end, 10);

	if (end == text + 3 || (*end) != '\0')
		return false;

	if (cpu != NULL)
		(*cpu) = (uint32_t)index;

	return true;
}


static void cctrl_value_error(const char *text, int result)
{
	if (result == -2)
		printf("  integer value too large to represent\n");
	else
		printf("  expected integer but got \"%s\"\n", text);
}


static void cctrl_print_header(uint32_t cpu)
{
	uint32_t e;
	uint32_t i;
	uint32_t n;

	const char *vendor;
	const char *devname;

	char name[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];

	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	snprintf(name, sizeof(name), "cpu%u", cpu);

	vendor  = "UNKNOWN";
	devname = "UNKNOWN";

	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);

	for (i = 0; i < e; i++) {
		if (strcmp(entries[i].name, name) != 0)
			continue;

		vendor  = info_sys_vendor(devs[entries[i].i].vendor);
		devname = info_sys_device_name(devs[entries[i].i].vendor, devs[entries[i].i].device);
		break;
	}

	printf("  %-11s%-20s%s\n", name, vendor, devname);
}


static void cctrl_print_fields(uint32_t value)
{
	uint32_t i;
	uint32_t field;
	uint32_t width;

	char bits[8];


	for (i = 0; i < CCTRL_FIELD_COUNT; i++) {
		const struct cctrl_field *f;


		f = &cctrl_fields[i];

		width = f->msb - f->lsb + 1;
		field = (value >> f->lsb) & ((1U << width) - 1);

		if (f->msb == f->lsb)
			snprintf(bits, sizeof(bits), "%2u", f->msb);
		else
			snprintf(bits, sizeof(bits), "%2u:%u", f->msb, f->lsb);

		printf("      %-7s%-22s0x%-18x%-39s\n", bits, f->name, field, f->desc);
	}
}


static void cctrl_print_block(uint32_t cpu, uint64_t value, bool fields)
{
	cctrl_print_header(cpu);

	printf("                  %-40s0x%08llx\n", "Cache control register", (unsigned long long)value);

	if (fields)
		cctrl_print_fields((uint32_t)value);
}


static void cache_index_error(const char *text, int result)
{
	if (result == -2)
		printf("  integer value too large to represent\n");
	else if (result == -3)
		printf("  integer value too large to represent as non-long integer\n");
	else
		printf("  expected integer but got \"%s\"\n", text);
}


static bool cache_cpu_token(const char *text, uint32_t *cpu)
{
	long long index;

	char *end;


	if (strncmp(text, "cpu", 3) != 0)
		return false;

	errno = 0;

	index = strtoll(text + 3, &end, 10);
	if (errno != 0 || end == text + 3 || (*end) != '\0' || index < 0)
		return false;

	(*cpu) = (uint32_t)index;

	return true;
}


static void cache_get_geometry(enum cache_type type, struct l1_cache_geometry *geometry)
{
	if (type == CACHE_INSTRUCTION)
		dsu_get_icache_geometry(geometry);
	else
		dsu_get_dcache_geometry(geometry);
}


static void cache_print_row(enum cache_type type, uint32_t cpu, uint32_t way, uint32_t line,
			    const struct l1_cache_geometry *geometry)
{
	uint32_t i;
	uint32_t tag;
	uint32_t addr;
	uint32_t snoop;
	uint32_t words;
	uint32_t offset;

	const struct cache_way_layout *layout;

	uint32_t data[CACHE_WAY_WORDS_MAX];


	layout = &cache_way_layouts[type];
	offset = (way * geometry->sets + line) * geometry->line_size;
	words = geometry->line_size / 4;

	dsu_set_asi_reg(cpu, layout->tag_asi);
	tag = dsu_asi_read(cpu, offset);
	addr = tag | line * geometry->line_size;

	if (type == CACHE_DATA) {
		dsu_set_asi_reg(cpu, layout->snoop_asi);
		snoop = dsu_asi_read(cpu, offset);
		snoop |= line * geometry->line_size;

		printf("  %3u %3u %4u %08x %08x 00: ", cpu, way, line, addr, snoop);
	} else {
		printf("  %3u %3u %4u %08x 00: ", cpu, way, line, addr);
	}

	dsu_set_asi_reg(cpu, layout->data_asi);
	ioread32_buffer(DSU_BASE(cpu) + DSU_ASI_ACCESS + offset, data, words);

	for (i = 0; i < words; i++) {
		printf("%08x ", data[i]);

		if ((i & 0x3) == 0x3 && (i + 1) < words)
			printf("\n%*s", layout->continuation, "");
	}

	printf("\n");
}


static void cache_print_way(enum cache_type type, uint32_t cpu, uint32_t way, int32_t line,
			    const struct l1_cache_geometry *geometry)
{
	uint32_t i;


	printf("%s\n", cache_way_layouts[type].header);

	if (line >= 0) {
		cache_print_row(type, cpu, way, (uint32_t)line, geometry);
		return;
	}

	for (i = 0; i < geometry->sets; i++)
		cache_print_row(type, cpu, way, i, geometry);
}


static void cache_read_way(enum cache_type type, uint32_t cpu, int32_t sindex, int32_t lindex)
{
	uint32_t way;
	uint32_t last;
	uint32_t first;

	struct l1_cache_geometry geometry;


	cache_get_geometry(type, &geometry);

	if (sindex >= 0) {
		if ((uint32_t)sindex >= geometry.ways) {
			printf("  Unknown failure!\n");
			return;
		}

		first = (uint32_t)sindex;
		last  = first;
	} else {
		first = 0;
		last  = geometry.ways - 1;
	}

	if (lindex >= 0 && (uint32_t)lindex >= geometry.sets) {
		printf("  Unknown failure!\n");
		return;
	}

	for (way = first; way <= last; way++)
		cache_print_way(type, cpu, way, lindex, &geometry);
}


static void cache_write_word(enum cache_type type, uint32_t cpu,
			     int32_t sindex, int32_t lindex, int32_t windex, uint32_t value)
{
	uint32_t offset;

	struct l1_cache_geometry geometry;


	cache_get_geometry(type, &geometry);

	if (sindex < 0 || (uint32_t)sindex >= geometry.ways)
		return;

	if (lindex < 0 || (uint32_t)lindex >= geometry.sets)
		return;

	if (windex < 0 || (uint32_t)windex >= geometry.line_size / 4)
		return;

	offset = ((uint32_t)sindex * geometry.sets + (uint32_t)lindex) *
		 geometry.line_size + (uint32_t)windex * 4;

	dsu_set_asi_reg(cpu, cache_way_layouts[type].data_asi);
	dsu_asi_write(cpu, offset, value);
}


/**
 * @brief display or set one cache register
 *
 * @param command the command name, also the printed label
 * @param param_count the number of parameters
 * @param params the parameter list, an optional value and CPU number
 * @param offset the ASI 2 offset of the register
 *
 * The register is read back and printed after an optional write.
 */

void cache_register(const char *command, int param_count,
		    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], uint32_t offset)
{
	uint32_t cpu;
	uint32_t value;


	if (param_count > 2) {
		printf("  wrong # args: should be \"%s ?value? ?cpu#?\"\n", command);
		return;
	}

	cpu = target_get_active_cpu();

	if (param_count == 2) {
		if ((cpu = parse_parameter(params[1])) == 0 && errno != 0) {
			printf("Parameter 2 must be a positive integer.\n");
			return;
		}
	}

	dsu_set_asi_reg(cpu, CACHE_ASI);

	if (param_count >= 1) {
		if ((value = parse_parameter(params[0])) == 0 && errno != 0) {
			printf("Parameter 1 must be a positive integer.\n");
			return;
		}

		dsu_asi_write(cpu, offset, value);
	}

	printf("  %s = %08x\n", command, dsu_asi_read(cpu, offset));
}


/**
 * @brief enable, disable or flush one cache
 *
 * @param command the command name, also the printed label
 * @param param_count the number of parameters
 * @param params the parameter list, a value and an optional CPU number
 * @param type the cache, instruction or data
 *
 * The value is the boolean that selects the cache state; the word
 * 'flush' flushes the cache instead. The two-bit state field of the
 * cache control register holds 0 for disabled, 1 for frozen and 3 for
 * enabled; the instruction cache field sits at bit 0 and the data
 * cache field at bit 2 (GR712RC-UM v2.17 ch. 4.5.6). A state change
 * also sets both flush bits.
 */

void cache_control(const char *command, int param_count,
		   char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], enum cache_type type)
{
	uint32_t cpu;
	uint32_t flush;
	uint32_t shift;
	uint32_t value;

	bool enable;

	const char *name;


	if (type == CACHE_INSTRUCTION) {
		shift = CACHE_STATE_ICACHE;
		flush = CACHE_CTRL_FI;
		name  = "Instruction cache";
	} else {
		shift = CACHE_STATE_DCACHE;
		flush = CACHE_CTRL_FD;
		name  = "Data cache";
	}

	if (param_count > 2) {
		printf("  wrong # args: should be \"%s ?boolean|flush? ?cpu#?\"\n", command);
		return;
	}

	cpu = target_get_active_cpu();

	if (param_count == 2) {
		if ((cpu = parse_parameter(params[1])) == 0 && errno != 0) {
			printf("Parameter 2 must be a positive integer.\n");
			return;
		}
	}

	dsu_set_asi_reg(cpu, CACHE_ASI);

	value = dsu_asi_read(cpu, CACHE_CTRL_OFFSET);

	if (strcmp(params[0], "flush") == 0) {
		dsu_asi_write(cpu, CACHE_CTRL_OFFSET, value | flush);
		return;
	}

	if (parse_boolean(params[0], &enable) < 0) {
		printf("Parameter 1 must be a boolean.\n");
		return;
	}

	value &= ~(CACHE_STATE_MASK << shift);

	if (enable) {
		value |= CACHE_STATE_ENABLED << shift;
		printf("  %s enabled\n", name);
	} else {
		printf("  %s disabled\n", name);
	}

	value |= CACHE_CTRL_FI | CACHE_CTRL_FD;

	dsu_asi_write(cpu, CACHE_CTRL_OFFSET, value);
}


/**
 * @brief print the contents of all ways of one cache
 *
 * @param type the cache, instruction or data
 * @param cpu the cpu number
 *
 * A column header precedes the lines of every way (GR712RC-UM v2.17
 * ch. 4.3.2 and ch. 4.4.2). The tag is read through the cache tag ASI
 * and the line content through the data ASI; the data cache also
 * shows the snoop tag.
 */

void cache_show(enum cache_type type, uint32_t cpu)
{
	uint32_t way;

	struct l1_cache_geometry geometry;


	cache_get_geometry(type, &geometry);

	for (way = 0; way < geometry.ways; way++)
		cache_print_way(type, cpu, way, -1, &geometry);
}


/**
 * @brief show or change the contents of one cache way
 *
 * @param command the command name, used in the arity error
 * @param param_count the number of parameters, including the 'way'
 * @param params the parameter list
 * @param type the cache, instruction or data
 *
 * The parameters are the way, the line, the word and the value, and
 * the CPU number; a negative way selects every way and a negative
 * line every line. A word and value pair writes one 32-bit word, a
 * line on its own is read back. The runtime arity text names the way
 * 'sindex' and the line 'lindex'.
 */

void cache_way(const char *command, int param_count,
	       char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], enum cache_type type)
{
	int result;

	int32_t value;
	int32_t lindex;
	int32_t sindex;
	int32_t windex;

	uint32_t cpu;


	if (param_count < 2 || param_count > 5) {
		printf("  wrong # args: should be \"%s way sindex ?lindex? "
		       "?windex value? ?cpu#?\"\n", command);
		return;
	}

	result = parse_integer32(params[1], &sindex);
	if (result < 0) {
		cache_index_error(params[1], result);
		return;
	}

	cpu = target_get_active_cpu();
	lindex = -1;

	if (param_count == 3) {
		if (cache_cpu_token(params[2], &cpu)) {
			if (cpu >= target_get_cpu_count()) {
				printf("  CPU not found!\n");
				return;
			}
		} else {
			result = parse_integer32(params[2], &lindex);
			if (result < 0) {
				printf("  CPU not found!\n");
				return;
			}
		}
	} else if (param_count > 3) {
		result = parse_integer32(params[2], &lindex);
		if (result < 0) {
			cache_index_error(params[2], result);
			return;
		}

		if (param_count >= 4) {
			if (cache_cpu_token(params[3], &cpu)) {
				if (cpu >= target_get_cpu_count()) {
					printf("  CPU not found!\n");
					return;
				}
			} else {
				result = parse_integer32(params[3], &windex);
				if (result < 0) {
					printf("  CPU not found!\n");
					return;
				}

				if (param_count == 4) {
					printf("  CPU not found!\n");
					return;
				}

				result = parse_integer32(params[4], &value);
				if (result < 0) {
					printf("  CPU not found!\n");
					return;
				}

				cache_write_word(type, cpu, sindex, lindex,
						 windex, (uint32_t)value);
				return;
			}
		}
	}

	cache_read_way(type, cpu, sindex, lindex);
}


/**
 * @brief cctrl command
 *
 * @param command the command name, always "cctrl"
 * @param param_count the number of parameters
 * @param params the parameter list
 *
 * Without parameters the cache control register of the active CPU is
 * printed. An optional value and CPU number set the register. The
 * 'flush' subcommand flushes the instruction and data caches by
 * setting the FI and FD bits of the register, which the hardware
 * clears when the flush completes.
 */

void cli_cctrl(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	int result;

	uint32_t i;
	uint32_t cpu;
	uint32_t count;
	uint32_t value;

	uint64_t value64;

	bool write;
	bool cpu_ok;
	bool verbose;
	bool constant;

	const char *positional[MAX_PARAMETERS];


	if (param_count >= 1 && strcmp(params[0], "flush") == 0) {
		if (param_count > 2) {
			printf("  wrong # args: should be \"%s flush ?cpu#?\"\n", command);
			return;
		}

		cpu = target_get_active_cpu();

		if (param_count == 2) {
			cpu_ok = cctrl_cpu_token(params[1], &cpu);
			if (!cpu_ok || cpu >= target_get_cpu_count()) {
				printf("  CPU not found!\n");
				return;
			}
		}

		dsu_set_asi_reg(cpu, CACHE_ASI);

		value = dsu_asi_read(cpu, CACHE_CTRL_OFFSET);
		dsu_asi_write(cpu, CACHE_CTRL_OFFSET, value | CACHE_CTRL_FI | CACHE_CTRL_FD);

		return;
	}

	verbose  = false;
	constant = false;
	count    = 0;

	for (i = 0; i < (uint32_t)param_count; i++) {
		const char *param;


		param = params[i];
		if (strcmp(param, "-v") == 0) {
			verbose = true;
			continue;
		}

		if (strcmp(param, "-x") == 0) {
			constant = true;
			continue;
		}

		if (count == 2) {
			printf("  wrong # args: should be \"%s  ?options? ?value? ?cpu#?\"\n", command);
			return;
		}

		if (param[0] == '-' && parse_integer(param, &value64) != 0) {
			if (strcmp(param, "-") == 0)
				printf("  ambiguous cctrl option \"%s\": must be -v or -x\n", param);
			else
				printf("  bad cctrl option \"%s\": must be -v or -x\n", param);

			return;
		}

		positional[count++] = param;
	}

	value64 = 0;
	write   = false;

	if (count == 2) {
		result = parse_integer(positional[0], &value64);
		if (result != 0) {
			cctrl_value_error(positional[0], result);
			return;
		}

		if (!cctrl_cpu_token(positional[1], &cpu)) {
			printf("  wrong # args: should be \"%s  ?options? ?value? ?cpu#?\"\n", command);
			return;
		}

		if (cpu >= target_get_cpu_count()) {
			printf("  CPU not found!\n");
			return;
		}

		write = !constant;
	} else if (count == 1) {
		if (cctrl_cpu_token(positional[0], &cpu)) {
			if (cpu >= target_get_cpu_count()) {
				printf("  CPU not found!\n");
				return;
			}

			if (constant) {
				printf("  wrong # args: should be \"%s -x value ?cpu#?\"\n", command);
				return;
			}
		} else {
			result = parse_integer(positional[0], &value64);
			if (result != 0) {
				cctrl_value_error(positional[0], result);
				return;
			}

			cpu = target_get_active_cpu();
			write = !constant;
		}
	} else {
		if (constant) {
			printf("  wrong # args: should be \"%s -x value ?cpu#?\"\n", command);
			return;
		}

		cpu = target_get_active_cpu();
	}

	dsu_set_asi_reg(cpu, CACHE_ASI);

	if (!constant) {
		if (write)
			dsu_asi_write(cpu, CACHE_CTRL_OFFSET, (uint32_t)value64);

		value64 = dsu_asi_read(cpu, CACHE_CTRL_OFFSET);
	}

	if (verbose || constant)
		cctrl_print_block(cpu, value64, verbose);
	else
		printf("  cctrl = %08x\n", (uint32_t)value64);
}
