/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    disasm.c
 *
 * @brief SPARC V8 instruction disassembler
 *
 * The instruction decoder shared by the console verbs that print
 * disassembly: it renders one 32-bit SPARC V8 instruction as a single
 * line of mnemonic and operand text, including its register aliases
 * (mov, clr, cmp, tst, not, ret, retl, call) and its immediate
 * formatting.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <disasm.h>


#define DISASM_REG_COUNT	32

static const char * const disasm_regs[DISASM_REG_COUNT] = {
	"%g0", "%g1", "%g2", "%g3", "%g4", "%g5", "%g6", "%g7",
	"%o0", "%o1", "%o2", "%o3", "%o4", "%o5", "%sp", "%o7",
	"%l0", "%l1", "%l2", "%l3", "%l4", "%l5", "%l6", "%l7",
	"%i0", "%i1", "%i2", "%i3", "%i4", "%i5", "%fp", "%i7",
};

static const char * const disasm_bicc_names[16] = {
	"n", "e", "le", "l", "leu", "cs", "neg", "vs",
	"a", "ne", "g", "ge", "gu", "cc", "pos", "vc",
};

static const char * const disasm_fbfcc_names[16] = {
	"n", "ne", "lg", "ul", "l", "ug", "g", "u",
	"a", "e", "ue", "ge", "uge", "le", "ule", "o",
};

static const char * const disasm_tcc_names[16] = {
	"tn", "te", "tle", "tl", "tleu", "tcs", "tneg", "tvs",
	"ta", "tne", "tg", "tge", "tgu", "tcc", "tpos", "tvc",
};

static const char * const disasm_cb_names[16] = {
	"n", "123", "12", "13", "1", "23", "2", "3",
	"a", "0", "03", "02", "023", "01", "013", "012",
};

static const char * const disasm_rex_primary[32] = {
	"r_retrest", "r_retl", "r_push", "r_pop", "r_neg", "r_not",
	"r_ta", "r_leave", "", "r_getpc", "", "", "", "", "", "",
	"", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
};

static const char * const disasm_rex_group[32] = {
	"r_add", "r_addcc", "r_sub", "r_subcc", "r_and", "r_andcc",
	"", "", "r_or", "r_orcc", "", "", "r_xor", "r_xorcc", "", "",
	"", "", "", "", "r_andn", "r_andncc", "r_sll", "", "r_orn",
	"r_orncc", "r_srl", "", "", "", "", "",
};

static const char * const disasm_rex_ldst[16] = {
	"r_ld", "r_ldf", "r_ldub", "", "r_lduh", "r_lddf", "r_ldd", "",
	"r_st", "r_stf", "r_stb", "", "r_sth", "r_stdf", "r_std", "",
};

static const char * const disasm_rex_special[16] = {
	"r_addcc", "r_set5", "r_masklo", "r_tstbit", "r_setbit", "r_one",
	"r_invbit", "", "", "", "r_clrbit", "r_sll", "", "r_srl", "", "",
};

static const char * const disasm_rex_imm_base[4] = {
	"%fp", "%sp", "%i0", "%o0",
};


struct disasm_buf {
	char *text;
	size_t size;
	size_t length;
};


static int32_t disasm_sext(uint32_t value, uint32_t bits)
{
	uint32_t shift;


	shift = 32 - bits;

	return (int32_t)(value << shift) >> shift;
}


static void disasm_buf_add(struct disasm_buf *buf, const char *text)
{
	size_t length;


	if (buf->length + 1 >= buf->size)
		return;

	length = strlen(text);
	if (length > buf->size - 1 - buf->length)
		length = buf->size - 1 - buf->length;

	memcpy(buf->text + buf->length, text, length);
	buf->length += length;

	buf->text[buf->length] = '\0';
}


static void disasm_buf_printf(struct disasm_buf *buf, const char *format, ...)
{
	int written;

	va_list args;


	if (buf->length + 1 >= buf->size)
		return;

	va_start(args, format);
	written = vsnprintf(buf->text + buf->length, buf->size - buf->length, format, args);
	va_end(args);

	if (written < 0)
		return;

	if ((size_t)written >= buf->size - buf->length)
		buf->length = buf->size - 1;
	else
		buf->length += (size_t)written;
}


static void disasm_imm(struct disasm_buf *buf, int32_t value, bool all_hex)
{
	if (all_hex || value >= 0)
		disasm_buf_printf(buf, "%#x", (uint32_t)value);
	else
		disasm_buf_printf(buf, "%d", value);
}


