/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    leon_dsu.c
 * @ingroup leon_dsu
 * @author Armin Luntzer (armin.luntzer@univie.ac.at),
 * @date   February, 2016
 *
 * @defgroup leon_dsu GR712RC DSU interface
 *
 * @brief Access to the DSU of the GR712RC (LEON3FT) and GR740 (LEON4) (and possibly others)
 *
 *
 * ## Overview
 *
 * This component implements access to the debug support unit of the GR712RC
 * (LEON3FT) and GR740 (LEON4) processors.
 *
 * ## Mode of Operation
 *
 * @see _GR712RC user manual v2.17 chapters 9 and 10_ for information on
 *      the DSU and the JTAG debug interface
 *
 * ## Error Handling
 *
 * None
 *
 * ## Notes
 *
 * - functionality is added as needed
 *
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <address_map.h>
#include <leon_dsu.h>
#include <target.h>


/*
 * calculate address of output register %on for a window
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the output register %on
 * cwp: the index of the register window
 *
 * return: 0 if error, otherwise address of register
 */

static uint32_t dsu_get_output_reg_addr(uint32_t cpu, uint32_t n, uint32_t cwp)
{
	if (cwp > NWINDOWS) {
		printf("DSU error: ERR_DSU_CWP_INVALID\n");
		return 0;
	}

	return (DSU_BASE(cpu) + DSU_IU_REG + (((cwp * 64) + 32 + (n * 4)) % (NWINDOWS * 64)));
}


/*
 * calculate address of local register %ln for a window
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the local register %ln
 * cwp: the index of the register window
 *
 * return: 0 if error, otherwise address of register
 */

static uint32_t dsu_get_local_reg_addr(uint32_t cpu, uint32_t n, uint32_t cwp)
{
	if (cwp > NWINDOWS) {
		printf("DSU error: ERR_DSU_CWP_INVALID\n");
		return 0;
	}

	return (DSU_BASE(cpu) + DSU_IU_REG + (((cwp * 64) + 64 + (n * 4)) % (NWINDOWS * 64)));
}


/*
 * calculate address of input register %in for a window
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the input register %in
 * cwp: the index of the register window
 *
 * return: 0 if error, otherwise address of register
 */

static uint32_t dsu_get_input_reg_addr(uint32_t cpu, uint32_t n, uint32_t cwp)
{
	if (cwp > NWINDOWS) {
		printf("DSU error: ERR_DSU_CWP_INVALID\n");
		return 0;
	}

	return (DSU_BASE(cpu) + DSU_IU_REG + (((cwp * 64) + 96 + (n * 4)) % (NWINDOWS * 64)));
}


/*
 * calculate address of global register %gn
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the global register %gn
 *
 * return: address of register
 */

static uint32_t dsu_get_global_reg_addr(uint32_t cpu, uint32_t n)
{
	return (DSU_BASE(cpu) + DSU_IU_REG + NWINDOWS * 64 + n * 4);
}


/*
 * calculate address of floating point register %fn
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the floating-point register %fn
 *
 * return: address of register
 */

__attribute__((unused))
static uint32_t dsu_get_fpu_reg_addr(uint32_t cpu, uint32_t n)
{
	return (DSU_BASE(cpu) + DSU_FPU_REG + n * 4);
}


/*
 * copy raw trace dwords into line-structured output
 *
 * buffer: the buffer to fill
 * data: the raw trace dwords
 * dwords: the number of dwords to copy
 * line_ptr: the current output line index
 */

static void dsu_instr_trace_fill(struct instr_trace_buffer_line *buffer,
				 const uint32_t *data, uint32_t dwords,
				 uint32_t *line_ptr)
{
	size_t i;


	for (i = 0; i < dwords; i += 4) {
		buffer[(*line_ptr)].field[0] = data[i + 0];
		buffer[(*line_ptr)].field[1] = data[i + 1];
		buffer[(*line_ptr)].field[2] = data[i + 2];
		buffer[(*line_ptr)].field[3] = data[i + 3];
		(*line_ptr)++;
	}
}


/*
 * get content of the global register %gn
 * see GR712RC-UM v2.17 ch. 9.5
 *
 * cpu: the cpu number
 * n: the index of the global register %gn
 *
 * return: content of register
 */

/*uint32_t dsu_get_global_reg(uint32_t cpu, uint32_t n)
{
	return ioread32((uint32_t)dsu_get_global_reg_addr(cpu, n));
}
 */

/*
 * set bits in the DSU control register
 *
 * cpu: the cpu number
 * flags: the bitmask to set
 */

static void dsu_set_dsu_ctrl(uint32_t cpu, uint32_t flags)
{
	uint32_t tmp;


	tmp = ioread32((uint32_t)(DSU_BASE(cpu)));
	tmp |= flags;
	iowrite32((uint32_t)(DSU_BASE(cpu)), tmp);
}


