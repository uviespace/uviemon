/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

#ifndef ADDRESS_MAP_H
#define ADDRESS_MAP_H

#include <stdint.h>


#define GR712RC 0

#define GR740 1

#define GR716 2

#define SUPPORTED_CPUS 3

#define SDRAM_START_ADDRESS 0

#define UART0_START_ADDRESS 1

#define DSU 2

#define WAKE_STATE 3

#define MEMCTRL 4

#define IRQMP 5

#define DEFINED_ADDRESSES 6

#define AHB_PNP 0xFFFFF000

#define DEV_GAISLER_LEON3        0x003

#define DEV_GAISLER_LEON3DSU     0x004

#define DEV_GAISLER_LEON4        0x048

#define DEV_GAISLER_LEON4DSU     0x049

#define DEV_GAISLER_LEON3FT      0x053

#define KNOWN_CPUS               7

#define CPU_MAP_ANY_VERSION      0xff

extern const uint32_t ADDRESSES[SUPPORTED_CPUS][DEFINED_ADDRESSES];
extern const uint32_t CPU_MAP[KNOWN_CPUS][3];
extern const char *CPU_NAMES[];

struct soc_target {
	const char *name;
	int cpu_type;
	uint32_t cpu_count;
	uint32_t sdram_start;
	uint32_t uart0_start;
	uint32_t dsu_ctrl;
	uint32_t wake_state;
	uint32_t memctrl;
	uint32_t irqmp;
};

struct soc_target soc_target_get(int cpu_type);

#define amba_pnp_device(id)  (((id) >> 12) & 0xfff)

#endif /* ADDRESS_MAP_H */
