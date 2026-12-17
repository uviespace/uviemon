/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/help.c
 *
 * @brief help command
 *
 * The 'help' verb of the console command line interface: prints the
 * usage and the list of all available commands, or the detailed
 * description of a single command.
 */

#include <string.h>

#include <cli.h>
#include <help.h>


/* print the detailed help text of a command, the table is built in
 * verbs/help_text.c
 *
 * name is the command to describe; returns 0 when a description was
 * printed, -1 when the command is not described
 */

static int help_print(const char *name)
{
	size_t i;
	size_t j;


	for (i = 0; help_entries[i].name != NULL; i++) {
		if (strcmp(help_entries[i].name, name) != 0)
			continue;

		for (j = 0; help_entries[i].text[j] != NULL; j++)
			printf("%s\n", help_entries[i].text[j]);

		printf("\n");

		return 0;
	}

	printf("No detailed help for '%s'.\n", name);

	return -1;
}


static void help_list(void)
{
	printf("Usage:\n");
	printf("  command [args...]\n\n");
	printf("Several commands may be given at once, one per line or separated\n");
	printf("by a semicolon, and a '#' that starts a word comments the rest of\n");
	printf("its line.\n\n");

	printf("List of commands:\n");
	printf("  %-13s %s\n", "help:",
	       "Print the command list, or the detailed help of one command");
#ifdef UVIEMON_LUA
	printf("  %-13s %s\n", "import:", "Load Lua extension scripts from a directory");
	printf("  %-13s %s\n", "lua:", "Run a Lua script file or an inline chunk");
#endif
	printf("  %-13s %s\n", "echo:", "Print the arguments on the console");
	printf("  %-13s %s\n", "batch:", "Run the commands of a batch file");
	printf("  %-13s %s\n", "shell:", "Run a command in the host system shell");
	printf("  %-13s %s\n", "nolog:", "Run a console command with logging disabled");
	printf("  %-13s %s\n", "usrsh:", "List the user shells of the console");
	printf("\n");
	printf("  %-13s %s\n", "scan:", "Sweep the JTAG instruction opcodes of the target");
	printf("  %-13s %s\n", "ambapp:", "List the AMBA plug and play devices");
	printf("  %-13s %s\n", "info:", "Print the system device report");
	printf("\n");
	printf("  %-13s %s\n", "mem:", "Read and list a range of memory as 32-bit words");
	printf("  %-13s %s\n", "memh:", "Read and list a range of memory as 16-bit half-words");
	printf("  %-13s %s\n", "memb:", "Read and list a range of memory as 8-bit bytes");
	printf("  %-13s %s\n", "wmem:", "Write 32-bit words to memory");
	printf("  %-13s %s\n", "wmemh:", "Write 16-bit half-words to memory");
	printf("  %-13s %s\n", "wmemb:", "Write 8-bit bytes to memory");
	printf("  %-13s %s\n", "wmems:", "Write a string to memory");
	printf("  %-13s %s\n", "vmem:", "Read and list a range of memory as 32-bit words");
	printf("  %-13s %s\n", "vmemb:", "Read and list a range of memory as 8-bit bytes");
	printf("  %-13s %s\n", "vmemh:", "Read and list a range of memory as 16-bit half-words");
	printf("  %-13s %s\n", "vwmem:", "Write 32-bit words to memory");
	printf("  %-13s %s\n", "vwmemb:", "Write 8-bit bytes to memory");
	printf("  %-13s %s\n", "vwmemh:", "Write 16-bit half-words to memory");
	printf("  %-13s %s\n", "vwmems:", "Write a string to memory");
	printf("\n");
	printf("  %-13s %s\n", "load:", "Load an application into target memory");
	printf("  %-13s %s\n", "bload:", "Load a raw binary image into target memory");
	printf("  %-13s %s\n", "verify:", "Verify that a file was uploaded correctly");
	printf("  %-13s %s\n", "dump:", "Dump target memory to a file");
	printf("  %-13s %s\n", "bdump:", "Dump target memory to a binary file");
	printf("  %-13s %s\n", "wash:", "Clear memories, or set every word of a range to a value");
	printf("\n");
	printf("  %-13s %s\n", "reset:", "Return the core drivers to a known state");
	printf("  %-13s %s\n", "run:", "Start execution of the loaded application");
	printf("  %-13s %s\n", "go:", "Resume execution from the current or a given address");
	printf("  %-13s %s\n", "cont:", "Continue execution of the active processor");
	printf("  %-13s %s\n", "step:", "Single-step the processor");
	printf("  %-13s %s\n", "attach:", "Attach the debugger to a running target");
	printf("  %-13s %s\n", "detach:", "Detach the debugger and resume the target");
	printf("  %-13s %s\n", "cpu:", "Control the processors of a multi-processor system");
	printf("  %-13s %s\n", "ep:", "Show, set or remove the entry point");
	printf("  %-13s %s\n", "stack:", "Show or set the initial stack pointer");
	printf("  %-13s %s\n", "bt:", "Print a back trace");
	printf("\n");
	printf("  %-13s %s\n", "reg:", "Show or set a processor register");
	printf("  %-13s %s\n", "float:", "Display the floating-point register file");
	printf("  %-13s %s\n", "leon:", "Print LEON-specific registers");
	printf("  %-13s %s\n", "disassemble:", "Disassemble target memory");
	printf("  %-13s %s\n", "inst:", "Print the instruction trace buffer");
	printf("  %-13s %s\n", "ahb:", "Print and configure the AHB trace buffer");
	printf("  %-13s %s\n", "hist:", "Print the instruction and AHB trace together");
	printf("  %-13s %s\n", "tmode:", "Select the tracing mode");
	printf("  %-13s %s\n", "symbols:", "Load a symbol table from an object file");
	printf("  %-13s %s\n", "perf:", "Control the DSU performance counters");
	printf("\n");
	printf("  %-13s %s\n", "mmu:", "Show or set the SRMMU registers");
	printf("  %-13s %s\n", "va:", "Translate a virtual address");
	printf("  %-13s %s\n", "walk:", "Walk the page table for an address");
	printf("\n");
	printf("  %-13s %s\n", "irq:", "Inspect the interrupt controller and force interrupts");
	printf("  %-13s %s\n", "timer:", "Show information about a timer device");
	printf("  %-13s %s\n", "grcg:", "Control the clock-gating unit");
	printf("  %-13s %s\n", "mcfg1:", "Show or set the first memory-controller reset value");
	printf("  %-13s %s\n", "mcfg2:", "Show or set the second memory-controller reset value");
	printf("  %-13s %s\n", "mcfg3:", "Show or set the third memory-controller reset value");
	printf("  %-13s %s\n", "cctrl:",
	       "Show or set the cache control register and flush the caches");
	printf("  %-13s %s\n", "iccfg:",
	       "Show or set the instruction-cache configuration register");
	printf("  %-13s %s\n", "dccfg:", "Show or set the data-cache configuration register");
	printf("  %-13s %s\n", "icache:", "Show the instruction cache of a processor");
	printf("  %-13s %s\n", "dcache:", "Show the data cache of a processor");
	printf("  %-13s %s\n", "l2cache:", "Show the registers of the level-2 cache controller");
	printf("  %-13s %s\n", "sdcfg1:", "Show or set the first SDRAM configuration register");
	printf("\n");
	printf("  %-13s %s\n", "spwrtr:", "Inspect and configure the SpaceWire router");
	printf("  %-13s %s\n", "iommu:", "Report and control the I/O memory management unit");
	printf("  %-13s %s\n", "scrub:", "Report and clear the status of the memory scrubber");
	printf("  %-13s %s\n", "at:", "Print entries of the AHB trace buffer");
	printf("  %-13s %s\n", "phyaddr:", "Set the default PHY address of an Ethernet MAC");
	printf("  %-13s %s\n", "edcl:", "Report and set the EDCL address of a GRETH core");
	printf("  %-13s %s\n", "mdio:", "Show the PHY registers of a GRETH core");
	printf("  %-13s %s\n", "wmdio:", "Set the PHY registers of a GRETH core");
	printf("  %-13s %s\n", "forward:", "Report the state of the output forwarding");
	printf("  %-13s %s\n", "gdb:", "Start, inspect or stop the GDB remote server");
	printf("\n");
	printf("  %-13s %s\n", "exit:", "Leave the console and end the application");
	printf("  %-13s %s\n", "quit:", "Leave the console and end the application");
}


/**
 * @brief help command
 *
 * @param command the command name, always "help"
 * @param param_count the number of parameters, one is the command to
 * describe
 * @param params the parameter list
 *
 * The command prints the detailed description of the command named by
 * its parameter, or the list of all available commands when no parameter
 * is given.
 */

void cli_help(const char *command, int param_count, char params[MAX_PARAMETERS][MAX_PARAM_LENGTH])
{
	if (param_count > 1) {
		printf("Command '%s' needs at most 1 parameter.\n", command);

		return;
	}

	if (param_count == 1) {
		help_print(params[0]);
		return;
	}

	help_list();
}
