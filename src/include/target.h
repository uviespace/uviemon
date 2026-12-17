/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    target.h
 *
 * @brief target core: the SoC/DSU operations
 *
 * The SoC/DSU operations that run on top of a debug communication
 * interface. Kept separate from the JTAG interface in jtag.c so the
 * same target logic can drive any debug interface.
 */

#ifndef TARGET_H
#define TARGET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <backend.h>


struct debug_interface;

void debug_interface_set(struct debug_interface *iface);

jtag_status target_open(uint32_t device_index);
void target_close(void);

int target_get_connected_cpu_type(void);

uint32_t target_get_cpu_count(void);

uint32_t target_get_clock_frequency(void);

void target_set_active_cpu(uint32_t cpu);
uint32_t target_get_active_cpu(void);
bool target_get_cpu_enabled(uint32_t cpu);
void target_set_cpu_enabled(uint32_t cpu, bool enabled);
void target_set_cpu_idle(uint32_t cpu);
void target_set_no_init(bool no_init);
bool target_get_no_init(void);
void target_set_no_break_on_traps(bool no_break_on_traps);
void target_set_edac(bool edac);

uint8_t target_run(uint8_t cpu_id);
uint8_t target_run_from(uint8_t cpu_id, uint32_t addr);
void target_reset(uint8_t cpu_id);
void target_reset_all(void);
void target_set_run_entry(uint32_t entry);
void target_set_entry_point(uint32_t cpu, uint32_t entry);
void target_clear_entry_point(uint32_t cpu);
bool target_get_entry_point(uint32_t cpu, uint32_t *entry);
void target_set_stack_pointer(uint32_t cpu, uint32_t sp);
uint32_t target_get_stack_pointer(uint32_t cpu);
uint32_t target_get_default_stack_pointer(void);

uint32_t target_mcfg_get_reset_value(uint32_t index);
uint32_t target_mcfg_set_reset_value(uint32_t index, uint32_t value);
void target_mcfg_reset_apply(void);
void target_run_interrupt(void);
bool target_run_was_interrupted(void);

enum target_stop_kind {
	TARGET_STOP_NONE = 0,
	TARGET_STOP_TRAP,
	TARGET_STOP_BREAKPOINT,
	TARGET_STOP_WATCHPOINT,
	TARGET_STOP_INTERRUPT,
	TARGET_STOP_TIMELOCK,
};

struct target_stop_info {
	enum target_stop_kind kind;
	uint8_t signal;
	uint8_t tt;
	uint32_t cpu;
	uint32_t pc;
	uint32_t npc;
	bool interrupted;
};

jtag_status target_attach_cpu(uint32_t cpu);
void target_detach_cpu(uint32_t cpu);
jtag_status target_continue(uint32_t cpu);
jtag_status target_step(uint32_t cpu);
int target_poll_stop(uint32_t cpu, struct target_stop_info *info);
uint8_t target_signal_from_trap(uint32_t tt);
jtag_status target_mem_read(uint32_t cpu, uint32_t addr, uint8_t *buf, size_t len);
jtag_status target_mem_write(uint32_t cpu, uint32_t addr, const uint8_t *buf, size_t len);

void target_set_loaded_object(const char *path, uint32_t entry, uint32_t cpu);
void target_clear_loaded_object(void);
bool target_get_loaded_object(char *path, size_t path_len, uint32_t *entry, uint32_t *cpu);

/* RAM bank information for the memory-wash command: the detected
 * writable bulk memories of the connected target (SRAM and SDRAM on
 * the GR712RC, the SDRAM window on the GR740). The wash program must
 * run from an area cached by the L1 caches, which the cacheable
 * member records: the GR712RC on-chip FT AHB SRAM at 0xa0000000 is
 * not cacheable (GR712RC UM 1.7.1). The kind member tells the wash
 * command which bank hosts the program: the memory-controller SRAM
 * window by default, or the on-chip FT AHB SRAM when the -ahbram
 * switch is given
 */

enum ram_bank_kind {
	RAM_BANK_GENERIC = 0,	/* unclassified bulk memory */
	RAM_BANK_SRAM,		/* the memory-controller SRAM window */
	RAM_BANK_SDRAM,		/* the SDRAM window */
	RAM_BANK_AHB_SRAM,	/* the on-chip FT AHB SRAM (GR712RC) */
};

struct target_ram_bank {
	uint32_t start;
	uint32_t size;
	enum ram_bank_kind kind;	/* bank role of this area */
	bool cacheable;			/* the area is cached in the L1 caches */
};

/* Arguments of the on-target wash program run by target_wash_run():
 * the program's load address and the register file the core is started
 * with (the range, the progress marker, the 32-bit fill value and the
 * stack/trap-base area at the top of the scratch RAM)
 */

struct target_wash_args {
	uint32_t prog_addr;	/* address of the loaded wash program */
	uint32_t start;		/* first address to wash (%o0) */
	uint32_t end;		/* first address not washed (%o1) */
	uint32_t marker;	/* progress marker address (%o2) */
	uint32_t sp;		/* stack pointer (%o6) */
	uint32_t tbr;		/* trap base register */
	uint32_t value;		/* 32-bit fill value (%o4) */
};

uint32_t target_get_ram_banks(struct target_ram_bank *banks, uint32_t max_banks);
bool target_get_ram_base(uint32_t *base);
uint32_t target_get_sdram_bank_size(uint32_t *count);
uint32_t target_get_sdram_config(void);
uint32_t target_get_sdram_cs_count(void);
uint32_t target_get_sram_width(void);
void target_wash_run(uint32_t cpu, const struct target_wash_args *args);

/* Memory RW operations */

uint32_t ioread32(uint32_t addr);

void iowrite32(uint32_t addr, uint32_t data);

/* Sequential RW w/ optional progress output */

void ioread32_buffer(uint32_t start_addr, uint32_t *data, uint16_t size);
void iowrite32_buffer(uint32_t start_addr, uint32_t *data, uint16_t size);
void ioread32_progress(uint32_t start_addr, uint32_t *data, uint16_t size, bool progress);
void iowrite32_progress(uint32_t start_addr, uint32_t *data, uint16_t size, bool progress);

#endif /* TARGET_H */
