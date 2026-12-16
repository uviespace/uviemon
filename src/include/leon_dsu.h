/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    leon_dsu.h
 * @ingroup leon_dsu
 * @author Armin Luntzer (armin.luntzer@univie.ac.at),
 * @date   February, 2016
 *
 */

#ifndef LEON_DSU_H
#define LEON_DSU_H

#include <stdbool.h>
#include <stdint.h>


/* helper macro to fill unused 4-byte slots with "unusedXX" variables
 * yes, this needs to be done exactly like that, or __COUNTER__ will not be expanded
 */

#define CONCAT(x, y)            x##y

#define MACRO_CONCAT(x, y)      CONCAT(x, y)

#define UNUSED_UINT32_SLOT       uint32_t MACRO_CONCAT(unused, __COUNTER__)



#ifndef NWINDOWS
#define NWINDOWS	8	/* number of register windows */
#endif


/**
 * @see GR712RC-UM v2.17 ch. 9.5
 */




/* Addresses are all offsets from the DSU base */
#define DSU_TIMETAG		0x000008

#define DSU_BREAK_STEP		0x000020	/* mapped only in CPU0 DSU */

#define DSU_MODE_MASK		0x000024	/* mapped only in CPU0 DSU */

#define DSU_AHB_TRACE_CTRL	0x000040

#define DSU_AHB_TRACE_IDX	0x000044

#define DSU_AHB_FILTER_CTRL	0x000048

#define DSU_AHB_FILTER_MASK	0x00004c

#define DSU_AHB_BP_ADDR_1	0x000050

#define DSU_AHB_MASK_1		0x000054

#define DSU_AHB_BP_ADDR_2	0x000058

#define DSU_AHB_MASK_2		0x00005c

#define DSU_AHB_TRACE_CTRL_EN	(1 <<  0)	/* trace enable */

#define DSU_AHB_TRACE_CTRL_DM	(1 <<  1)	/* delay counter mode */

#define DSU_AHB_TRACE_CTRL_BR	(1 <<  2)	/* break on ahb breakpoint */

#define DSU_AHB_TRACE_CTRL_FORCE (1 <<  5)	/* trace while in debug mode */

#define DSU_AHB_TRACE_CTRL_TIMER (1 <<  6)	/* time tag while in debug mode */

#define DSU_AHB_TRACE_CTRL_DCNT	(0xFFFF << 16)	/* trace buffer delay counter */

#define DSU_AHB_FILTER_CTRL_FW	(1 <<  0)	/* filter writes */

#define DSU_AHB_FILTER_CTRL_FR	(1 <<  1)	/* filter reads */

#define DSU_AHB_FILTER_CTRL_AF	(1 <<  2)	/* filter address range */

#define DSU_AHB_FILTER_CTRL_PF	(1 <<  3)	/* filter performance counters */

#define DSU_AHB_FILTER_MASK_MMASK (0xFFFF <<  0)	/* excluded masters */

#define DSU_AHB_FILTER_MASK_SMASK (0xFFFF << 16)	/* excluded slaves */

#define DSU_INST_TRCE_BUF_START	0x100000

#define DSU_INST_TRCE_BUF_LINE_SIZE 16

/* the GR712RC instruction trace buffer is 4 KiB wide (256 lines), the
 * GR740 one is 8 KiB wide (512 lines)
 */
#define DSU_INST_TRCE_BUF_LINES_GR712RC	256

#define DSU_INST_TRCE_BUF_LINES_GR740	512

#define DSU_INST_TRCE_BUF_LINES		DSU_INST_TRCE_BUF_LINES_GR712RC

#define DSU_INST_TRCE_BUF_LINES_MAX	DSU_INST_TRCE_BUF_LINES_GR740

#define DSU_INST_TRCE_CTRL	0x110000

/* the L1 caches hold four ways of four KiB each; the GR712RC keeps 16-byte
 * data cache lines and 32-byte instruction cache lines, the GR740 keeps
 * 32-byte lines in both caches
 */