/*
 * clear bits in the DSU control register
 *
 * cpu: the cpu number
 * flags: the bitmask of flags to clear
 */

static void dsu_clear_dsu_ctrl(uint32_t cpu, uint32_t flags)
{
	uint32_t tmp;


	tmp = ioread32((uint32_t)(DSU_BASE(cpu)));
	tmp &= ~flags;
	iowrite32((uint32_t)(DSU_BASE(cpu)), tmp);
}


/**
 * @brief get the base address of a CPU's DSU window
 *
 * @param cpu   the cpu number
 *
 * @return the first address of the CPU's DSU window
 */

uint32_t dsu_get_base(uint32_t cpu)
{
	uint32_t base;


	base = soc_target_get(target_get_connected_cpu_type()).dsu_ctrl;

	return base + DSU_OFFSET_CPU(cpu);
}


/**
 * @brief get the DSU control register
 *
 * @param cpu   the cpu number
 *
 * @return the contents of the DSU control register
 */

uint32_t dsu_get_dsu_ctrl(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu)));
}


/**
 * @brief clear the Integer Units register file
 *
 * @param cpu the cpu number
 */

void dsu_clear_iu_reg_file(uint32_t cpu)
{
	uint32_t i;

	/* (NWINDOWS * (%ln + %ion) + %gn) * 4 bytes */
	const uint32_t iu_reg_size = (NWINDOWS * (8 + 8) + 8) * 4;


	for (i = 0; i < iu_reg_size; i += 4)
		iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_IU_REG + i), 0x0);
}


/**
 * @brief enable forcing processor to enter debug mode if any other processor
 *        in the system enters debug mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.3
 */

void dsu_set_force_enter_debug_mode(uint32_t cpu)
{
	uint32_t tmp;


	/* enter_debug is the lower 16 bits of the mode mask register */
	tmp = ioread32(DSU_BASE(0) + DSU_MODE_MASK);
	tmp |= (1 << cpu);
	iowrite32(DSU_BASE(0) + DSU_MODE_MASK, tmp);
}


/**
 * @brief disable forcing processor to enter debug mode if any other processor
 *        in the system enters debug mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.3
 */

void dsu_clear_force_enter_debug_mode(uint32_t cpu)
{
	uint32_t tmp;


	/* enter_debug is the lower 16 bits of the mode mask register */
	tmp = ioread32(DSU_BASE(0) + DSU_MODE_MASK);
	tmp &= ~(1 << cpu);
	iowrite32(DSU_BASE(0) + DSU_MODE_MASK, tmp);
}


/**
 * @brief do not allow a processor to force other processors into debug mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.3
 */

void dsu_set_noforce_debug_mode(uint32_t cpu)
{
	uint32_t tmp;


	/* debug_mode is the upper 16 bits of the mode mask register */
	tmp = ioread32(DSU_BASE(0) + DSU_MODE_MASK);
	tmp |= (1 << cpu) << 16;
	iowrite32(DSU_BASE(0) + DSU_MODE_MASK, tmp);
}


/**
 * @brief allow a processor to force other processors into debug mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.3
 */

void dsu_clear_noforce_debug_mode(uint32_t cpu)
{
	uint32_t tmp;


	/* debug_mode is the upper 16 bits of the mode mask register */
	tmp = ioread32(DSU_BASE(0) + DSU_MODE_MASK);
	tmp &= ~((1 << cpu) << 16);
	iowrite32(DSU_BASE(0) + DSU_MODE_MASK, tmp);
}


/**
 * @brief force a processors into debug mode if Break on Watchpoint (BW) bit
 *        in DSU control register is set
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.2
 */

void dsu_set_force_debug_on_watchpoint(uint32_t cpu)
{
	uint32_t tmp;


	/* break_now is the lower 16 bits of the break/step register */
	tmp = ioread32(DSU_BASE(0) + DSU_BREAK_STEP);
	tmp |= (1 << cpu);
	iowrite32(DSU_BASE(0) + DSU_BREAK_STEP, tmp);
}


/**
 * @brief clear forcing debug mode if Break on
 *	  Watchpoint (BW) bit in the DSU control register is set;
 *	  resumes processor execution if in debug mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.2
 */

void dsu_clear_force_debug_on_watchpoint(uint32_t cpu)
{
	uint32_t tmp;


	/* break_now is the lower 16 bits of the break/step register */
	tmp = ioread32(DSU_BASE(0) + DSU_BREAK_STEP);
	tmp &= ~(1 << cpu);
	iowrite32(DSU_BASE(0) + DSU_BREAK_STEP, tmp);
}


/**
 * @brief get the DSU break and single step register
 *
 * the break-now bits of every processor are the lower 16 bits; the
 * register is mapped only in the cpu 0 DSU map
 *
 * @param cpu the cpu number
 *
 * @return the contents of the DSU break and single step register
 *
 * @see GR712RC-UM v2.17 ch. 9.6.2
 */

