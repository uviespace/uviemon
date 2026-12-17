/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    gdb_sparc.h
 *
 * @brief SPARC register layout and target description for the GDB server
 *
 * The GDB remote profile uses the 72-register SPARC description:
 * g0-g7, o0-o7 (o6 named sp), l0-l7, i0-i7 (i6 named fp), f0-f31, y,
 * psr, wim, tbr, pc, npc, fsr and csr. Register 68 is pc and register 69
 * is npc, matching the target XML.
 */

#ifndef GDB_SPARC_H
#define GDB_SPARC_H

#include <stddef.h>
#include <stdint.h>


#define GDB_SPARC_REG_COUNT	72

#define GDB_SPARC_REG_PC	68

#define GDB_SPARC_REG_NPC	69

struct gdb_sparc_register {
	const char *name;
	const char *type;
	uint32_t regnum;
};

extern const struct gdb_sparc_register gdb_sparc_registers[GDB_SPARC_REG_COUNT];

const char *gdb_sparc_target_xml(size_t *length);
int gdb_sparc_read_register(uint32_t cpu, uint32_t regnum, uint32_t *value);
int gdb_sparc_write_register(uint32_t cpu, uint32_t regnum, uint32_t value);

#endif /* GDB_SPARC_H */