#define L1_CACHE_WAYS			4

#define L1_CACHE_LINE_SIZE_MAX		32

#define L1_DCACHE_SETS_GR712RC		256

#define L1_DCACHE_LINE_SIZE_GR712RC	16

#define L1_DCACHE_SETS_GR740		128

#define L1_DCACHE_LINE_SIZE_GR740	32

#define L1_ICACHE_SETS			128

#define L1_ICACHE_LINE_SIZE		32

#define DSU_AHB_TRCE_BUF_START	0x200000

#define DSU_AHB_TRCE_BUF_LINES	256

#define DSU_AHB_TRCE_BUF_LINE_SIZE 16

/* the trace line of the DSU of a 128-bit AMBA bus is twice as wide as
 * the GR712RC line, it carries the whole 128-bit data of a transfer
 */
#define DSU_AHB_TRCE_BUF_LINE_SIZE_128 32

#define DSU_IU_REG		0x300000

#define DSU_IU_REG_CHECKBITS	0x300800

#define DSU_FPU_REG		0x301000

#define DSU_IU_SPECIAL_REG	0x400000

#define DSU_REG_Y		0x400000

#define DSU_REG_PSR		0x400004

#define DSU_REG_WIM		0x400008

#define DSU_REG_TBR		0x40000C

#define DSU_REG_PC		0x400010

#define DSU_REG_NPC		0x400014

#define DSU_REG_FSR		0x400018

#define DSU_REG_CPSR	0x40001C

#define DSU_REG_TRAP	0x400020

#define DSU_ASI_REG		0x400024

#define DSU_ASI_ACCESS	0x700000

/* ASR16-31 sit at 0x400040-0x40007c of the special register window */
#define DSU_REG_ASR16	0x400040

#define DSU_REG_ASR17	0x400044

#define DSU_REG_ASR18	0x400048

#define DSU_REG_ASR20	0x400050

#define DSU_REG_ASR22	0x400058




uint32_t dsu_get_base(uint32_t cpu);

#define DSU_OFFSET_CPU(x)	((x & 0x07) << 24)

#define DSU_BASE(x)		dsu_get_base(x)

#define DSU_REG_OUT(cpu, cwp) DSU_BASE(cpu) + DSU_IU_REG + ((cwp * 64 + 32) % (NWINDOWS * 64))

#define DSU_REG_LOCAL(cpu, cwp) DSU_BASE(cpu) + DSU_IU_REG + ((cwp * 64 + 64) % (NWINDOWS * 64))

#define DSU_REG_IN(cpu, cwp) DSU_BASE(cpu) + DSU_IU_REG + ((cwp * 64 + 96) % (NWINDOWS * 64))

#define DSU_REG_GLOBAL(cpu) DSU_BASE(cpu) + DSU_IU_REG + (NWINDOWS * 64)



/**
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */
#define DSU_CTRL_TE		(1 <<  0)	/* trace enable            */

#define DSU_CTRL_BE		(1 <<  1)	/* break on error          */

#define DSU_CTRL_BW		(1 <<  2)	/* break on IU watchpoint  */

#define DSU_CTRL_BS		(1 <<  3)	/* break on s/w breakpoint */

#define DSU_CTRL_BX		(1 <<  4)	/* break on any trap       */

#define DSU_CTRL_BZ		(1 <<  5)	/* break on error trap     */

#define DSU_CTRL_DM		(1 <<  6)	/* RO: debug mode status   */
						/* bits 7, 8 are unused    */

#define DSU_CTRL_PE		(1 <<  9)	/* processor error mode    */

#define DSU_CTRL_HL		(1 << 10)	/* processor halt mode     */

#define DSU_CTRL_PW		(1 << 11)	/* processor power mode    */





/**
 * maps the break and step register
 * @see GR712RC-UM v2.17 ch. 9.6.2
 */