uint32_t dsu_get_break_step(uint32_t cpu)
{
	(void)cpu;

	return ioread32(DSU_BASE(0) + DSU_BREAK_STEP);
}


/**
 * @brief check if cpu is in error mode
 *
 * @param cpu the cpu number
 * @return 1 if processor in error mode, else 0
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

uint32_t dsu_get_cpu_in_error_mode(uint32_t cpu)
{
	return ((dsu_get_dsu_ctrl(cpu) & DSU_CTRL_PE) >> 9) & 1;
}


/**
 * @brief clear debug and halt flag of processor
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_error_mode(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_PE);
}


/**
 * @brief read out the DSU trap register
 *
 * @param cpu the cpu number
 *
 * @return trap register content
 *
 * @see GR712RC-UM v2.17 ch. 9.6.4
 */

uint32_t dsu_get_reg_trap(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_REG_TRAP);
}


/**
 * @brief get input register of current window pointer
 *
 * @param cpu the cpu number
 *
 * @param buffer point to array where values will be written
 */

void dsu_get_input_reg(uint32_t cpu, uint32_t *buffer)
{
	uint32_t cwp;
	uint32_t psr_reg;


	psr_reg = dsu_get_reg_psr(cpu);
	cwp = psr_reg & 0x1F;

	ioread32_buffer(DSU_REG_IN(cpu, cwp), buffer, 8);
}


/**
 * @brief get local register of current window pointer
 *
 * @param cpu the cpu number
 *
 * @param buffer pointer to array where values will be written
 */

void dsu_get_local_reg(uint32_t cpu, uint32_t *buffer)
{
	uint32_t cwp;
	uint32_t psr_reg;


	psr_reg = dsu_get_reg_psr(cpu);
	cwp = psr_reg & 0x1F;

	ioread32_buffer(DSU_REG_LOCAL(cpu, cwp), buffer, 8);
}


/**
 * @brief get output register of current window pointer
 *
 * @param cpu the cpu number
 *
 * @param buffer point to array where values will be written
 */

void dsu_get_output_reg(uint32_t cpu, uint32_t *buffer)
{
	uint32_t cwp;
	uint32_t psr_reg;


	psr_reg = dsu_get_reg_psr(cpu);
	cwp = psr_reg & 0x1F;

	ioread32_buffer(DSU_REG_OUT(cpu, cwp), buffer, 8);
}


/**
 * @brief get gloabl register
 *
 * @param cpu the cpu number
 *
 * @param buffer point to array where values will be written
 */

void dsu_get_global_reg(uint32_t cpu, uint32_t *buffer)
{
	ioread32_buffer(DSU_REG_GLOBAL(cpu), buffer, 8);
}


/**
 * @brief all local register of a specific window
 *
 * @param cpu the cpu number
 * @param winndow the window from where the registers are returned
 * @param the buffer to write the results to, needs to have enough space allocated
 */

void dsu_get_local_reg_window(uint32_t cpu, uint32_t window, uint32_t *buffer)
{
	ioread32_buffer(DSU_REG_LOCAL(cpu, window), buffer, 8);
}


/**
 * @brief all input register of a specific window
 *
 * @param cpu the cpu number
 * @param winndow the window from where the registers are returned
 * @param the buffer to write the results to, needs to have enough space allocated
 */

void dsu_get_input_reg_window(uint32_t cpu, uint32_t window, uint32_t *buffer)
{
	ioread32_buffer(DSU_REG_IN(cpu, window), buffer, 8);
}


/**
 * @brief all output register of a specific window
 *
 * @param cpu the cpu number
 * @param winndow the window from where the registers are returned
 * @param the buffer to write the results to, needs to have enough space allocated
 */

void dsu_get_output_reg_window(uint32_t cpu, uint32_t window, uint32_t *buffer)
{
	ioread32_buffer(DSU_REG_OUT(cpu, window), buffer, 8);
}


/**
 * @brief get a single local register of a specific window
 *
 * @param cpu the cpu number
 * @param cwp the window from which the register value is retrieved
 * @param reg_num the register number to be retrieved
 */

uint32_t dsu_get_local_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num)
{
	return ioread32(dsu_get_local_reg_addr(cpu, reg_num, cwp));
}


/**
 * @brief get a single input register of a specific window
 *
 * @param cpu the cpu number
 * @param cwp the window from which the register value is retrieved
 * @param reg_num the register number to be retrieved
 */

uint32_t dsu_get_input_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num)
{
	return ioread32(dsu_get_input_reg_addr(cpu, reg_num, cwp));
}


/**
 * @brief get a output local register of a specific window
 *
 * @param cpu the cpu number
 * @param cwp the window from which the register value is retrieved
 * @param reg_num the register number to be retrieved
 */

uint32_t dsu_get_output_reg_single(uint32_t cpu, uint32_t cwp, uint32_t reg_num)
{
	return ioread32(dsu_get_output_reg_addr(cpu, reg_num, cwp));
}