static void disasm_src(struct disasm_buf *buf, uint32_t rs1, uint32_t rs2,
		       uint32_t i, uint32_t imm, bool all_hex, bool single,
		       bool plus)
{
	int32_t value;

	uint32_t reg;


	if (!i) {
		if (!single && !plus) {
			disasm_buf_printf(buf, "%s, %s", disasm_regs[rs1], disasm_regs[rs2]);
			return;
		}

		reg = rs1;

		if (rs1 == 0) {
			reg = rs2;

			if (rs2 == 0)
				reg = 0;
		} else if (rs2 != 0) {
			if (!plus) {
				disasm_buf_printf(buf, "%s, %s", disasm_regs[rs1], disasm_regs[rs2]);
				return;
			}

			disasm_buf_printf(buf, "%s + ", disasm_regs[rs1]);
			reg = rs2;
		}

		disasm_buf_add(buf, disasm_regs[reg]);
		return;
	}

	value = disasm_sext(imm, 13);

	if (!single && !plus) {
		disasm_buf_add(buf, disasm_regs[rs1]);
	} else {
		if (rs1 == 0) {
			disasm_imm(buf, value, all_hex);
			return;
		}

		if (value == 0) {
			disasm_buf_add(buf, disasm_regs[rs1]);
			return;
		}

		disasm_buf_add(buf, disasm_regs[rs1]);

		if (plus) {
			if (!all_hex && value < 0)
				disasm_buf_printf(buf, " - %d", -value);
			else
				disasm_buf_printf(buf, " + %#x", (uint32_t)value);

			return;
		}
	}

	disasm_buf_add(buf, ", ");
	disasm_imm(buf, value, all_hex);
}


static void disasm_ops3(struct disasm_buf *buf, uint32_t rs1, uint32_t rs2,
			uint32_t rd, uint32_t i, uint32_t imm, bool all_hex,
			bool single)
{
	disasm_src(buf, rs1, rs2, i, imm, all_hex, single, false);
	disasm_buf_printf(buf, ", %s", disasm_regs[rd]);
}


static void disasm_bracket(struct disasm_buf *buf, uint32_t rs1, uint32_t rs2,
			   uint32_t i, uint32_t imm)
{
	disasm_buf_add(buf, "[");
	disasm_src(buf, rs1, rs2, i, imm, false, true, true);
	disasm_buf_add(buf, "]");
}


static const char *disasm_arith_name(uint32_t op3)
{
	switch (op3) {
	case 0x00: return "add";
	case 0x01: return "and";
	case 0x03: return "xor";
	case 0x05: return "andn";
	case 0x06: return "orn";
	case 0x08: return "addx";
	case 0x09: return "swar";
	case 0x0a: return "umul";
	case 0x0b: return "smul";
	case 0x0c: return "subx";
	case 0x0e: return "udiv";
	case 0x0f: return "sdiv";
	case 0x10: return "addcc";
	case 0x11: return "andcc";
	case 0x13: return "xorcc";
	case 0x15: return "andncc";
	case 0x16: return "orncc";
	case 0x17: return "xnorcc";
	case 0x18: return "addxcc";
	case 0x19: return "swarcc";
	case 0x1a: return "umulcc";
	case 0x1b: return "smulcc";
	case 0x1c: return "subxcc";
	case 0x1e: return "udivcc";
	case 0x1f: return "sdivcc";
	case 0x20: return "taddcc";
	case 0x21: return "tsubcc";
	case 0x22: return "taddcctv";
	case 0x23: return "tsubcctv";
	case 0x24: return "mulscc";
	case 0x25: return "sll";
	case 0x26: return "srl";
	case 0x27: return "sra";
	case 0x3e: return "umac";
	case 0x3f: return "smac";
	}

	return NULL;
}


static bool disasm_alu_hex(uint32_t op3)
{
	switch (op3) {
	case 0x01: case 0x03: case 0x05: case 0x06:
	case 0x11: case 0x13: case 0x15: case 0x16: case 0x17:
		return true;
	}

	return false;
}


static const char *disasm_ld_name(uint32_t op3)
{
	switch (op3) {
	case 0x00: return "ld";
	case 0x01: return "ldub";
	case 0x02: return "lduh";
	case 0x03: return "ldd";
	case 0x09: return "ldsb";
	case 0x0a: return "ldsh";
	case 0x0d: return "ldstub";
	case 0x0f: return "swap";
	case 0x10: return "lda";
	case 0x11: return "lduba";
	case 0x12: return "lduha";
	case 0x13: return "ldda";
	case 0x19: return "ldsba";
	case 0x1a: return "ldsha";
	case 0x1d: return "ldstuba";
	case 0x1f: return "swapa";
	}

	return NULL;
}


