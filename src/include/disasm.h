/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    disasm.h
 *
 * @brief SPARC V8 instruction disassembler
 *
 * The instruction decoder shared by the console verbs that print
 * disassembly: it renders one 32-bit SPARC V8 instruction as a single
 * line of mnemonic and operand text for the disassembly output.
 */

#ifndef UVIEMON_DISASM_H
#define UVIEMON_DISASM_H

#include <stddef.h>
#include <stdint.h>


#define DISASM_STRING_MAX	48

/**
 * @brief disassemble one SPARC V8 instruction
 * @param word: the instruction word
 * @param address: the address of the instruction
 * @param buffer: the output buffer
 * @param size: the size of the output buffer
 */

void disasm_string(uint32_t word, uint32_t address, char *buffer, size_t size);

/**
 * @brief disassemble one LEON-REX instruction
 * @param h0: the first halfword
 * @param h1: the second halfword
 * @param h2: the third halfword
 * @param address: the address of the instruction
 * @param buffer: the output buffer
 * @param size: the size of the output buffer
 * @return the length of the instruction in bytes
 */

int disasm_rex(uint32_t h0, uint32_t h1, uint32_t h2, uint32_t address, char *buffer, size_t size);

#endif /* UVIEMON_DISASM_H */