/**
 * @brief get a single global register value
 *
 * @param cpu the cpu number
 * @param reg_num the register number to be retrieved
 */

uint32_t dsu_get_global_reg_single(uint32_t cpu, uint32_t reg_num)
{
	return ioread32(dsu_get_global_reg_addr(cpu, reg_num));
}


/**
 * @brief get a floating point register value
 *
 * @param cpu the cpu number
 * @param reg_num the register number to be retrieved
 *
 * @return union of the register as uint32_t and float
 */

union float_value dsu_get_float_reg(uint32_t cpu, uint32_t reg_num)
{
	union float_value val;


	val.u = 0;

	if (reg_num > 31)
		return val;

	val.u = ioread32(DSU_BASE(cpu) + DSU_FPU_REG + reg_num * 4);
	return val;
}


/**
 * @brief get a double point register value
 *
 * @param cpu the cpu number
 * @param reg_num the register number to be retrieved
 *
 * @return union of the register as uint64_t and double
 */

union double_value dsu_get_double_reg(uint32_t cpu, uint32_t reg_num)
{
	uint32_t address;

	union double_value val;


	address = DSU_BASE(cpu) + DSU_FPU_REG + 32 * 4 + reg_num * 8;

	val.u = 0;

	if (reg_num > 15)
		return val;

	val.u = (uint64_t)ioread32(address);
	val.u = val.u << 32;
	val.u += (uint64_t)ioread32(address + 4);

	return val;
}


/**
 * @brief check if cpu is in debug mode
 *
 * @param cpu the cpu number
 *
 * @return 1 if processor in debug mode, else 0
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

uint32_t dsu_get_cpu_in_debug_mode(uint32_t cpu)
{
	return ((dsu_get_dsu_ctrl(cpu) & DSU_CTRL_DM) >> 6) & 1;
}


/**
 * @brief force a processor into debug mode
 *
 * Set break-on-watchpoint and the break-now bit of the requested processor
 * and wait for the debug-mode status. A running core ignores the DSU
 * register writes, so this must run before its registers are touched.
 *
 * @param cpu the cpu number
 *
 * @return true if the processor is in debug mode
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1 and 9.6.2
 */

bool dsu_force_debug_mode(uint32_t cpu)
{
	int i;


	dsu_set_cpu_break_on_iu_watchpoint(cpu);
	dsu_set_force_debug_on_watchpoint(cpu);

	for (i = 0; i < 100 && !dsu_get_cpu_in_debug_mode(cpu); i++)
		usleep(1000);

	return dsu_get_cpu_in_debug_mode(cpu) != 0;
}


/**
 * @brief check if cpu is in halt mode
 *
 * @param cpu the cpu number
 *
 * @return 1 if processor in halt mode, else 0
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

uint32_t dsu_get_cpu_in_halt_mode(uint32_t cpu)
{
	return ((dsu_get_dsu_ctrl(cpu) & DSU_CTRL_HL) >> 10) & 1;
}


/**
 * @brief clear cpu halt mode and resume core
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_halt_mode(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_HL);
}


/**
 * @brief  put cpu in halt mode
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_halt_mode(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_HL);
}


/**
 * @brief  wake up a cpu core
 *
 * @param cpu the cpu number
 */

void dsu_set_cpu_wake_up(uint32_t cpu)
{
	uint32_t tmp;


	tmp = ioread32((uint32_t)soc_target_get(target_get_connected_cpu_type()).wake_state);
	tmp |= 1 << cpu;
	iowrite32((uint32_t)soc_target_get(target_get_connected_cpu_type()).wake_state, tmp);
}


/**
 * @brief  get status of a cpu core
 *
 * @param cpu the cpu number
 *
 * @return 1 = power down, 0 = running
 */

uint32_t dsu_get_cpu_state(uint32_t cpu)
{
	return (ioread32((uint32_t)soc_target_get(target_get_connected_cpu_type()).wake_state)
		>> cpu) & 1;
}


/**
 * @brief  enable debug mode on error
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_debug_on_error(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_BE);
}


/**
 * @brief  disable debug mode on error
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_debug_on_error(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_BE);
}


/**
 * @brief  enable instruction tracing for a cpu
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_trace(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_TE);
}


/**
 * @brief  disable instruction tracing for a cpu
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_trace(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_TE);
}


/**
 * @brief  enable debug mode on IU watchpoint
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_break_on_iu_watchpoint(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_BW);
}


/**
 * @brief  disable debug mode on IU watchpoint
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_break_on_iu_watchpoint(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_BW);
}


/**
 * @brief  enable debug mode on breakpoint instruction (ta 1)
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_break_on_breakpoint(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_BS);
}


/**
 * @brief  disable debug mode on breakpoint instruction
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_break_on_breakpoint(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_BS);
}


/**
 * @brief  enable debug mode on trap
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_break_on_trap(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_BX);
}


/**
 * @brief  disable debug mode on trap
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_break_on_trap(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_BX);
}


/**
 * @brief  enable debug mode on error trap (all except:
 *         (priviledged_instruction, fpu_disabled, window_overflow,
 *         window_underflow, asynchronous_interrupt, ticc_trap)
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_set_cpu_break_on_error_trap(uint32_t cpu)
{
	dsu_set_dsu_ctrl(cpu, DSU_CTRL_BZ);
}


/**
 * @brief  disable debug mode on error trap (all except:
 *         (priviledged_instruction, fpu_disabled, window_overflow,
 *         window_underflow, asynchronous_interrupt, ticc_trap)
 *
 * @param cpu the cpu number
 *
 * @see GR712RC-UM v2.17 ch. 9.6.1
 */

