/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

#ifndef MMU_WALK_H
#define MMU_WALK_H

#include <stdbool.h>
#include <stdint.h>

#include <cli.h>


#define MMU_ASI			0x19

#define MMU_CTRL_OFFSET		0x000

#define MMU_CTAB_PTR_OFFSET	0x100

#define MMU_CTX_OFFSET		0x200

#define MMU_FAULT_STATUS_OFFSET	0x300

#define MMU_FAULT_ADDR_OFFSET	0x400

enum mmu_translate_status {
	MMU_TRANSLATE_VALID,
	MMU_TRANSLATE_INVALID,
	MMU_TRANSLATE_DISABLED,
	MMU_TRANSLATE_PAST_END,
};

enum mmu_translate_status mmu_translate(uint32_t cpu, uint32_t va,
					int32_t ctx, bool ctx_given,
					bool verbose, uint32_t *pa,
					uint32_t *pte);
bool mmu_require_translation(uint32_t cpu, uint32_t va, uint32_t *pa);
uint32_t mmu_require_write_translation(uint32_t cpu, uint32_t start, uint32_t va, uint32_t *pa);
void mmu_print_translation(uint32_t va, enum mmu_translate_status status, uint32_t pa, uint32_t pte);
void mmu_print_table(uint32_t cpu, int32_t ctx, bool ctx_given, bool verbose);
int mmu_scan_options(const char *name, int argc,
		     char (*params)[MAX_PARAM_LENGTH],
		     int *positional, int *positional_count, bool *verbose);
void mmu_translate_command(const char *name, int argc, char (*params)[MAX_PARAM_LENGTH], bool walk);
void mmu_table_command(const char *name, int argc, char (*params)[MAX_PARAM_LENGTH]);

#endif /* MMU_WALK_H */
