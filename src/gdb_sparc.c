/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_sparc.c
 *
 * @brief SPARC register layout and target description for the GDB server
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include <gdb_sparc.h>
#include <leon_dsu.h>


#define GDB_SPARC_XML_SIZE	16384

const struct gdb_sparc_register gdb_sparc_registers[GDB_SPARC_REG_COUNT] = {
	{"g0",  "uint32",       0},
	{"g1",  "uint32",       1},
	{"g2",  "uint32",       2},
	{"g3",  "uint32",       3},
	{"g4",  "uint32",       4},
	{"g5",  "uint32",       5},
	{"g6",  "uint32",       6},
	{"g7",  "uint32",       7},
	{"o0",  "uint32",       8},
	{"o1",  "uint32",       9},
	{"o2",  "uint32",      10},
	{"o3",  "uint32",      11},
	{"o4",  "uint32",      12},
	{"o5",  "uint32",      13},
	{"sp",  "uint32",      14},
	{"o7",  "uint32",      15},
	{"l0",  "uint32",      16},
	{"l1",  "uint32",      17},
	{"l2",  "uint32",      18},
	{"l3",  "uint32",      19},
	{"l4",  "uint32",      20},
	{"l5",  "uint32",      21},
	{"l6",  "uint32",      22},
	{"l7",  "uint32",      23},
	{"i0",  "uint32",      24},
	{"i1",  "uint32",      25},
	{"i2",  "uint32",      26},
	{"i3",  "uint32",      27},
	{"i4",  "uint32",      28},
	{"i5",  "uint32",      29},
	{"fp",  "uint32",      30},
	{"i7",  "uint32",      31},
	{"f0",  "ieee_single", 32},
	{"f1",  "ieee_single", 33},
	{"f2",  "ieee_single", 34},
	{"f3",  "ieee_single", 35},
	{"f4",  "ieee_single", 36},
	{"f5",  "ieee_single", 37},
	{"f6",  "ieee_single", 38},
	{"f7",  "ieee_single", 39},
	{"f8",  "ieee_single", 40},
	{"f9",  "ieee_single", 41},
	{"f10", "ieee_single", 42},
	{"f11", "ieee_single", 43},
	{"f12", "ieee_single", 44},
	{"f13", "ieee_single", 45},
	{"f14", "ieee_single", 46},
	{"f15", "ieee_single", 47},
	{"f16", "ieee_single", 48},
	{"f17", "ieee_single", 49},
	{"f18", "ieee_single", 50},
	{"f19", "ieee_single", 51},
	{"f20", "ieee_single", 52},
	{"f21", "ieee_single", 53},
	{"f22", "ieee_single", 54},
	{"f23", "ieee_single", 55},
	{"f24", "ieee_single", 56},
	{"f25", "ieee_single", 57},
	{"f26", "ieee_single", 58},
	{"f27", "ieee_single", 59},
	{"f28", "ieee_single", 60},
	{"f29", "ieee_single", 61},
	{"f30", "ieee_single", 62},
	{"f31", "ieee_single", 63},
	{"y",   "uint32",      64},
	{"psr", "uint32",      65},
	{"wim", "uint32",      66},
	{"tbr", "uint32",      67},
	{"pc",  "code_ptr",    68},
	{"npc", "code_ptr",    69},
	{"fsr", "uint32",      70},
	{"csr", "uint32",      71},
};

static char gdb_sparc_xml[GDB_SPARC_XML_SIZE];
static size_t gdb_sparc_xml_length;
static bool gdb_sparc_xml_ready;


static int xml_append(char *buf, size_t size, size_t *offset, const char *text)
{
	int written;

	size_t remaining;

	size_t length;


	remaining = size - (*offset);
	written = snprintf(buf + (*offset), remaining, "%s", text);
	if (written < 0 || (size_t)written >= remaining)
		return -1;

	length = (size_t)written;
	(*offset) += length;

	return 0;
}


static const char *feature_name(uint32_t regnum)
{
	if (regnum < 32)
		return "org.gnu.gdb.sparc.cpu";

	if (regnum < 64)
		return "org.gnu.gdb.sparc.fpu";

	return "org.gnu.gdb.sparc.cp0";
}


static int xml_build(void)
{
	uint32_t i;

	size_t offset;

	uint32_t open;

	char line[160];


	offset = 0;
	open = 0xffffffffu;

	if (xml_append(gdb_sparc_xml, sizeof(gdb_sparc_xml), &offset,
		       "<?xml version=\"1.0\"?>\n"
		       "<!DOCTYPE target SYSTEM \"gdb-target.dtd\">\n"
		       "<target>\n"
		       "  <architecture>sparc</architecture>\n") != 0)
		return -1;

	for (i = 0; i < GDB_SPARC_REG_COUNT; i++) {
		if (feature_name(i) != feature_name(open)) {
			if (open != 0xffffffffu &&
			    xml_append(gdb_sparc_xml, sizeof(gdb_sparc_xml), &offset,
				       "  </feature>\n") != 0)
				return -1;

			snprintf(line, sizeof(line), "  <feature name=\"%s\">\n",
				 feature_name(i));
			if (xml_append(gdb_sparc_xml, sizeof(gdb_sparc_xml), &offset, line) != 0)
				return -1;

			open = i;
		}

		snprintf(line, sizeof(line),
			 "    <reg name=\"%s\" bitsize=\"32\" type=\"%s\" regnum=\"%u\"/>\n",
			 gdb_sparc_registers[i].name, gdb_sparc_registers[i].type,
			 gdb_sparc_registers[i].regnum);
		if (xml_append(gdb_sparc_xml, sizeof(gdb_sparc_xml), &offset, line) != 0)
			return -1;
	}

	if (xml_append(gdb_sparc_xml, sizeof(gdb_sparc_xml), &offset,
		       "  </feature>\n</target>\n") != 0)
		return -1;

	gdb_sparc_xml_length = offset;

	return 0;
}