void dsu_clear_cpu_break_on_error_trap(uint32_t cpu)
{
	dsu_clear_dsu_ctrl(cpu, DSU_CTRL_BZ);
}


/**
 * @brief  get %y register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %y register
 */

uint32_t dsu_get_reg_y(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_Y));
}


/**
 * @brief  set %y register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_y(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_Y), val);
}


/**
 * @brief  get %psr register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %psr register
 */

uint32_t dsu_get_reg_psr(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_PSR));
}


/**
 * @brief  set %psr register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_psr(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_PSR), val);
}


/**
 * @brief  get %asr16 register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %asr16 register
 */

uint32_t dsu_get_reg_asr16(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_ASR16));
}


/**
 * @brief  get %asr17 register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %asr17 register
 */

uint32_t dsu_get_reg_asr17(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_ASR17));
}


/**
 * @brief  get an ASR16-31 register of cpu
 *
 * @param cpu     the cpu number
 * @param reg_num the ASR number, 16 to 31
 *
 * @return contents of the ASR register, or 0 for an out-of-range number
 */

uint32_t dsu_get_reg_asr(uint32_t cpu, uint32_t reg_num)
{
	if (reg_num < 16 || reg_num > 31)
		return 0;

	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_ASR16 + (reg_num - 16) * 4));
}


/**
 * @brief  get %wim register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %wim register
 */

uint32_t dsu_get_reg_wim(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_WIM));
}


/**
 * @brief  set %wim register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_wim(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_WIM), val);
}


/**
 * @brief  get %tbr register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %tbr register
 */

uint32_t dsu_get_reg_tbr(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_TBR));
}


/**
 * @brief  set %tbr register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_tbr(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_TBR), val);
}


/**
 * @brief  get %pc register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %pc register
 */

uint32_t dsu_get_reg_pc(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_PC));
}


/**
 * @brief  set %npc register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_pc(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_PC), val);
}


/**
 * @brief  get %npc register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %npc register
 */

uint32_t dsu_get_reg_npc(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_NPC));
}


/**
 * @brief  set %npc register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_npc(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_NPC), val);
}


/**
 * @brief  get %fsr register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %fsr register
 */

uint32_t dsu_get_reg_fsr(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_FSR));
}


/**
 * @brief  set %fsr register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_fsr(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_FSR), val);
}


/**
 * @brief  get %cpsr register of cpu
 *
 * @param cpu the cpu number
 *
 * @return contents of the %cpsr register
 */

uint32_t dsu_get_reg_cpsr(uint32_t cpu)
{
	return ioread32((uint32_t)(DSU_BASE(cpu) + DSU_REG_CPSR));
}


/**
 * @brief  set %cpsr register of cpu
 *
 * @param cpu the cpu number
 * @param val the value to set
 */

void dsu_set_reg_cpsr(uint32_t cpu, uint32_t val)
{
	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_CPSR), val);
}


/**
 * @brief  set stack pointer register (%o6) in a window of a cpu
 *
 * @param cpu the cpu number
 * @param cwp the window number
 * @param val the value to set
 */

void dsu_set_reg_sp(uint32_t cpu, uint32_t cwp, uint32_t val)
{
	uint32_t reg;


	reg = dsu_get_output_reg_addr(cpu, 6, cwp);
	if (reg)
		iowrite32((uint32_t)reg, val);
}


/**
 * @brief  get stack pointer register (%o6) in a window of a cpu
 *
 * @param cpu the cpu number
 * @param cwp the window number
 * @return the value of the stack pointer register or 0 if window/cpu is invalid
 */

uint32_t dsu_get_reg_sp(uint32_t cpu, uint32_t cwp)
{
	uint32_t reg;


	reg = dsu_get_output_reg_addr(cpu, 6, cwp);
	if (reg)
		return ioread32((uint32_t)reg);

	return 0;
}


/**
 * @brief  set frame pointer register (%i6) in a window of a cpu
 *
 * @param cpu the cpu number
 * @param cwp the window number
 * @param val the value to set
 */