__extension__
struct dsu_break_step {
	union {
		struct {
			uint16_t single_step;
			uint16_t break_now;
		};
		uint32_t reg;
	};
};

/**
 * maps the debug mode maskregister
 * @see GR712RC-UM v2.17 ch. 9.6.3
 */

__extension__
struct dsu_mode_mask {
	union {
		struct {
			uint16_t debug_mode;
			uint16_t enter_debug;
		};
		uint32_t reg;
	};
};



/**
 * maps the AHB trace buffer registers from DSU_AHB_TRACE_CTRL to DSU_AHB_MASK_2
 * must be pointed to DSU_AHB_TRACE_CTRL
 */

struct ahb_bp_reg {
	uint32_t addr;
	uint32_t mask;
};

struct dsu_ahb_trace_ctrl {
	uint32_t ctrl;
	uint32_t idx;
	UNUSED_UINT32_SLOT;
	UNUSED_UINT32_SLOT;
	UNUSED_UINT32_SLOT;
	struct ahb_bp_reg bp[2];
};


/**
 * a single line in the instruction trace buffer, see GR712RC-UM v2.17 ch. 9.4
 */

__extension__
struct instr_trace_buffer_line {

	union {
		struct {
			uint32_t unused		      :1;
			uint32_t multi_cycle_inst :1;
			uint32_t timetag	      :30;
			uint32_t load_store_param :32;
			/* program_cntr is still a 32bit number,
			 * but the two lsb are always 0 and thus used for something else
			 */

			uint32_t program_cntr	  :30;
			uint32_t instr_trap	      :1;
			uint32_t proc_error_mode  :1;
			uint32_t opcode		      :32;
		};
		uint32_t field[4];
	};
}__attribute__((packed));

/**
 * maps the instruction trace buffer, must be pointed to DSU_INST_TRCE_BUF_START
 */

struct dsu_instr_trace_buffer {
	struct instr_trace_buffer_line line[DSU_INST_TRCE_BUF_LINES_MAX];
};


/**
 * a single line in the AHB trace buffer, see GR712RC-UM v2.17 ch. 9.3
 *
 * the line of a 128-bit AMBA bus (GR740) is twice as wide and holds the
 * upper three dwords of the transfer data after the four words of the
 * GR712RC line, so that the whole 128-bit data word can be printed
 */

__extension__
struct ahb_trace_buffer_line {

	union {
		struct {
			uint32_t ahb_bp_hi	  :1;
			uint32_t unused1	  :1;
			uint32_t timetag	  :30;
			/* the AHB signals follow the time word, declared from the
			 * least significant bit upwards
			 */

			uint32_t hresp		  :2;
			uint32_t hmastlock	  :1;
			uint32_t hmaster	  :4;
			uint32_t hburst		  :3;
			uint32_t hsize		  :3;
			uint32_t htrans		  :2;
			uint32_t hwrite		  :1;
			uint32_t hirq		  :15;
			uint32_t unused2	  :1;
			uint32_t load_store_data  :32;
			uint32_t load_store_addr  :32;
			uint32_t load_store_data_63_32  :32;
			uint32_t load_store_data_127_96 :32;
			uint32_t load_store_data_95_64  :32;
			uint32_t unused3	  :32;
		};
		uint32_t field[8];
	};
}__attribute__((packed));



union float_value {
	uint32_t u;
	float f;
};

union double_value {
	uint64_t u;
	double d;
};


/**
 * maps the AHB trace buffer, must be pointed to DSU_AHB_TRCE_BUF_START
 */

struct dsu_ahb_trace_buffer {
	struct ahb_trace_buffer_line line[DSU_AHB_TRCE_BUF_LINES];
};


/**
 * the geometry of an L1 cache of the connected cpu
 */

struct l1_cache_geometry {
	uint32_t ways;
	uint32_t sets;
	uint32_t line_size;
};


