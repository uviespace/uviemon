/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    elf32.h
 *
 * @brief the ELF32 field readers shared by the load and verify commands
 *
 * The section table of an ELF32 file and its section names, read by the
 * load and the verify command. The target images are big-endian (SPARC)
 * ELF while the host may be little-endian, so the fields are read
 * through the byteorder conversions.
 */

#ifndef UVIEMON_ELF32_H
#define UVIEMON_ELF32_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <byteorder.h>


/* ELF32 identification and header constants */
#define EI_CLASS		4

#define EI_DATA			5

#define ELFCLASS32		1

#define ELFDATA2LSB		1

#define ELFDATA2MSB		2

#define EM_SPARC		2

#define EM_SPARC32PLUS		18

#define SHF_ALLOC		0x2

#define SHF_EXECINSTR		0x4

#define SHT_NOBITS		0x8

#define ELF32_EHDR_SIZE		52

#define ELF32_E_ENTRY		24

#define ELF32_E_MACHINE		18

#define ELF32_E_SHOFF		32

#define ELF32_E_SHENTSIZE	46

#define ELF32_E_SHNUM		48

#define ELF32_E_SHSTRNDX	50

#define ELF32_SHDR_SIZE		40

#define ELF32_SH_NAME		0

#define ELF32_SH_TYPE		4

#define ELF32_SH_FLAGS		8

#define ELF32_SH_ADDR		12

#define ELF32_SH_OFFSET		16

#define ELF32_SH_SIZE		20

static uint32_t elf32_get_u16(const uint8_t *buf, int big_endian)
{
	uint16_t word;


	memcpy(&word, buf, sizeof(word));

	if (big_endian)
		return be16_to_cpu(word);

	return le16_to_cpu(word);
}


static uint32_t elf32_get_u32(const uint8_t *buf, int big_endian)
{
	uint32_t word;


	memcpy(&word, buf, sizeof(word));

	if (big_endian)
		return be32_to_cpu(word);

	return le32_to_cpu(word);
}


/* read a section name from the section-name string table
 *
 * fp: the open ELF file
 * strtab_off: the file offset of the section-name string table
 * name_off: the sh_name offset into that table
 * buf: the destination buffer
 * buflen: the size of the destination buffer in bytes
 *
 * returns 1 when a name was read, 0 otherwise
 */

static int elf32_section_name(FILE *fp, uint32_t strtab_off, uint32_t name_off, char *buf, size_t buflen)
{
	if (name_off == 0 || strtab_off == 0)
		return 0;

	if (fseek(fp, (long)strtab_off + name_off, SEEK_SET) != 0)
		return 0;

	if (fread(buf, 1, buflen - 1, fp) == 0)
		return 0;

	buf[buflen - 1] = '\0';

	return 1;
}


#endif /* UVIEMON_ELF32_H */
