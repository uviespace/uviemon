/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    cli.h
 *
 * @brief command line interface of uviemon
 *
 * The functions used in the command line interface of uviemon. All
 * these functions correspond to their command in the console to be
 * called by the user.
 */

#ifndef UVIEMON_CLI_H
#define UVIEMON_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>


#define MAX_PARAMETERS 16

#define MAX_PARAM_LENGTH 256

#define OBJ_DUMP_PARAM_LENGTH 8

#define OBJ_DUMP_STRING_LENGTH 25

#define VMA_PARAM 5

struct command {
	const char *command_name;
	void (*function)(const char *, int, char [MAX_PARAMETERS][MAX_PARAM_LENGTH]);
};

struct tt_error {
	uint32_t error_code;
	const char * const error_desc;
};

enum cache_type {
	CACHE_INSTRUCTION,
	CACHE_DATA,
};

int parse_input(const char *input);
int uvie_run_input(const char *input, bool *unknown);
bool cli_command_exists(const char *name);
bool uvie_input_requests_exit(const char *input);
int uvie_run_command_stream(FILE *file);
void uvie_set_command_echo(bool echo);
void uvie_set_command_echo_prefix(const char *prefix);
void uvie_set_standard_input_owned(bool owned);
bool uvie_standard_input_available(void);

/* Shared command helpers  */

uint32_t parse_parameter(char *param);
int parse_integer(const char *text, uint64_t *value);
int parse_integer32(const char *text, int32_t *index);
int parse_address(const char *text, uint32_t *address);
bool parse_cpu_selector(const char *param, uint32_t *cpu);
bool symbols_resolve(const char *name, uint32_t *address);
bool symbols_next(size_t *cursor, const char **name, uint32_t *address, uint8_t *type);
int parse_boolean(const char *param, bool *result);
FILE *open_upload_file(const char *path, int64_t *file_size);
int check_upload_file_size(int64_t file_size, int64_t cutoff_size);
size_t pack_bytes_to_dwords(const uint8_t *bytes, size_t length, uint32_t *dwords);
void load_execute(const char *command, int param_count,
		  char params[MAX_PARAMETERS][MAX_PARAM_LENGTH], bool binary);
struct mem_options {
	uint32_t bsize;
	uint32_t cpu;
	int32_t delay;
	int32_t asi;
	bool virtual;
	bool cpu_given;
};

#define MEM_BLOCK_SIZE		1024	/* the bytes read in one block */

#define MEM_DEFAULT_LENGTH	64	/* the bytes read without a length */

int mem_parse_options(const char *command,
		      char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		      int *count, uint32_t step, bool allow_asi,
		      struct mem_options *options);
int mem_read_params(const char *command,
		    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int param_count, uint32_t *addr, uint32_t *length,
		    bool *cpu_given, uint32_t *cpu);
void mem_read_words(uint32_t addr, uint32_t *data, uint32_t words, int32_t asi);
void mem_read_words_cpu(uint32_t addr, uint32_t *data, uint32_t words, int32_t asi, uint32_t cpu);
void mem_write_words(uint32_t addr, const uint32_t *data, uint32_t words, int32_t asi);
void mem_write_words_cpu(uint32_t addr, const uint32_t *data, uint32_t words, int32_t asi, uint32_t cpu);
void mem_delay(const struct mem_options *options, uint32_t *bytes);
void hex_to_string_8(const uint8_t * const data, char *output, size_t size);
void hex_to_string_16(const uint16_t * const data, char *output, size_t size);
void hex_to_string_32(const uint32_t * const data, char *output, size_t size);
int wmem_parse_addr(const char *command, const char *args,
		    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int param_count, bool exact, uint32_t *addr);
int wmem_parse_values(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		      int param_count, uint32_t mask, uint32_t *values);
void wmem_parse_cpu(char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    int *param_count, struct mem_options *options);
bool wmem_check_cpu(const struct mem_options *options);
int wmem_parse_options(const char *command,
		       char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		       int *count, uint32_t step, bool allow_asi,
		       struct mem_options *options, bool *wprot);
void wmem_write_words(uint32_t addr, const uint32_t *data, uint32_t count, const struct mem_options *options);
void wmem_write_halves(uint32_t addr, const uint16_t *data,
		       uint32_t count, const struct mem_options *options);
void wmem_write_bytes(uint32_t addr, const uint8_t *data, uint32_t count, const struct mem_options *options);
void wmem_write_string(uint32_t addr, const char *str, const struct mem_options *options);
void mcfg_execute(const char *command, uint32_t index, int param_count,
		  char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cache_register(const char *command, int param_count,
		    char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		    uint32_t offset);
void cache_control(const char *command, int param_count,
		   char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
		   enum cache_type type);
void cache_show(enum cache_type type, uint32_t cpu);
void cache_way(const char *command, int param_count,
	       char params[MAX_PARAMETERS][MAX_PARAM_LENGTH],
	       enum cache_type type);

/* Command functions  */

void cli_help  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_scan  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mem   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_memh  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_memb  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_wmem  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_wmemh (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_wmemb (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_wmems (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mcfg1 (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mcfg2 (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mcfg3 (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_run   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_reset (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_ambapp(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_info  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_irq   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mmu   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_timer (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_grcg  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_load  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_bload (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_verify(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_bdump (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_dump  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_washc (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_ahb   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_inst  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_hist  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_tmode (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_stack (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_ep    (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_leon  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_cctrl (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_iccfg (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_dccfg (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_reg   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_float (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_cpu   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_batch (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_cont(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_step(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_attach(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_detach(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_go(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_va(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_walk(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vmem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vmemb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vmemh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vwmem(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vwmemb(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vwmemh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_vwmems(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
int forward_poll(void);
int forward_input_poll(void);
int forward_stdin_poll(void);
bool forward_select(uint32_t index);
void forward_apply_mode(void);
void cli_forward(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_disassemble(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_echo  (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_gdb   (const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

void bdump(uint32_t start_addr, uint32_t length, const char * const path);

void dump_run(uint32_t start_addr, uint32_t length, const char *path,
	      uint32_t block_size, bool append, bool binary);

void wash(uint32_t size, uint32_t addr, uint32_t c, uint32_t delay);

void cli_icache(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_dcache(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_l2cache(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_shell_line(const char *line);
void cli_shell(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_sdcfg1(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

void cli_symbols(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

#ifdef UVIEMON_LUA
void cli_import(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_lua(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
#endif /* UVIEMON_LUA */

void cli_phyaddr(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_edcl(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_mdio(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_wmdio(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

void cli_at(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_bt(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_perf(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

void cli_nolog(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_usrsh(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_scrub(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_iommu(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);
void cli_spwrtr(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH]);

#endif /* UVIEMON_CLI_H */