/* uint32_t DSU_BASE(uint32_t cpu); */


void dsu_set_cpu_wake_up(uint32_t cpu);
uint32_t dsu_get_cpu_state(uint32_t cpu);
void dsu_set_force_enter_debug_mode(uint32_t cpu);
void dsu_clear_force_enter_debug_mode(uint32_t cpu);
void dsu_set_noforce_debug_mode(uint32_t cpu);
void dsu_clear_noforce_debug_mode(uint32_t cpu);
void dsu_set_cpu_halt_mode(uint32_t cpu);
void dsu_set_cpu_debug_on_error(uint32_t cpu);
void dsu_set_cpu_trace(uint32_t cpu);
void dsu_clear_cpu_trace(uint32_t cpu);
void dsu_set_cpu_break_on_iu_watchpoint(uint32_t cpu);
void dsu_set_cpu_break_on_breakpoint(uint32_t cpu);
void dsu_set_cpu_break_on_trap(uint32_t cpu);
void dsu_set_cpu_break_on_error_trap(uint32_t cpu);
void dsu_set_force_debug_on_watchpoint(uint32_t cpu);
uint32_t dsu_get_break_step(uint32_t cpu);
uint32_t dsu_get_cpu_in_debug_mode(uint32_t cpu);
bool dsu_force_debug_mode(uint32_t cpu);
uint32_t dsu_get_cpu_in_halt_mode(uint32_t cpu);
uint32_t dsu_get_cpu_in_error_mode(uint32_t cpu);
/* uint32_t dsu_get_global_reg(uint32_t cpu, uint32_t n); */

uint32_t dsu_get_dsu_ctrl(uint32_t cpu);
uint32_t dsu_get_reg_psr(uint32_t cpu);
uint32_t dsu_get_reg_asr16(uint32_t cpu);
uint32_t dsu_get_reg_asr17(uint32_t cpu);
uint32_t dsu_get_reg_asr(uint32_t cpu, uint32_t reg_num);
uint32_t dsu_get_reg_tbr(uint32_t cpu);
uint32_t dsu_get_reg_y(uint32_t cpu);
uint32_t dsu_get_reg_trap(uint32_t cpu);

void dsu_get_local_reg(uint32_t cpu, uint32_t *buffer);
void dsu_get_input_reg(uint32_t cpu, uint32_t *buffer);
void dsu_get_output_reg(uint32_t cpu, uint32_t *buffer);
void dsu_get_global_reg(uint32_t cpu, uint32_t *buffer);

void dsu_get_local_reg_window(uint32_t cpu, uint32_t cwp, uint32_t *buffer);
void dsu_get_input_reg_window(uint32_t cpu, uint32_t cwp, uint32_t *buffer);
void dsu_get_output_reg_window(uint32_t cpu, uint32_t cwp, uint32_t *buffer);

uint32_t dsu_get_local_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num);
uint32_t dsu_get_input_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num);
uint32_t dsu_get_output_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num);
uint32_t dsu_get_global_reg_single(uint32_t cpu, uint32_t reg_num);

union float_value dsu_get_float_reg(uint32_t cpu, uint32_t reg_num);
union double_value dsu_get_double_reg(uint32_t cpu, uint32_t reg_num);


void dsu_set_reg_psr(uint32_t cpu, uint32_t val);

/* line_start is relative with 0 being the last executed line */

void dsu_get_instr_trace_buffer(uint32_t cpu,
				struct instr_trace_buffer_line *buffer,
				uint32_t line_count, uint32_t line_start);

/* the number of lines of the instruction trace buffer of the connected cpu */

uint32_t dsu_get_instr_trace_buf_lines(void);

/* the geometries of the L1 caches of the connected cpu */

void dsu_get_dcache_geometry(struct l1_cache_geometry *geometry);
void dsu_get_icache_geometry(struct l1_cache_geometry *geometry);