static const char *disasm_st_name(uint32_t op3)
{
	switch (op3) {
	case 0x04: return "st";
	case 0x05: return "stb";
	case 0x06: return "sth";
	case 0x07: return "std";
	case 0x14: return "sta";
	case 0x15: return "stba";
	case 0x16: return "stha";
	case 0x17: return "stda";
	}

	return NULL;
}


static const char *disasm_clr_name(uint32_t op3)
{
	switch (op3) {
	case 0x04: return "clr";
	case 0x05: return "clrb";
	case 0x06: return "clrh";
	}

	return NULL;
}


static const char *disasm_fp1_1_name(uint32_t opf)
{
	switch (opf) {
	case 0x01: return "fmovs";
	case 0x05: return "fnegs";
	case 0x09: return "fabss";
	case 0x29: return "fsqrts";
	case 0x2a: return "fsqrtd";
	case 0x2b: return "fsqrtq";
	case 0xc4: return "fitos";
	case 0xc6: return "fdtos";
	case 0xc7: return "fqtos";
	case 0xc8: return "fitod";
	case 0xc9: return "fstod";
	case 0xcb: return "fqtod";
	case 0xcc: return "fitoq";
	case 0xcd: return "fstoq";
	case 0xce: return "fdtoq";
	case 0xd1: return "fstoi";
	case 0xd2: return "fdtoi";
	case 0xd3: return "fqtoi";
	}

	return NULL;
}


static const char *disasm_fp1_2_name(uint32_t opf)
{
	switch (opf) {
	case 0x41: return "fadds";
	case 0x42: return "faddd";
	case 0x43: return "faddq";
	case 0x45: return "fsubs";
	case 0x46: return "fsubd";
	case 0x47: return "fsubq";
	case 0x49: return "fmuls";
	case 0x4a: return "fmuld";
	case 0x4b: return "fmulq";
	case 0x4d: return "fdivs";
	case 0x4e: return "fdivd";
	case 0x4f: return "fdivq";
	case 0x69: return "fsmuld";
	case 0x6e: return "fdmulq";
	}

	return NULL;
}


static const char *disasm_fp2_name(uint32_t opf)
{
	switch (opf) {
	case 0x51: return "fcmps";
	case 0x52: return "fcmpd";
	case 0x53: return "fcmpq";
	case 0x55: return "fcmpes";
	case 0x56: return "fcmped";
	case 0x57: return "fcmpeq";
	}

	return NULL;
}


static uint32_t disasm_rex_reg(uint32_t field)
{
	uint32_t index;


	index = field & 7;

	if (field & 8)
		index |= 0x18;

	if (field & 4)
		index |= 0x10;
	else
		index |= 0x08;

	return index;
}


static void disasm_rex_reg_add(struct disasm_buf *buf, uint32_t field)
{
	disasm_buf_add(buf, disasm_regs[disasm_rex_reg(field)]);
}


/**
 * @brief disassemble one SPARC V8 instruction
 * @param word: the instruction word
 * @param address: the address of the instruction
 * @param buffer: the output buffer
 * @param size: the size of the output buffer
 */