void dsu_set_reg_fp(uint32_t cpu, uint32_t cwp, uint32_t val)
{
	uint32_t reg;


	reg = dsu_get_input_reg_addr(cpu, 6, cwp);
	if (reg)
		iowrite32((uint32_t)reg, val);
}


/**
 * @brief  set an ASR16-31 register of cpu
 *
 * @param cpu     the cpu number
 * @param reg_num the ASR number, 16 to 31
 * @param val     the value to write
 */

void dsu_set_reg_asr(uint32_t cpu, uint32_t reg_num, uint32_t val)
{
	if (reg_num < 16 || reg_num > 31)
		return;

	iowrite32((uint32_t)(DSU_BASE(cpu) + DSU_REG_ASR16 + (reg_num - 16) * 4), val);
}


/**
 * @brief  get frame pointer register (%i6) in a window of a cpu
 *
 * @param cpu the cpu number
 * @param cwp the window number
 */

uint32_t dsu_get_reg_fp(uint32_t cpu, uint32_t cwp)
{
	uint32_t reg;


	reg = dsu_get_input_reg_addr(cpu, 6, cwp);
	if (reg)
		return ioread32((uint32_t)reg);

	return 0;
}


/**
 * @brief get the number of lines of the instruction trace buffer
 *
 * @return the line count of the instruction trace buffer of the connected cpu
 *
 * @see GR712RC-UM v2.17 ch. 9.4, GR740-UM-DS ch. 6.2.11
 */

uint32_t dsu_get_instr_trace_buf_lines(void)
{
	if (target_get_connected_cpu_type() == GR740)
		return DSU_INST_TRCE_BUF_LINES_GR740;

	return DSU_INST_TRCE_BUF_LINES;
}


/**
 * @brief get the geometry of the data cache of the connected cpu
 *
 * @param geometry the geometry to fill
 *
 * @see GR712RC-UM v2.17 ch. 4.1, GR740-UM-DS ch. 6.1.2
 */

void dsu_get_dcache_geometry(struct l1_cache_geometry *geometry)
{
	geometry->ways      = L1_CACHE_WAYS;

	if (target_get_connected_cpu_type() == GR740) {
		geometry->sets      = L1_DCACHE_SETS_GR740;
		geometry->line_size = L1_DCACHE_LINE_SIZE_GR740;
		return;
	}

	geometry->sets      = L1_DCACHE_SETS_GR712RC;
	geometry->line_size = L1_DCACHE_LINE_SIZE_GR712RC;
}


/**
 * @brief get the geometry of the instruction cache of the connected cpu
 *
 * @param geometry the geometry to fill
 *
 * @see GR712RC-UM v2.17 ch. 4.1, GR740-UM-DS ch. 6.1.2
 */

void dsu_get_icache_geometry(struct l1_cache_geometry *geometry)
{
	geometry->ways      = L1_CACHE_WAYS;
	geometry->sets      = L1_ICACHE_SETS;
	geometry->line_size = L1_ICACHE_LINE_SIZE;
}


/**
 * @brief get the last line_count lines from the instruction trace buffer
 *
 * @param cpu the cpu number
 * @param buffer the buffer to write the lines to
 * @param line_count the number of lines to read (instructions can be multiple lines)
 * @param line_start the number of lines to skip when going backwards
 */

void dsu_get_instr_trace_buffer(uint32_t cpu,
				struct instr_trace_buffer_line *buffer,
				uint32_t line_count,
				uint32_t line_start)
{
	uint32_t buf_size;
	uint32_t line_ptr;
	uint32_t buf_lines;
	uint32_t read_size;
	uint32_t inst_pointer;
	uint32_t offset_start;
	uint32_t remaining_size;
	uint32_t first_line_to_read;
	uint32_t inst_trce_ctrl_reg;

	uint32_t *data;


	buf_lines = dsu_get_instr_trace_buf_lines();
	buf_size = buf_lines * DSU_INST_TRCE_BUF_LINE_SIZE;

	data = malloc(DSU_INST_TRCE_BUF_LINE_SIZE * line_count);

	inst_trce_ctrl_reg = ioread32((uint32_t)DSU_BASE(cpu) + DSU_INST_TRCE_CTRL);
	inst_pointer = inst_trce_ctrl_reg & 0xFFFF;

	/* inst_pointer points next line that will be written
	 * ignore line_start lines
	 * go back line_count lines to read them
	 * this can very likely overflow, that is the reason for the modulo operation
	 */
	first_line_to_read = inst_pointer - line_start - line_count;
	offset_start = (first_line_to_read * DSU_INST_TRCE_BUF_LINE_SIZE) % buf_size;

	line_ptr = 0;

	/* if an overflow in the instruction trace would occur read only until the
	 * end of the buffer in the first step
	 */
	if (offset_start + line_count * DSU_INST_TRCE_BUF_LINE_SIZE > buf_size)
		read_size = buf_size - offset_start;
	else
		read_size = line_count * DSU_INST_TRCE_BUF_LINE_SIZE;

	/* read size in dwords */
	ioread32_buffer(DSU_BASE(cpu) + DSU_INST_TRCE_BUF_START + offset_start,
			data, read_size / 4);

	dsu_instr_trace_fill(buffer, data, read_size / 4, &line_ptr);

	/* read remaining data in case of an overflow in the circular instruction trace buffer */
	remaining_size = line_count * DSU_INST_TRCE_BUF_LINE_SIZE - read_size;
	if (remaining_size > 0) {
		ioread32_buffer(DSU_BASE(cpu) + DSU_INST_TRCE_BUF_START, data, remaining_size / 4);

		dsu_instr_trace_fill(buffer, data, remaining_size / 4, &line_ptr);
	}

	free(data);
}


