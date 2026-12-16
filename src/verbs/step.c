/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/step.c
 *
 * @brief step command
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <address_map.h>
#include <cli.h>
#include <leon_dsu.h>
#include <target.h>
#include <uviemon_io.h>


static const char *step_opcode_filename = "/tmp/opcode.bin";
static const char *step_objdump_output = "/tmp/obj_dump_out";
static const char *step_obj_dump_cmd[] = {
	"sparc-gaisler-elf-objdump", "-b", "binary", "-m", "sparc",
	"--adjust-vma=0x40000000", "-D", "/tmp/opcode.bin", NULL
};

extern void run_sigint_install(void);
extern void run_sigint_remove(void);


static void step_print(uint32_t pc, uint32_t opcode)
{
	int fd;
	int lines;
	int read_ok;
	int read_length;

	char *nl;
	char *opcode_result;

	FILE *opcode_file;
	FILE *stdout_file;

	char operation[64];
	char vma_buffer[32];
	char stdout_buffer[256];


	sprintf(vma_buffer, "--adjust-vma=%#08x", pc);

	opcode_file = fopen(step_opcode_filename, "w");
	if (opcode_file != NULL) {
		fwrite(&opcode, sizeof(uint32_t), 1, opcode_file);
		fclose(opcode_file);
	}

	if (fork() == 0) {
		fd = open(step_objdump_output, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
		if (fd >= 0) {
			dup2(fd, 1);
			close(fd);
		}
		execlp(step_obj_dump_cmd[0], step_obj_dump_cmd[0],
		       step_obj_dump_cmd[1], step_obj_dump_cmd[2],
		       step_obj_dump_cmd[3], step_obj_dump_cmd[4],
		       vma_buffer, step_obj_dump_cmd[6], (char *)NULL);
		exit(1);
	}
	wait(0);

	stdout_file = fopen(step_objdump_output, "r");
	if (stdout_file == NULL) {
		printf("  %08x: %08x  ?\n", pc & 0xFFFFFFFC, opcode);

		return;
	}

	lines = 0;
	while (lines < 7) {
		read_ok = uvie_readline(stdout_file, stdout_buffer, 256, &read_length);
		if (read_ok)
			lines++;
		else
			break;
	}
	uvie_readline(stdout_file, stdout_buffer, 256, &read_length);
	fclose(stdout_file);

	if (read_length == 0) {
		printf("  %08x: %08x  ?\n", pc & 0xFFFFFFFC, opcode);

		return;
	}

	opcode_result = strtok(stdout_buffer, "\t");
	if (opcode_result == NULL) {
		printf("  %08x: %08x  ?\n", pc & 0xFFFFFFFC, opcode);

		return;
	}
	opcode_result = strtok(NULL, "\t");
	if (opcode_result == NULL) {
		printf("  %08x: %08x  ?\n", pc & 0xFFFFFFFC, opcode);

		return;
	}
	opcode_result = strtok(NULL, "\t");
	if (opcode_result == NULL) {
		strncpy(operation, "?", sizeof(operation) - 1);
		operation[sizeof(operation) - 1] = '\0';
	} else {
		strncpy(operation, opcode_result, sizeof(operation) - 1);
		operation[sizeof(operation) - 1] = '\0';

		nl = strchr(operation, '\n');
		if (nl)
			(*nl) = '\0';
		nl = strchr(operation, '\r');
		if (nl)
			(*nl) = '\0';
	}

	printf("  %08x: %08x  %s\n", pc & 0xFFFFFFFC, opcode, operation);
}


static void step_one(uint32_t cpu)
{
	uint32_t opcode;
	uint32_t pc_after;


	dsu_set_cpu_wake_up(cpu);
	dsu_clear_cpu_halt_mode(cpu);
	dsu_set_noforce_debug_mode(cpu);
	dsu_set_cpu_break_on_iu_watchpoint(cpu);

	iowrite32(soc_target_get(target_get_connected_cpu_type()).dsu_ctrl + DSU_BREAK_STEP,
		  (0x0000ffff & ~(1 << cpu)) | (1 << cpu));

	run_sigint_install();
	while (!dsu_get_cpu_in_debug_mode(cpu) && !target_run_was_interrupted())
		usleep(1000);
	run_sigint_remove();

	if (target_run_was_interrupted())
		return;

	pc_after = dsu_get_reg_pc(cpu);
	opcode = ioread32(pc_after & 0xFFFFFFFC);
	step_print(pc_after, opcode);
}


void cli_step(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	long nsteps;

	uint32_t i;
	uint32_t cpu;

	char *end;


	(void)command;
	cpu = target_get_active_cpu();

	if (param_count > 2) {
		printf("  wrong # args: should be \"step ?nsteps? ?cpu#?\"\n");

		return;
	}

	nsteps = 1;

	if (param_count >= 1) {
		errno = 0;
		nsteps = strtol(params[0], &end, 10);
		if (errno != 0 || nsteps <= 0 || (*end) != '\0') {
			printf("Parameter 1 must be a positive integer.\n");

			return;
		}
	}

	if (param_count == 2) {
		if (!parse_cpu_selector(params[1], &cpu)) {
			printf("Parameter 2 must be a CPU index.\n");

			return;
		}
	}

	for (i = 0; i < (uint32_t)nsteps; i++) {
		if (dsu_get_cpu_state(cpu)) {
			printf("CPU %u is powered down. Press Ctrl+C to abort step.\n", cpu);
			break;
		}
		step_one(cpu);

		if (target_run_was_interrupted())
			break;
	}
}