/**
 * @brief return the generated SPARC target description XML
 *
 * @param length: receives the XML byte length, may be NULL
 *
 * @return the XML text, or NULL when generation failed
 */

const char *gdb_sparc_target_xml(size_t *length)
{
	if (!gdb_sparc_xml_ready) {
		if (xml_build() != 0) {
			if (length != NULL)
				(*length) = 0;

			return NULL;
		}

		gdb_sparc_xml_ready = true;
	}

	if (length != NULL)
		(*length) = gdb_sparc_xml_length;

	return gdb_sparc_xml;
}


static uint32_t current_window(uint32_t cpu)
{
	return dsu_get_reg_psr(cpu) % NWINDOWS;
}


/**
 * @brief read one GDB-numbered SPARC register of a processor
 *
 * @param cpu: the processor number
 * @param regnum: the GDB register number (0 to 71)
 * @param value: receives the register value
 *
 * @return 0 on success, -1 for an unknown register or NULL output
 */

int gdb_sparc_read_register(uint32_t cpu, uint32_t regnum, uint32_t *value)
{
	uint32_t cwp;


	if (value == NULL || regnum >= GDB_SPARC_REG_COUNT)
		return -1;

	cwp = current_window(cpu);

	if (regnum < 8)
		(*value) = dsu_get_global_reg_single(cpu, regnum);
	else if (regnum < 16)
		(*value) = dsu_get_output_reg_single(cpu, cwp, regnum - 8);
	else if (regnum < 24)
		(*value) = dsu_get_local_reg_single(cpu, cwp, regnum - 16);
	else if (regnum < 32)
		(*value) = dsu_get_input_reg_single(cpu, cwp, regnum - 24);
	else if (regnum < 64)
		(*value) = dsu_get_float_reg(cpu, regnum - 32).u;
	else {
		switch (regnum) {
		case 64:
			(*value) = dsu_get_reg_y(cpu);
			break;
		case 65:
			(*value) = dsu_get_reg_psr(cpu);
			break;
		case 66:
			(*value) = dsu_get_reg_wim(cpu);
			break;
		case 67:
			(*value) = dsu_get_reg_tbr(cpu);
			break;
		case 68:
			(*value) = dsu_get_reg_pc(cpu);
			break;
		case 69:
			(*value) = dsu_get_reg_npc(cpu);
			break;
		case 70:
			(*value) = dsu_get_reg_fsr(cpu);
			break;
		case 71:
			(*value) = dsu_get_reg_cpsr(cpu);
			break;
		}
	}

	return 0;
}


/**
 * @brief write one GDB-numbered SPARC register of a processor
 *
 * @param cpu: the processor number
 * @param regnum: the GDB register number (0 to 71)
 * @param value: the register value
 *
 * @return 0 on success, -1 for an unknown register
 */

int gdb_sparc_write_register(uint32_t cpu, uint32_t regnum, uint32_t value)
{
	uint32_t cwp;

	union float_value fp;


	if (regnum >= GDB_SPARC_REG_COUNT)
		return -1;

	cwp = current_window(cpu);

	if (regnum < 8)
		dsu_set_global_reg(cpu, regnum, value);
	else if (regnum < 16)
		dsu_set_output_reg(cpu, cwp, regnum - 8, value);
	else if (regnum < 24)
		dsu_set_local_reg(cpu, cwp, regnum - 16, value);
	else if (regnum < 32)
		dsu_set_input_reg(cpu, cwp, regnum - 24, value);
	else if (regnum < 64) {
		fp.u = value;
		dsu_set_float_reg(cpu, regnum - 32, fp);
	} else {
		switch (regnum) {
		case 64:
			dsu_set_reg_y(cpu, value);
			break;
		case 65:
			dsu_set_reg_psr(cpu, value);
			break;
		case 66:
			dsu_set_reg_wim(cpu, value);
			break;
		case 67:
			dsu_set_reg_tbr(cpu, value);
			break;
		case 68:
			dsu_set_reg_pc(cpu, value);
			break;
		case 69:
			dsu_set_reg_npc(cpu, value);
			break;
		case 70:
			dsu_set_reg_fsr(cpu, value);
			break;
		case 71:
			dsu_set_reg_cpsr(cpu, value);
			break;
		}
	}

	return 0;
}