/**
 * @brief set a local register value
 *
 * @param cpu the cpu number
 * @param cwp the window of the register to set
 * @param reg_num the register number to be set
 * @param value the value to set the register to
 */

void dsu_set_local_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value)
{
	uint32_t address;


	address = dsu_get_local_reg_addr(cpu, reg_num, cwp);

	iowrite32(address, value);
}


/**
 * @brief set a input register value
 *
 * @param cpu the cpu number
 * @param cwp the window of the register to set
 * @param reg_num the register number to be set
 * @param value the value to set the register to
 */

void dsu_set_input_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value)
{
	uint32_t address;


	address = dsu_get_input_reg_addr(cpu, reg_num, cwp);

	iowrite32(address, value);
}


/**
 * @brief set a output register value
 *
 * @param cpu the cpu number
 * @param cwp the window of the register to set
 * @param reg_num the register number to be set
 * @param value the value to set the register to
 */

void dsu_set_output_reg(uint32_t cpu, uint32_t cwp, uint32_t reg_num, uint32_t value)
{
	uint32_t address;


	address = dsu_get_output_reg_addr(cpu, reg_num, cwp);

	iowrite32(address, value);
}


/**
 * @brief set a global register value
 *
 * @param cpu the cpu number
 * @param reg_num the register number to be set
 * @param value the value to set the register to
 */

void dsu_set_global_reg(uint32_t cpu, uint32_t reg_num, uint32_t value)
{
	uint32_t address;


	address = dsu_get_global_reg_addr(cpu, reg_num);

	iowrite32(address, value);
}


/**
 * @brief set a float register
 *
 * @param cpu the cpu number
 * @param reg_num the register number to set
 * @param value the value to set the register to as union of float and uint32_t
 */

void dsu_set_float_reg(uint32_t cpu, uint32_t reg_num, union float_value value)
{
	uint32_t address;


	address = DSU_BASE(cpu) + DSU_FPU_REG + reg_num * 4;

	if (reg_num > 31)
		return;

	iowrite32(address, value.u);
}


/**
 * @brief set a double register
 *
 * @param cpu the cpu number
 * @param reg_num the register number to set
 * @param value the value to set the register to as union of double and uint64_t
 */

void dsu_set_double_reg(uint32_t cpu, uint32_t reg_num, union double_value value)
{
	uint32_t address;


	address = DSU_BASE(cpu) + DSU_FPU_REG + 32 * 4 + reg_num * 8;

	if (reg_num > 15)
		return;

	iowrite32(address, (uint32_t)(value.u >> 32));
	iowrite32(address + 4, (uint32_t)(value.u & 0xFFFFFFFF));
}


/**
 * @brief set the DSU diagnostic access register; selects the ASI used by
 *        the diagnostic access window
 *
 * @param cpu the cpu number
 * @param asi the ASI number to access
 *
 * @see GR712RC-UM v2.17 ch. 9.5
 */

void dsu_set_asi_reg(uint32_t cpu, uint32_t asi)
{
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_ASI_REG, asi);
}


/**
 * @brief get the DSU diagnostic access register
 *
 * @param cpu the cpu number
 *
 * @return the programmed ASI number
 *
 * @see GR712RC-UM v2.17 ch. 9.5
 */

uint32_t dsu_get_asi_reg(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_ASI_REG);
}


/**
 * @brief read a word through the DSU diagnostic access window with the
 *        ASI programmed in the diagnostic access register
 *
 * the address is an offset within the selected ASI, not a system address
 *
 * @param cpu  the cpu number
 * @param addr the diagnostic access address
 *
 * @return the word read from the alternate space
 *
 * @see GR712RC-UM v2.17 ch. 9.5
 */

uint32_t dsu_asi_read(uint32_t cpu, uint32_t addr)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_ASI_ACCESS + addr);
}


/**
 * @brief write a word through the DSU diagnostic access window with the
 *        ASI programmed in the diagnostic access register
 *
 * the address is an offset within the selected ASI, not a system address
 *
 * @param cpu  the cpu number
 * @param addr the diagnostic access address
 * @param data the word to write
 *
 * @see GR712RC-UM v2.17 ch. 9.5
 */