void disasm_string(uint32_t word, uint32_t address, char *buffer, size_t size)
{
	int32_t disp;

	uint32_t i;
	uint32_t op;
	uint32_t rd;
	uint32_t imm;
	uint32_t op2;
	uint32_t op3;
	uint32_t opf;
	uint32_t rs1;
	uint32_t rs2;
	uint32_t cond;

	bool single;

	struct disasm_buf buf;

	const char *ann;
	const char *name;
	const char *prefix;

	char spec[12];


	if (size == 0)
		return;

	buffer[0]  = '\0';
	buf.text   = buffer;
	buf.size   = size;
	buf.length = 0;

	op = word >> 30;
	if (op == 1) {
		disp = disasm_sext(word & 0x3FFFFFFF, 30);
		disasm_buf_printf(&buf, "call  0x%08x", address + (uint32_t)disp * 4);
		return;
	}

	if (op == 0) {
		op2 = (word >> 22) & 7;
		if (op2 == 0) {
			disasm_buf_add(&buf, "unimp");
			return;
		}

		if (op2 == 2 || op2 == 6 || op2 == 7) {
			cond = (word >> 25) & 0xf;
			disp = disasm_sext(word & 0x3FFFFF, 22);

			if (op2 == 2) {
				name   = disasm_bicc_names[cond];
				prefix = "b";
			} else if (op2 == 6) {
				name   = disasm_fbfcc_names[cond];
				prefix = "fb";
			} else {
				name   = disasm_cb_names[cond];
				prefix = "cb";
			}

			if (word & 0x20000000)
				ann = ",a";
			else
				ann = "";

			disasm_buf_printf(&buf, "%s%s%s  0x%08x", prefix, name, ann,
					  address + (uint32_t)disp * 4);
			return;
		}

		if (op2 == 4) {
			rd = (word >> 25) & 31;
			if (rd == 0) {
				disasm_buf_add(&buf, "nop");
				return;
			}

			disasm_buf_printf(&buf, "sethi  %%hi(%#x), %s",
					  (word & 0x3FFFFF) << 10, disasm_regs[rd]);
			return;
		}

		disasm_buf_printf(&buf, "unknown opcode: 0x%08x", word);
		return;
	}

	if (op == 2) {
		op3 = (word >> 19) & 0x3f;
		rd  = (word >> 25) & 31;
		i   = (word >> 13) & 1;
		rs1 = (word >> 14) & 31;
		rs2 = word & 31;
		imm = word & 0x1fff;

		if (op3 == 0x00 && i == 0 && (word & 0x1000)) {
			disasm_buf_add(&buf, "addrex  ");
			disasm_ops3(&buf, rs1, rs2, rd, 1, imm, false, false);
			return;
		}

		name = disasm_arith_name(op3);
		if (name) {
			disasm_buf_add(&buf, name);

			if (op3 == 0x0e || op3 == 0x0f)
				disasm_buf_add(&buf, "    ");
			else
				disasm_buf_add(&buf, "  ");

			disasm_ops3(&buf, rs1, rs2, rd, i, imm, disasm_alu_hex(op3), false);
			return;
		}

		if (op3 == 0x02) {
			if (i == 0) {
				if (rs1 == 0) {
					if (rs2 == 0) {
						disasm_buf_printf(&buf, "clr  %s", disasm_regs[rd]);
						return;
					}

					disasm_buf_add(&buf, "mov  ");
					disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, true);
					return;
				}
			} else if (disasm_sext(imm, 13) == 0 || rs1 == 0) {
				disasm_buf_add(&buf, "mov  ");
				disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, true);
				return;
			}

			disasm_buf_add(&buf, "or  ");
			disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, false);
			return;
		}

		if (op3 == 0x12) {
			if (i == 0 && rd == 0) {
				if (rs1 == 0) {
					disasm_buf_printf(&buf, "tst  %s", disasm_regs[rs2]);
					return;
				}

				if (rs2 == 0) {
					disasm_buf_printf(&buf, "tst  %s", disasm_regs[rs1]);
					return;
				}
			}

			disasm_buf_add(&buf, "orcc  ");
			disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, false);
			return;
		}

		if (op3 == 0x07) {
			if (i == 0 && rs2 == 0) {
				if (rs1 == rd) {
					disasm_buf_printf(&buf, "not  %s", disasm_regs[rd]);
					return;
				}

				disasm_buf_add(&buf, "not  ");
				disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, true);
				return;
			}

			disasm_buf_add(&buf, "xnor  ");
			disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, false);
			return;
		}

		if (op3 == 0x04) {
			if (i == 0 && rs1 == 0) {
				if (rs2 == rd) {
					disasm_buf_printf(&buf, "neg  %s", disasm_regs[rd]);
					return;
				}

				disasm_buf_add(&buf, "neg  ");
				disasm_ops3(&buf, rs1, rs2, rd, i, imm, true, true);
				return;
			}

			disasm_buf_add(&buf, "sub  ");
			disasm_ops3(&buf, rs1, rs2, rd, i, imm, false, false);
			return;
		}

		if (op3 == 0x14) {
			if (rd == 0) {
				disasm_buf_add(&buf, "cmp  ");
				disasm_src(&buf, rs1, rs2, i, imm, false, false, false);
				return;
			}

			disasm_buf_add(&buf, "subcc  ");
			disasm_ops3(&buf, rs1, rs2, rd, i, imm, false, false);
			return;
		}

		if (op3 == 0x3b) {
			disasm_buf_add(&buf, "flush  ");
			disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
			return;
		}

		if (op3 == 0x39) {
			disasm_buf_add(&buf, "rett  ");
			disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
			return;
		}

		if (op3 == 0x3a) {
			disasm_buf_printf(&buf, "%s  ", disasm_tcc_names[(word >> 25) & 0xf]);
			disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
			return;
		}

		if (op3 == 0x3c || op3 == 0x3d) {
			if (op3 == 0x3c && i == 0 && (word & 0x1000)) {
				disasm_buf_add(&buf, "saverex  ");
				disasm_ops3(&buf, rs1, rs2, rd, 1, imm, false, false);
				return;
			}

			if (rd == 0) {
				if (op3 == 0x3c)
					disasm_buf_add(&buf, "save  ");
				else
					disasm_buf_add(&buf, "restore  ");

				return;
			}

			if (op3 == 0x3c)
				disasm_buf_add(&buf, "save  ");
			else
				disasm_buf_add(&buf, "restore  ");

			disasm_ops3(&buf, rs1, rs2, rd, i, imm, false, false);
			return;
		}

		if (op3 == 0x38) {
			if (rd == 0) {
				if (i && imm == 8 && rs1 == 31) {
					disasm_buf_add(&buf, "ret  ");
					return;
				}

				if (i && imm == 8 && rs1 == 15) {
					disasm_buf_add(&buf, "retl  ");
					return;
				}

				disasm_buf_add(&buf, "jmp  ");
				disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
				return;
			}

			if (rd == 15) {
				disasm_buf_add(&buf, "call  ");
				disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
				return;
			}

			disasm_buf_add(&buf, "jmpl  ");
			disasm_src(&buf, rs1, rs2, i, imm, false, true, true);
			disasm_buf_printf(&buf, ", %s", disasm_regs[rd]);
			return;
		}

		if (op3 == 0x28) {
			if (rs1 == 0xf && rd == 0) {
				disasm_buf_add(&buf, "stbar");
				return;
			}

			if (rs1 == 0)
				disasm_buf_printf(&buf, "mov  %%y, %s", disasm_regs[rd]);
			else
				disasm_buf_printf(&buf, "mov  %%asr%u, %s", rs1, disasm_regs[rd]);

			return;
		}

		if (op3 == 0x29 || op3 == 0x2a || op3 == 0x2b) {
			if (op3 == 0x29)
				name = "%psr";
			else if (op3 == 0x2a)
				name = "%wim";
			else
				name = "%tbr";

			disasm_buf_printf(&buf, "mov  %s, %s", name, disasm_regs[rd]);
			return;
		}

		if (op3 >= 0x30 && op3 <= 0x33) {
			if (op3 == 0x31)
				snprintf(spec, sizeof(spec), "%%psr");
			else if (op3 == 0x32)
				snprintf(spec, sizeof(spec), "%%wim");
			else if (op3 == 0x33)
				snprintf(spec, sizeof(spec), "%%tbr");
			else if (rd == 0)
				snprintf(spec, sizeof(spec), "%%y");
			else
				snprintf(spec, sizeof(spec), "%%asr%u", rd);

			single = (op3 == 0x31 && rd != 0) || rs1 == 0 || rs2 == 0;

			if (op3 == 0x31 && rd != 0)
				name = "pwr";
			else if (single)
				name = "mov";
			else
				name = "wr";

			disasm_buf_printf(&buf, "%s  ", name);
			disasm_src(&buf, rs1, rs2, i, imm, true, single, false);
			disasm_buf_printf(&buf, ", %s", spec);
			return;
		}

		if (op3 == 0x34) {
			opf = (word >> 5) & 0x1ff;

			name = disasm_fp1_1_name(opf);
			if (name) {
				disasm_buf_printf(&buf, "%s  %%f%u, %%f%u", name, rs2, rd);
				return;
			}

			name = disasm_fp1_2_name(opf);
			if (name) {
				disasm_buf_printf(&buf, "%s  %%f%u, %%f%u, %%f%u",
						  name, rs1, rs2, rd);
				return;
			}

			disasm_buf_printf(&buf, "unknown fpop:  %08x", word);
			return;
		}

		if (op3 == 0x35) {
			opf = (word >> 5) & 0x1ff;

			name = disasm_fp2_name(opf);
			if (name) {
				disasm_buf_printf(&buf, "%s  %%f%u, %%f%u", name, rs1, rs2);
				return;
			}

			disasm_buf_printf(&buf, "unknown fpop:  %08x", word);
			return;
		}

		if (op3 == 0x36 || op3 == 0x37) {
			if (op3 == 0x36)
				opf = 1;
			else
				opf = 2;

			disasm_buf_printf(&buf, "cpop%u  %#x, ", opf, (word >> 5) & 0x1ff);
			disasm_buf_printf(&buf, "%%c%u, %%c%u, %%c%u", rs1, rs2, rd);
			return;
		}

		disasm_buf_printf(&buf, "unknown opcode: 0x%08x", word);
		return;
	}

	op3 = (word >> 19) & 0x3f;
	rd  = (word >> 25) & 31;
	i   = (word >> 13) & 1;
	rs1 = (word >> 14) & 31;
	rs2 = word & 31;
	imm = word & 0x1fff;

	name = disasm_ld_name(op3);
	if (name) {
		disasm_buf_printf(&buf, "%s  ", name);
		disasm_bracket(&buf, rs1, rs2, i, imm);

		if (op3 >= 0x10)
			disasm_buf_printf(&buf, " %#x, %s", (word >> 5) & 0xff, disasm_regs[rd]);
		else
			disasm_buf_printf(&buf, ", %s", disasm_regs[rd]);

		return;
	}

	name = disasm_st_name(op3);
	if (name) {
		if (op3 >= 0x10) {
			disasm_buf_printf(&buf, "%s  %s, ", name, disasm_regs[rd]);
			disasm_bracket(&buf, rs1, rs2, i, imm);
			disasm_buf_printf(&buf, " %#x", (word >> 5) & 0xff);
			return;
		}

		if (rd == 0 && disasm_clr_name(op3)) {
			disasm_buf_printf(&buf, "%s  ", disasm_clr_name(op3));
			disasm_bracket(&buf, rs1, rs2, i, imm);
			return;
		}

		disasm_buf_printf(&buf, "%s  %s, ", name, disasm_regs[rd]);
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x20) {
		disasm_buf_add(&buf, "ld  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_printf(&buf, ", %%f%u", rd);
		return;
	}

	if (op3 == 0x21) {
		disasm_buf_add(&buf, "ld  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_add(&buf, ", %fsr");
		return;
	}

	if (op3 == 0x23) {
		disasm_buf_add(&buf, "ldd  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_printf(&buf, ", %%f%u", rd);
		return;
	}

	if (op3 == 0x24) {
		disasm_buf_printf(&buf, "st  %%f%u, ", rd);
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x25) {
		disasm_buf_add(&buf, "st  %fsr, ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x26) {
		disasm_buf_add(&buf, "std  %fq, ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x27) {
		disasm_buf_printf(&buf, "std  %%f%u, ", rd);
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x30) {
		disasm_buf_add(&buf, "ld  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_printf(&buf, ", %%c%u", rd);
		return;
	}

	if (op3 == 0x31) {
		disasm_buf_add(&buf, "ld  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_add(&buf, ", %csr");
		return;
	}

	if (op3 == 0x33) {
		disasm_buf_add(&buf, "ldd  ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		disasm_buf_printf(&buf, ", %%c%u", rd);
		return;
	}

	if (op3 == 0x34) {
		disasm_buf_printf(&buf, "st  %%c%u, ", rd);
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x35) {
		disasm_buf_add(&buf, "st  %csr, ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x36) {
		disasm_buf_add(&buf, "std  %cq, ");
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x37) {
		disasm_buf_printf(&buf, "std  %%c%u, ", rd);
		disasm_bracket(&buf, rs1, rs2, i, imm);
		return;
	}

	if (op3 == 0x3c) {
		disasm_buf_printf(&buf, "casa  [%s] %#x, %s, %s",
				  disasm_regs[rs1], (word >> 5) & 0xff,
				  disasm_regs[rs2], disasm_regs[rd]);
		return;
	}

	disasm_buf_printf(&buf, "unknown opcode: 0x%08x", word);
}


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

int disasm_rex(uint32_t h0, uint32_t h1, uint32_t h2, uint32_t address, char *buffer, size_t size)
{
	int rex_size;

	int32_t value;

	uint32_t f4;
	uint32_t hi;
	uint32_t op;
	uint32_t dst;
	uint32_t opf;
	uint32_t raw;
	uint32_t src;
	uint32_t tmp;
	uint32_t bit4;
	uint32_t bit9;
	uint32_t cond;
	uint32_t imm5;
	uint32_t word;
	uint32_t index;
	uint32_t target;

	struct disasm_buf buf;

	const char *prefix;
	const char *suffix;

	char text[DISASM_STRING_MAX];


	if (size == 0)
		return 2;

	buffer[0]  = '\0';
	buf.text   = buffer;
	buf.size   = size;
	buf.length = 0;

	op    = h0 >> 14;
	bit9  = (h0 >> 9) & 1;
	bit4  = (h0 >> 4) & 1;
	f4    = (h0 >> 5) & 0xf;
	imm5  = h0 & 0x1f;
	hi    = h0 >> 10;
	value = (int32_t)imm5;

	if (h0 & 0x10)
		value -= 0x20;

	if ((bit9 && op == 0) || op == 1)
		rex_size = 4;
	else if (f4 == 7 && (op == 2 || op == 3))
		rex_size = 4;
	else if (f4 == 0xf && (op == 2 || op == 3))
		rex_size = 6;
	else
		rex_size = 2;

	if (h0 == 0) {
		disasm_buf_add(&buf, "r_nop");
		return rex_size;
	}

	if (op == 0) {
		tmp = (h0 & 0xff) << 1;

		if (!bit9) {
			suffix = "";

			if (tmp & 0x100)
				tmp |= 0xfffffe00;
		} else {
			suffix = ",l";
			tmp = (h1 << 9) | tmp;
			if (tmp & 0x1000000)
				tmp |= 0xfe000000;
		}

		target = tmp + (address & 0xfffffffe);

		if (h0 & 0x100) {
			prefix = "fb";
			cond   = hi & 0xf;
			disasm_buf_printf(&buf, "r_%s%s%s  0x%08x", prefix,
					  disasm_fbfcc_names[cond], suffix, target);
		} else {
			prefix = "b";
			cond   = hi & 0xf;
			disasm_buf_printf(&buf, "r_%s%s%s  0x%08x", prefix,
					  disasm_bicc_names[cond], suffix, target);
		}

		return rex_size;
	}

	if (op == 1) {
		disasm_string((h0 << 16) | h1, address & 0xfffffffe, buffer, size);
		return rex_size;
	}

	if (f4 != 7 || bit9) {
		if (f4 == 7 && op == 2 && bit9) {
			tmp = (h1 << 5) | imm5;
			if (tmp & 0x100000)
				tmp |= 0xffe00000;

			disasm_buf_printf(&buf, "r_set21 0x%08x, ", tmp);
			goto print_rd;
		}

		if (f4 == 0xf && op == 2 && bit9 && imm5 > 7 && imm5 < 0xc) {
			tmp = (h1 << 16) | h2;

			if (imm5 == 0xb || imm5 == 9)
				tmp += address & 0xfffffffe;

			if (imm5 == 8)
				disasm_buf_printf(&buf, "r_set32 0x%08x, ", tmp);
			else if (imm5 == 9)
				disasm_buf_printf(&buf, "r_set32pc 0x%08x, ", tmp);
			else if (imm5 == 10)
				disasm_buf_printf(&buf, "r_ld32 [0x%08x], ", tmp);
			else
				disasm_buf_printf(&buf, "r_ld32pc [0x%08x], ", tmp);

			goto print_rd;
		}
	} else if (!bit4 || op == 2) {
		src = disasm_rex_reg(h0);
		dst = disasm_rex_reg(hi);

		if (bit4 != ((h1 >> 7) & 1))
			src ^= 0x18;

		if (bit4 != ((h1 >> 8) & 1))
			dst ^= 0x18;

		raw = (h1 & 0x7f) | (op << 30) | (((h1 >> 9) & 0x3f) << 19) |
		      ((h1 >> 2) & 0x2000) | (dst << 25) | (src << 14);

		if ((h1 & 0x8040) == 0x8040)
			raw |= 0x1f80;

		word = raw;

		if (bit4) {
			tmp = h1 >> 9;
			opf = tmp & 0xf;

			if ((tmp & 0x60) == 0x40)
				opf |= 0x10;

			if ((tmp & 0x50) == 0x10)
				opf |= 0x20;

			if ((tmp & 0x60) != 0)
				opf |= 0x40;

			if ((tmp & 0x70) == 0x60 || (tmp & 0x70) == 0x50)
				opf |= 0x80;

			word &= ~(0x3f << 19);

			if ((tmp & 0x70) == 0x40)
				tmp = 0x35;
			else
				tmp = 0x34;

			word |= tmp << 19;
			word &= ~(0x1ff << 5);
			word |= opf << 5;

			disasm_buf_add(&buf, "r_flop ");
		} else {
			disasm_buf_add(&buf, "r_gop ");
		}

		disasm_string(word, address & 0xfffffffe, text, sizeof(text));

		if (bit4 && strncmp(text, "unknown fpop:", 13) == 0)
			disasm_buf_printf(&buf, "unknown fpop:  %08x", raw);
		else
			disasm_buf_add(&buf, text);

		return rex_size;
	}

	if (op == 2 && !bit9) {
		index = (f4 << 1) | bit4;
		if (disasm_rex_group[index][0] != '\0') {
			disasm_buf_printf(&buf, "%s ", disasm_rex_group[index]);
			disasm_rex_reg_add(&buf, h0);
			disasm_buf_add(&buf, ", ");
			goto print_rd;
		}
	}

	if (op == 2 && bit9) {
		if (disasm_rex_special[f4][0] != '\0') {
			disasm_buf_printf(&buf, "%s ", disasm_rex_special[f4]);

			if (f4 < 2)
				disasm_buf_printf(&buf, "%d, ", (int)value);
			else
				disasm_buf_printf(&buf, "%d, ", (int)imm5);

			goto print_rd;
		}

		if (f4 == 0xe && disasm_rex_primary[imm5][0] != '\0') {
			disasm_buf_printf(&buf, "%s ", disasm_rex_primary[imm5]);

			if (imm5 == 6)
				disasm_buf_printf(&buf, "%d", (int)(hi & 7));

			if (imm5 == 0 || imm5 == 1 || imm5 == 6 || imm5 == 7)
				return rex_size;

			goto print_rd;
		}
	}

	if (op == 2 && !bit9 && bit4 && f4 == 0xb) {
		disasm_buf_add(&buf, "r_cmp ");
		disasm_rex_reg_add(&buf, hi);
		disasm_buf_add(&buf, ", ");
		disasm_rex_reg_add(&buf, h0);
		return rex_size;
	}

	if (op == 2 && bit9 && f4 == 8) {
		disasm_buf_add(&buf, "r_cmp ");
		disasm_rex_reg_add(&buf, hi);
		disasm_buf_printf(&buf, ", %d", (int)value);
		return rex_size;
	}

	if (op == 2 && !bit9 && (f4 & 0xe) == 8) {
		src = disasm_rex_reg(h0);
		dst = disasm_rex_reg(hi);

		if (bit4)
			src ^= 0x18;

		if ((h0 >> 5) & 1)
			dst ^= 0x18;

		if (src != dst) {
			disasm_buf_add(&buf, "r_mov ");
			disasm_buf_add(&buf, disasm_regs[src]);
			disasm_buf_add(&buf, ", ");
			disasm_buf_add(&buf, disasm_regs[dst]);
			return rex_size;
		}

		disasm_buf_add(&buf, "r_nop");
		return rex_size;
	}

	if (op == 3 && !bit9 && disasm_rex_ldst[f4][0] != '\0') {
		if (bit4)
			suffix = "inc";
		else
			suffix = "";

		disasm_buf_printf(&buf, "%s%s ", disasm_rex_ldst[f4], suffix);

		if (f4 & 8) {
			if (f4 & 1)
				disasm_buf_printf(&buf, "%%f%u", disasm_rex_reg(hi) ^ 0x18);
			else
				disasm_rex_reg_add(&buf, hi);

			disasm_buf_add(&buf, ", ");
		}

		disasm_buf_add(&buf, "[");
		disasm_rex_reg_add(&buf, h0);
		disasm_buf_add(&buf, "]");

		if (f4 & 8)
			return rex_size;

		disasm_buf_add(&buf, ", ");

		if (f4 & 1) {
			disasm_buf_printf(&buf, "%%f%u", disasm_rex_reg(hi) ^ 0x18);
			return rex_size;
		}

		goto print_rd;
	}

	if (bit9 && op == 3 && (f4 & 7) != 7) {
		if (f4 & 8) {
			if (f4 & 1)
				suffix = "f";
			else
				suffix = "";

			disasm_buf_printf(&buf, "r_%s%s ", "st", suffix);
			disasm_rex_reg_add(&buf, hi);
			disasm_buf_add(&buf, ", [");
			disasm_buf_add(&buf, disasm_rex_imm_base[(f4 >> 1) & 3]);
			disasm_buf_printf(&buf, "+%d]", (int)(imm5 * 4));
			return rex_size;
		}

		if (f4 & 1)
			suffix = "f";
		else
			suffix = "";

		disasm_buf_printf(&buf, "r_%s%s ", "ld", suffix);
		disasm_buf_add(&buf, "[");
		disasm_buf_add(&buf, disasm_rex_imm_base[(f4 >> 1) & 3]);
		disasm_buf_printf(&buf, "+%d]", (int)(imm5 * 4));
		disasm_buf_add(&buf, ", ");
		goto print_rd;
	}

	disasm_buf_printf(&buf, "LEON-REX opcode: 0x%04x", h0);

	if (rex_size == 2)
		return rex_size;

	disasm_buf_printf(&buf, " 0x%04x", h1);

	if (rex_size > 4)
		disasm_buf_printf(&buf, " 0x%04x", h2);

	return rex_size;

print_rd:
	disasm_rex_reg_add(&buf, hi);

	return rex_size;
}