uint32_t dsu_get_reg_wim(uint32_t cpu);
uint32_t dsu_get_reg_pc(uint32_t cpu);
uint32_t dsu_get_reg_sp(uint32_t cpu, uint32_t cwp);
uint32_t dsu_get_reg_fp(uint32_t cpu, uint32_t cwp);
uint32_t dsu_get_reg_fsr(uint32_t cpu);


void dsu_set_reg_tbr(uint32_t cpu, uint32_t val);
void dsu_set_reg_pc(uint32_t cpu, uint32_t val);
void dsu_set_reg_npc(uint32_t cpu, uint32_t val);
uint32_t dsu_get_reg_npc(uint32_t cpu);
void dsu_clear_iu_reg_file(uint32_t cpu);
void dsu_clear_cpu_debug_on_error(uint32_t cpu);
void dsu_clear_cpu_break_on_iu_watchpoint(uint32_t cpu);
void dsu_clear_cpu_break_on_breakpoint(uint32_t cpu);
void dsu_clear_cpu_break_on_trap(uint32_t cpu);
void dsu_clear_cpu_break_on_error_trap(uint32_t cpu);
void dsu_clear_force_debug_on_watchpoint(uint32_t cpu);
void dsu_clear_cpu_halt_mode(uint32_t cpu);
void dsu_clear_cpu_error_mode(uint32_t cpu);
uint32_t dsu_get_reg_cpsr(uint32_t cpu);
void dsu_set_reg_wim(uint32_t cpu, uint32_t val);
void dsu_set_reg_cpsr(uint32_t cpu, uint32_t val);
void dsu_set_reg_y(uint32_t cpu, uint32_t val);
void dsu_set_reg_fsr(uint32_t cpu, uint32_t val);
void dsu_set_reg_sp(uint32_t cpu, uint32_t cwp, uint32_t val);
void dsu_set_reg_fp(uint32_t cpu, uint32_t cwp, uint32_t val);
void dsu_set_reg_asr(uint32_t cpu, uint32_t reg_num, uint32_t val);

void dsu_set_local_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value);
void dsu_set_input_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value);
void dsu_set_output_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value);
void dsu_set_global_reg(uint32_t cpu, uint32_t reg_num, uint32_t value);

void dsu_set_float_reg(uint32_t cpu, uint32_t reg_num, union float_value value);
void dsu_set_double_reg(uint32_t cpu, uint32_t reg_num, union double_value value);

void dsu_set_asi_reg(uint32_t cpu, uint32_t asi);
uint32_t dsu_get_asi_reg(uint32_t cpu);
uint32_t dsu_asi_read(uint32_t cpu, uint32_t addr);
void dsu_asi_write(uint32_t cpu, uint32_t addr, uint32_t data);

void dsu_set_ahb_trace_ctrl(uint32_t cpu, uint32_t ctrl);
uint32_t dsu_get_ahb_trace_ctrl(uint32_t cpu);
uint32_t dsu_get_ahb_trace_idx(uint32_t cpu);
void dsu_get_ahb_trace_line(uint32_t cpu, uint32_t line, struct ahb_trace_buffer_line *line_buf);

void dsu_set_ahb_filter_ctrl(uint32_t cpu, uint32_t ctrl);
uint32_t dsu_get_ahb_filter_ctrl(uint32_t cpu);
void dsu_set_ahb_filter_mask(uint32_t cpu, uint32_t mask);
uint32_t dsu_get_ahb_filter_mask(uint32_t cpu);

void dsu_ahb_bp_set(uint32_t cpu, uint32_t bp, uint32_t addr, uint32_t mask);
void dsu_ahb_bp_clear(uint32_t cpu, uint32_t bp);
void dsu_ahb_bp_get(uint32_t cpu, uint32_t bp, uint32_t *addr, uint32_t *mask);

void dsu_clear_fpu_reg_file(uint32_t cpu);



#endif /* LEON_DSU_H */