void dsu_asi_write(uint32_t cpu, uint32_t addr, uint32_t data)
{
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_ASI_ACCESS + addr, data);
}


/**
 * @brief set the AHB trace control register
 *
 * @param cpu  the cpu number
 * @param ctrl the register value to write
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_set_ahb_trace_ctrl(uint32_t cpu, uint32_t ctrl)
{
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_TRACE_CTRL, ctrl);
}


/**
 * @brief get the AHB trace control register
 *
 * @param cpu the cpu number
 *
 * @return the contents of the AHB trace control register
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

uint32_t dsu_get_ahb_trace_ctrl(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_TRACE_CTRL);
}


/**
 * @brief get the AHB trace buffer index register
 *
 * @param cpu the cpu number
 *
 * @return the contents of the AHB trace buffer index register
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

uint32_t dsu_get_ahb_trace_idx(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_TRACE_IDX);
}


/**
 * @brief set the AHB trace filter control register
 *
 * @param cpu  the cpu number
 * @param ctrl the register value to write
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_set_ahb_filter_ctrl(uint32_t cpu, uint32_t ctrl)
{
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_FILTER_CTRL, ctrl);
}


/**
 * @brief get the AHB trace filter control register
 *
 * @param cpu the cpu number
 *
 * @return the contents of the AHB trace filter control register
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

uint32_t dsu_get_ahb_filter_ctrl(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_FILTER_CTRL);
}


/**
 * @brief set the AHB trace master/slave filter register
 *
 * @param cpu  the cpu number
 * @param mask the register value to write
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_set_ahb_filter_mask(uint32_t cpu, uint32_t mask)
{
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_FILTER_MASK, mask);
}


/**
 * @brief get the AHB trace master/slave filter register
 *
 * @param cpu the cpu number
 *
 * @return the contents of the AHB trace master/slave filter register
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

uint32_t dsu_get_ahb_filter_mask(uint32_t cpu)
{
	return ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_FILTER_MASK);
}


/**
 * @brief get a single line of the AHB trace buffer
 *
 * @param cpu      the cpu number
 * @param line     the trace buffer line to read, 0 being the oldest line
 * @param line_buf the target line, filled with the dwords of the line
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_get_ahb_trace_line(uint32_t cpu, uint32_t line, struct ahb_trace_buffer_line *line_buf)
{
	uint32_t size;


	if (line >= DSU_AHB_TRCE_BUF_LINES)
		return;

	size = DSU_AHB_TRCE_BUF_LINE_SIZE;

	if (target_get_connected_cpu_type() == GR740)
		size = DSU_AHB_TRCE_BUF_LINE_SIZE_128;

	ioread32_buffer(DSU_BASE(cpu) + DSU_AHB_TRCE_BUF_START + line * size,
			(uint32_t *)line_buf, size / 4);
}


/**
 * @brief program one of the two AHB trace breakpoint registers
 *
 * @param cpu  the cpu number
 * @param bp   the breakpoint number, 1 or 2
 * @param addr the breakpoint address
 * @param mask the breakpoint address mask
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_ahb_bp_set(uint32_t cpu, uint32_t bp, uint32_t addr, uint32_t mask)
{
	if (bp == 1) {
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_1, addr);
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_1, mask);
	} else if (bp == 2) {
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_2, addr);
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_2, mask);
	}
}


/**
 * @brief clear one of the two AHB trace breakpoint registers
 *
 * @param cpu the cpu number
 * @param bp  the breakpoint number, 1 or 2
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_ahb_bp_clear(uint32_t cpu, uint32_t bp)
{
	if (bp == 1) {
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_1, 0);
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_1, 0);
	} else if (bp == 2) {
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_2, 0);
		iowrite32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_2, 0);
	}
}


/**
 * @brief read one of the two AHB trace breakpoint registers
 *
 * @param cpu  the cpu number
 * @param bp   the breakpoint number, 1 or 2
 * @param addr the breakpoint address
 * @param mask the breakpoint address mask
 *
 * @see GR712RC-UM v2.17 ch. 9.3
 */

void dsu_ahb_bp_get(uint32_t cpu, uint32_t bp, uint32_t *addr, uint32_t *mask)
{
	if (bp == 1) {
		(*addr) = ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_1);
		(*mask) = ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_1);
	} else if (bp == 2) {
		(*addr) = ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_BP_ADDR_2);
		(*mask) = ioread32((uint32_t)DSU_BASE(cpu) + DSU_AHB_MASK_2);
	} else {
		(*addr) = 0;
		(*mask) = 0;
	}
}


/**
 * @brief clear the FPU register file
 *
 * @param cpu the cpu number
 */

void dsu_clear_fpu_reg_file(uint32_t cpu)
{
	uint32_t zero[32] = {0};


	iowrite32_buffer(DSU_BASE(cpu) + DSU_FPU_REG, zero, 32);
}
