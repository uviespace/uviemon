/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    target.c
 *
 * @brief target core: the SoC/DSU operations
 *
 * The SoC/DSU operations that run on top of a debug communication
 * interface. Kept separate from the JTAG interface in jtag.c so the
 * same target logic can drive any debug interface.
 */

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <address_map.h>
#include <ambapp.h>
#include <cli.h>
#include <debug_interface.h>
#include <leon_dsu.h>
#include <mmu_walk.h>
#include <target.h>
#include <timelock.h>
#include <uviemon_io.h>


#define TARGET_CPU_MAX	5

static uint32_t active_cpu;
static bool cpu_enabled[TARGET_CPU_MAX];
static int connected_cpu_type;
static bool skip_target_init;
static bool no_break_on_traps;
static bool edac_enabled;
static uint32_t run_entry[TARGET_CPU_MAX];
static bool run_entry_set[TARGET_CPU_MAX];
static uint32_t default_entry;
static bool default_entry_set;
static uint32_t stack_pointer[TARGET_CPU_MAX];
static bool stack_pointer_set[TARGET_CPU_MAX];
static volatile sig_atomic_t run_interrupt;
static bool run_was_interrupted;
static bool target_running;
static struct debug_interface *iface;

static char loaded_object_path[512] = {0};
static uint32_t loaded_object_entry = 0;
static uint32_t loaded_object_cpu = 0;
static bool loaded_object_valid = false;

/* RAM bank size and SDRAM bank size fields detected by init_core_1();
 * kept so the memory controller finals can be re-asserted before every
 * run; the detected flag records that a device was actually found
 * behind the SDRAM window, so a board without SDRAM gets the controller
 * SDRAM enable bit cleared and no phantom bank handed to the wash
 */

static int ram_bank_field;
static int sdram_size_field;
static int sdram_col_field;
static uint32_t sdram_total_mb;
static uint32_t sdram_cs_count;
static uint32_t sdram_cs_mb;
static bool sdram_detected;

/* FTAHBRAM size detected at init in bytes (0 when the on-chip FT AHB
 * SRAM is absent); only the GR712RC carries the area at 0xa0000000
 */

static uint32_t ftahbram_size;

/* system clock frequency in Hz measured at init (0 when it could not be
 * detected, as on the GR712RC and on any -ni attach)
 */

static uint32_t target_sysclk;

/* GR740 MMCTRL finals re-asserted before every run; the whole SDCFG1
 * value is carried because the running timing, column-size and refresh
 * fields are preserved by the detector
 */

static uint32_t mmctrl_sdcfg1_config;
static uint32_t mmctrl_sdcfg2_config;
static uint32_t mmctrl_populated_cs;

/* stored FTMCTRL configuration registers the reset command re-asserts
 * before the DSU register clears: slots 0-2 are the MCFG1-3 the
 * mcfg1/2/3 commands print and slots 3-5 the GR740 MCFG5-7 (the GR712RC
 * FTMCTRL114 has no MCFG5-7 and only the first three are written
 * there); seeded from the registers at init or at a -ni attach and the
 * MCFG1-3 slots replaced by the read-back of every mcfgN <value> write
 */

static uint32_t mcfg_reset_value[6];

/* const DWORD UART0_STATUS_REG = 0x80000104; */
/* const DWORD UART0_CTRL_REG = 0x80000108; */
/* const DWORD UART0_FIFO_REG = 0x80000110; */

static const uint32_t UART0_DATA_REG   = 0x0;
static const uint32_t UART0_STATUS_REG = 0x4;
static const uint32_t UART0_CTRL_REG   = 0x8;
static const uint32_t UART0_SCALER_REG = 0xc;
static const uint32_t UART0_FIFO_REG   = 0x10;

/* memory controller (FTMCTRL) register offsets
 * (GR712RC-UM v2.17 ch. 5.13, GR740-UM v2.10 FTMCTRL tables): the
 * GR712RC, GR716 and GR740 put MCFG1-3 at 0x00-0x08, the GR712RC
 * FTMCTRL114 adds MCFG4 at 0x0c and the GR740 FTMCTRL adds MCFG5-7 at
 * 0x10/0x14/0x18; the GR740 MCFG4 at 0x0c reads as zero, so it is
 * neither probed nor written; the GR716 path uses MCFG1-3 only
 */

static const uint32_t MEMCTRL_MCFG1 = 0x0;
static const uint32_t MEMCTRL_MCFG2 = 0x4;
static const uint32_t MEMCTRL_MCFG3 = 0x8;
static const uint32_t MEMCTRL_MCFG4 = 0xc;
static const uint32_t MEMCTRL_MCFG5 = 0x10;
static const uint32_t MEMCTRL_MCFG6 = 0x14;
static const uint32_t MEMCTRL_MCFG7 = 0x18;

/* MCFG2 field layout (GR712RC-UM v2.17 ch. 5.13.2): the ram bank size
 * field (bits 12:9) encodes 8 KiB * 2^field; the sdram bank size field
 * (bits 25:23) encodes 4 MiB * 2^field per chip select, and the sdram
 * column size field (bits 22:21) selects 256, 512, 1024 or 2048 columns,
 * which fixes how many row address bits the controller drives and
 * therefore how much of a device is reachable; the two SDRAM chip
 * selects are decoded in the memory window set by the SRAM disable bit;
 * bit 14 enables the SDRAM decode, bit 6 enables read-modify-write
 * cycles for sub-word writes on 32-bit ram
 */
#define MCFG2_RAM_BANK_SIZE_SHIFT	9

#define MCFG2_RAM_WIDTH_SHIFT		4

#define MCFG2_SDRAM_BANK_SIZE_SHIFT	23

#define MCFG2_SDRAM_BANK_SIZE_MASK	(7 << MCFG2_SDRAM_BANK_SIZE_SHIFT)

#define MCFG2_SDRAM_COL_SIZE_SHIFT	21

#define MCFG2_SDRAM_COL_SIZE_MASK	3

#define MCFG2_SDRAM_BANK_SIZE_MAX	6

#define MCFG2_SDRAM_CHIP_SELECTS	2

/* the SDRAM controller maps four banks of 32-bit words and drives at most
 * 13 row-address bits, so a device with a given column count spans
 * 4 banks * 4 bytes * 8192 rows * columns; a probe bank size larger than
 * that makes the row address wrap and hides the real alias period, so the
 * size computed from the column field is programmed for each column
 * candidate (GR712RC-UM v2.17 ch. 5.8.1, ch. 5.8.9)
 */
#define MCFG2_SDRAM_BANKS		4

#define MCFG2_SDRAM_ROW_BITS		13

#define MCFG2_SDRAM_WIDTH_BYTES		4

#define MCFG2_RMW			(1 << 6)

#define MCFG2_SDRAM_ENABLE		(1 << 14)

/* MCFG3 EDAC enable bits (GR712RC-UM v2.17 ch. 5.13.3, Table 31): bit
 * 8 enables the PROM EDAC (PE) and bit 9 the RAM EDAC (RE); the -edac
 * switch sets both on the GR712RC FTMCTRL114 and on the GR740 FTMCTRL
 */
#define MCFG3_EDAC_ENABLE		0x00000300

/* GR712RC SDRAM window base and span (GR712RC-UM v2.17 ch. 5.8.2): with
 * the SRAM enabled, the two SDRAM chip selects are decoded in the
 * 0x60000000-0x80000000 range; the SRAM-disable bit moves the SDRAM down
 * to 0x40000000 (uviemon keeps the SRAM enabled)
 */

static const uint32_t GR712RC_SDRAM_BASE = 0x60000000;

#define MEMCTRL_SDRAM_WINDOW		0x20000000

/* the sdram bank size field steps in 4 MiB per chip select, so the
 * smallest alias period the probe looks for is one step; every larger
 * candidate doubles it up to the size of the sdram window
 */
#define MCFG2_SDRAM_SIZE_STEP		(4u << 20)

/* GR712RC FT AHB SRAM (FTAHBRAM) base and size: the on-chip 192 KiB
 * fault tolerant AHB SRAM, probed at init with 64 KiB strides; it is the
 * third wash area after the SRAM and the SDRAM
 * (GR712RC-UM v2.17 ch. 6)
 */

static const uint32_t GR712RC_FTAHBRAM_BASE = 0xa0000000;

#define GR712RC_FTAHBRAM_SIZE		(192u * 1024)

/* MCFG2 probe base: SDRAM enable, 32-bit ram, 2 write waitstates,
 * 0 read waitstates, no RMW. The ram bank size and sdram bank size
 * fields are or-ed in during the size sweeps.
 */
#define MEMCTRL_MCFG2_PROBE_BASE	0x9820402a

/* SDRAM probe bank size and marker sweep extent: used by the GR740
 * sdram size detection, which programs one oversized bank size (field 6
 * = 256 MiB per chip select) and derives the real size from the window
 * alias period; the period caps at 16 MiB with this bank size, and the
 * sweep is padded to 64 MiB so every alias of a planted marker stays
 * covered
 */
#define MCFG2_SDRAM_BANKSZ_PROBE		6

#define MEMCTRL_SDRAM_SWEEP_SIZE		0x4000000

/* GR740 memory controller (MMCTRL) base and register offsets (GR740-UM
 * v2.10 ch. 2.3 Table 7, ch. 10.6 Table 94): the SDRAM controller sits
 * at 0xffe00000 on the memory bus; the FTMCTRL at 0xff903000 handles
 * only the PROM/IO area (its MCFG1/3/5/7 registers carry no SDRAM bank
 * size fields, Tables 365-369)
 */

static const uint32_t GR740_MMCTRL_BASE	= 0xffe00000;
static const uint32_t MMCTRL_SDCFG1	= 0x0;
static const uint32_t MMCTRL_SDCFG2	= 0x4;

/* SDCFG1 field layout (GR740-UM v2.10 ch. 10.6, Table 95): rf (31),
 * trp (30), trfc (29:27), tc (26), bank size (25:23, 4 MiB * 2^field
 * per chip select in half-width mode, 8 MiB * 2^field in full-width
 * mode), column size (22:21), command (20:18), ms (16), 64-bit bus
 * indicator (15, read-only), refresh reload (14:0); setting rf to 1
 * enables the controller and triggers the initialization sequence of
 * section 10.4.2
 */
#define MMCTRL_SDCFG1_RF		(1 << 31)

#define MMCTRL_SDCFG1_BSZ_SHIFT		23

#define MMCTRL_SDCFG1_BSZ_MASK		(7 << MMCTRL_SDCFG1_BSZ_SHIFT)

#define MMCTRL_SDCFG1_CMD_MASK		(7 << 18)

#define MMCTRL_SDCFG1_64BIT		(1 << 15)

/* SDCFG2 field layout (GR740-UM v2.10 ch. 10.6, Table 96): clock enable
 * (30, set at reset and required for correct operation), en2t (15),
 * double chip-select mode (14, groups the chip selects of Table 85 into
 * two), bpark (13)
 */
#define MMCTRL_SDCFG2_CE		(1 << 30)

#define MMCTRL_SDCFG2_DCS		(1 << 14)

/* GR740 SDRAM window: the design maps RAM at 0x0 and ROM at 0xc0000000
 * (GR740-UM v2.10 ch. 5.7.4); the L2 cache area 0x00000000-0x7fffffff
 * covers the SDRAM, which the MMCTRL decodes over up to four chip
 * selects (ch. 10.4.1, Table 85). The software load/run base of the
 * target stays at the address map sdram_start.
 */

static const uint32_t GR740_SDRAM_BASE = 0x0;

#define MMCTRL_SDRAM_WINDOW		0x80000000

/* GR740 L2 cache controller (GR740-UM v2.10 ch. 2.3 Table 7, ch. 9.4
 * Table 69): L2CC at 0xf0000000, cache enable (EN, bit 31); the boot
 * firmware arms the cache with a copy-back write policy, so - unlike on
 * the GR712RC where the SDRAM window at 0x60000000 sits outside the
 * cached area - a read of a freshly written SDRAM address is answered
 * from the cache line without reaching the memory
 */

static const uint32_t GR740_L2_BASE = 0xf0000000;

#define L2CC_EN				(1 << 31)

/* GR740 GPTIMER0 base (GR740-UM v2.10 ch. 2.3 Table 7) and register
 * offsets from the APB base (ch. 20, figure 36); the scaler and timer
 * registers sit at the same offsets as in the GR712RC timer blocks; the
 * five unit cores sit at a 0x1000 stride and each holds five timers
 */

static const uint32_t GR740_GPTIMER0_BASE = 0xff908000;
static const uint32_t GR740_GPTIMER_STRIDE = 0x1000;
static const uint32_t GR740_GPTIMER_COUNT  = 5;

/* GR712RC GPTIMER register offsets from the APB base
 * (GR712RC-UM v2.17 ch. 6.1, Table 48); the timer control registers of
 * timers 1-4 sit at 0x18/0x28/0x38/0x48 of the GPTIMER area
 */

static const uint32_t GPTIMER_BASE_OFFS		= 0x300;
static const uint32_t GPTIMER_SCALER_RELOAD	= 0x4;
static const uint32_t GPTIMER_CONFIG		= 0x8;
static const uint32_t GPTIMER_TIMER1_COUNT	= 0x10;
static const uint32_t GPTIMER_TIMER1_RELOAD	= 0x14;
static const uint32_t GPTIMER_TIMER1_CTRL	= 0x18;
static const uint32_t GPTIMER_TIMER_STRIDE	= 0x10;
static const uint32_t GPTIMER_TIMER2_CTRL	= 0x28;
static const uint32_t GPTIMER_TIMER3_CTRL	= 0x38;
static const uint32_t GPTIMER_TIMER4_CTRL	= 0x48;

#define GPTIMER_CONFIG_DF		(1 << 9)	/* disable timer freeze */

#define GPTIMER_TIMER_COUNT_MASK	0x7

#define GPTIMER_TIMER_CTRL_RS		(1 << 1)	/* restart */

#define GPTIMER_TIMER_CTRL_LD		(1 << 2)	/* load counter */

#define GPTIMER_TIMER_CTRL_EN		(1 << 0)	/* enable */

/* GR712RC GRTIMER register offsets from the APB base 0x80100600
 * (GR712RC-UM v2.17 ch. 6.2, Table 56); the init report reads the whole
 * block back and the run preparation programs the scaler reload, timer 1
 * reload and timer 1 control of the board setup
 */

static const uint32_t GRTIMER_BASE		= 0x80100600;
static const uint32_t GRTIMER_SCALER_VALUE	= 0x0;
static const uint32_t GRTIMER_SCALER_RELOAD	= 0x4;
static const uint32_t GRTIMER_CONFIG		= 0x8;
static const uint32_t GRTIMER_T1_COUNT		= 0x10;
static const uint32_t GRTIMER_T1_RELOAD		= 0x14;
static const uint32_t GRTIMER_T1_CTRL		= 0x18;

/* IRQMP register offsets from the interrupt controller base (GR712RC-UM
 * v2.17 ch. 8.3, GR740-UM v2.10 ch. 21.3); the run preparation clears
 * the interrupt mask of both cpus and forces all lines above the
 * asynchronous interrupts so no interrupt reaches the cores
 */

static const uint32_t IRQMP_LEVEL	= 0x00;
static const uint32_t IRQMP_PENDING	= 0x04;
static const uint32_t IRQMP_BROADCAST	= 0x14;
static const uint32_t IRQMP_ASMP_CTRL	= 0x20;
static const uint32_t IRQMP_ICSEL0	= 0x24;
static const uint32_t IRQMP_ICSEL1	= 0x28;
static const uint32_t IRQMP_CPU0_MASK	= 0x40;
static const uint32_t IRQMP_CPU1_MASK	= 0x44;
static const uint32_t IRQMP_CPU0_FORCE	= 0x80;
static const uint32_t IRQMP_CPU1_FORCE	= 0x84;

/* the GR740 controller duplicates its register set on 4 KiB boundaries
 * (GR740-UM v2.10 ch. 21.2.1) and its ASMP control field NCTRL selects
 * the three additional internal controllers; the interrupt map registers
 * are the eight words at 0x300, each holding four 8-bit map entries
 * (ch. 21.3 Table 379)
 */

static const uint32_t GR740_IRQMP_WINDOW	= 0x1000;
static const uint32_t GR740_IRQMP_COUNT		= 4;
static const uint32_t GR740_IRQMP_MAP		= 0x300;
static const uint32_t GR740_IRQMP_MAP_WORDS	= 8;

#define GR740_IRQMP_ASMP_NCTRL	0x30000000	/* NCTRL = 3, four controllers */

/* GR712RC GPIO direction and interrupt-mask registers and the AHB status
 * pair the reset command clears (GR712RC-UM v2.17 ch. 14.3 Table 68 and
 * ch. 7.3, matching the GRGPIO and AHBSTAT cores)
 */

static const uint32_t GR712RC_GPIO1_DIR		= 0x80000908;
static const uint32_t GR712RC_GPIO1_IMASK	= 0x8000090c;
static const uint32_t GR712RC_GPIO2_DIR		= 0x80000a08;
static const uint32_t GR712RC_GPIO2_IMASK	= 0x80000a0c;
static const uint32_t GR712RC_AHBSTAT_BASE	= 0x80000f00;

/* GR716 GPTIMER0/1 offsets from the memory controller base, six APBUARTs
 * at a 0x1000 stride and the GPIO direction/interrupt-mask and AHB status
 * bases the reset command clears
 */

static const uint32_t GR716_GPTIMER0_OFFS	= 0x3000;
static const uint32_t GR716_GPTIMER1_OFFS	= 0x4000;

#define GR716_UART_COUNT			6

#define GR716_UART_STRIDE			0x1000

static const uint32_t GR716_GPIO0_DIR		= 0x8030c008;
static const uint32_t GR716_GPIO0_IMASK		= 0x8030c00c;
static const uint32_t GR716_GPIO1_DIR		= 0x8030d008;
static const uint32_t GR716_GPIO1_IMASK		= 0x8030d00c;
static const uint32_t GR716_AHBSTAT0_BASE	= 0x8000a000;
static const uint32_t GR716_AHBSTAT1_BASE	= 0x80306000;

/* APBUART control bits and the scaler the reset command loads: the
 * reset writes the scaler value 0x99999999, of which the low 12 bits are
 * the scaler field, and brings UART0 back up with the transmitter and
 * receiver enabled while the other instances stay disabled
 */
#define UART_CTRL_TE_RE		0x00000003

#define UART_CTRL_FL		0x00000800

#define UART_SCALER_RESET	0x99999999


/* determine the size of the RAM bank probed at the SRAM/SDRAM area base
 * (0x40000000) by sweeping the MCFG2 ram bank size field and planting a
 * marker in the last dword of each candidate bank; this is the SRAM side
 * of the area, not the SDRAM window at 0x60000000
 *
 * markers are written from the largest candidate downwards (the ram
 * aliases addresses beyond its physical size, so every marker outside the
 * real ram is overwritten by a later write), then read back from the
 * smallest candidate upwards with the matching bank size programmed; the
 * first read-back that differs from its own marker reveals the end of the
 * physical ram
 *
 * memctrl: the memory controller base address
 *
 * returns the ram bank size field (MCFG2 bits 12:9), or -1 if no ram is
 *	   present behind the area base
 */

static int ram_bank_size_detect(uint32_t memctrl)
{
	int field;

	uint32_t size;
	uint32_t sdram;


	sdram = soc_target_get(connected_cpu_type).sdram_start;

	/* the ram area must be writable at its base before sweeping */
	iowrite32(sdram,       0x01324567);
	iowrite32(sdram + 0x4, 0);

	if (ioread32(sdram) != 0x01324567)
		return -1;

	/* write sweep, largest candidate first */
	for (field = 15; field >= 0; field--) {
		size = 8192u << field;
		iowrite32(memctrl + MEMCTRL_MCFG2,
			 MEMCTRL_MCFG2_PROBE_BASE | (field << MCFG2_RAM_BANK_SIZE_SHIFT));
		iowrite32(sdram + size - 0x40, sdram + size - 0x40);
	}

	/* read sweep, smallest candidate first */
	for (field = 0; field <= 15; field++) {
		size = 8192u << field;
		iowrite32(memctrl + MEMCTRL_MCFG2,
			 MEMCTRL_MCFG2_PROBE_BASE | (field << MCFG2_RAM_BANK_SIZE_SHIFT));

		if (ioread32(sdram + size - 0x40) != sdram + size - 0x40)
			break;
	}

	/* the first failed read-back is one bank size above the real ram */
	return field - 1;
}


/* plant an address marker in every 1 MiB of the sdram window with the
 * given probe configuration programmed into the memory controller and
 * read the markers back from the base; the window aliases with the
 * period of the physical devices, and the first offset whose marker no
 * longer reads back reveals that period
 *
 * cfg: the memory controller configuration register address
 * probe: the configuration value with the oversize bank size set
 * sdram_base: the base of the sdram window
 *
 * returns the alias period in bytes, or 0 when the whole swept window
 *	   reads its own markers back
 */

static uint32_t sdram_alias_wrap(uint32_t cfg, uint32_t probe, uint32_t sdram_base)
{
	uint32_t addr;


	/* program the probe bank size and plant the markers, largest
	 * address first
	 */
	iowrite32(cfg, probe);
	for (addr = sdram_base + MEMCTRL_SDRAM_SWEEP_SIZE - 0x100000;
	     addr > sdram_base; addr -= 0x100000)
		iowrite32(addr, addr);
	iowrite32(sdram_base, sdram_base);

	/* read the markers back from the base to find the alias period */
	for (addr = sdram_base;
	     addr < sdram_base + MEMCTRL_SDRAM_SWEEP_SIZE && ioread32(addr) == addr;
	     addr += 0x100000)
		;

	if (addr >= sdram_base + MEMCTRL_SDRAM_SWEEP_SIZE)
		return 0;

	return addr - sdram_base;
}


/* read a word back from the sdram window by majority vote over several
 * reads; on this board an sdram read is sporadically answered with a
 * stale or corrupted word (for example 0x7f2bce9b between two identical
 * marker reads), so a single read cannot be trusted and the value that
 * most of the reads agree on is taken
 *
 * addr: the address to read
 *
 * returns the word value that the majority of the reads returned
 */

static uint32_t sdram_read_stable(uint32_t addr)
{
	int i;
	int j;
	int most;
	int count;

	uint32_t best;

	uint32_t val[5];


	for (i = 0; i < 5; i++)
		ioread32_buffer(addr, &val[i], 1);

	best = val[0];
	most = 0;
	for (i = 0; i < 5; i++) {
		count = 0;
		for (j = 0; j < 5; j++) {
			if (val[j] == val[i])
				count++;
		}

		if (count > most) {
			most = count;
			best = val[i];
		}
	}

	return best;
}


/* write a word into the sdram window and confirm that it reads back,
 * retrying the write when the device did not latch it; the sdram side
 * of this board intermittently drops or corrupts accesses, so the size
 * probe cannot rely on a single store
 *
 * addr: the address to write
 * val: the value to write
 *
 * returns true when the value read back, false when every attempt failed
 */

static bool sdram_write_word(uint32_t addr, uint32_t val)
{
	int i;


	for (i = 0; i < 6; i++) {
		iowrite32(addr, val);

		if (sdram_read_stable(addr) == val)
			return true;
	}

	return false;
}


/* find the alias period of the sdram window with the given probe
 * configuration by testing, for every power-of-two candidate, whether
 * an address one candidate above the window base still holds its own
 * marker after the base has been written; the true period makes the two
 * addresses share a cell, so the marker written at the base survives in
 * both and the upper address reads the base marker
 *
 * the probe needs only a handful of accesses per candidate, which keeps
 * it clear of the stale or corrupted words this board returns from long
 * back-to-back access bursts; the marker is planted and read through
 * the retrying helpers and a candidate is retried when neither marker
 * comes back
 *
 * memctrl: the memory controller base address
 * probe: the MCFG2 value to program for the probe
 * base: the base of the sdram window
 * limit: the size of the sdram window
 *
 * returns the alias period in bytes, or limit when no candidate aliases
 */

static uint32_t sdram_period_gr712rc(uint32_t memctrl, uint32_t probe, uint32_t base, uint32_t limit)
{
	int i;
	int hit;
	int retry;

	uint32_t val;
	uint32_t addr;
	uint32_t period;


	iowrite32(memctrl + MEMCTRL_MCFG2, probe);

	for (period = MCFG2_SDRAM_SIZE_STEP; period < limit; period <<= 1) {
		addr = base + period;
		hit = 0;
		for (retry = 0; retry < 8; retry++) {
			if (!sdram_write_word(addr, 0xa5a5a5a5))
				continue;

			if (!sdram_write_word(base, 0x5a5a5a5a))
				continue;

			for (i = 0; i < 2; i++) {
				val = sdram_read_stable(addr);
				if (val == 0x5a5a5a5a) {
					hit++;
					break;
				}

				if (val != 0xa5a5a5a5)
					break;
			}
		}

		/* a candidate is the period only when the base marker is
		 * seen at the upper address repeatedly; a single sighting
		 * can come from a corrupted read, which otherwise makes
		 * the reported size jump between runs
		 */
		if (hit >= 6)
			return period;
	}

	return limit;
}


/* re-run the SDRAM initialization sequence with a known state on the
 * address pin that drives bank address 1 (GRLIB-TN-0020): the sequence
 * the controller issues when the enable bit goes from 0 to 1 can end in
 * an invalid LOAD-MODE-REG command because the register behind that pin
 * is not reset, so the first enable is followed by a write to the first
 * sdram address, a disable and a second enable; the write forces the
 * pin low for the LOAD-MODE-REG of the second sequence
 *
 * memctrl: the memory controller base address
 */

static void sdram_sequence_gr712rc(uint32_t memctrl)
{
	uint32_t base;
	uint32_t mcfg2;

	struct timespec d;


	mcfg2 = MEMCTRL_MCFG2_PROBE_BASE | MCFG2_RMW |
		(ram_bank_field << MCFG2_RAM_BANK_SIZE_SHIFT);
	base = GR712RC_SDRAM_BASE;

	d.tv_sec  = 0;
	d.tv_nsec = 2000000;

	iowrite32(memctrl + MEMCTRL_MCFG2, mcfg2 & ~MCFG2_SDRAM_ENABLE);
	nanosleep(&d, NULL);
	iowrite32(memctrl + MEMCTRL_MCFG2, mcfg2 | MCFG2_SDRAM_ENABLE);
	nanosleep(&d, NULL);
	iowrite32(base, 0);
	nanosleep(&d, NULL);
	iowrite32(memctrl + MEMCTRL_MCFG2, mcfg2 & ~MCFG2_SDRAM_ENABLE);
	nanosleep(&d, NULL);
	iowrite32(memctrl + MEMCTRL_MCFG2, mcfg2 | MCFG2_SDRAM_ENABLE);
	nanosleep(&d, NULL);
}


/* map an SDRAM column size field to the bank size field that matches the
 * largest device the controller can address with that column count, i.e.
 * four banks of 32-bit words over 13 row-address bits
 *
 * col: the sdram column size field (MCFG2 bits 22:21)
 *
 * returns the sdram bank size field (MCFG2 bits 25:23)
 */

static int sdram_bank_field_for_col(int col)
{
	int field;

	uint32_t cols;
	uint32_t size;


	cols = 256u << col;
	size = cols * MCFG2_SDRAM_BANKS * MCFG2_SDRAM_WIDTH_BYTES * (1u << MCFG2_SDRAM_ROW_BITS);

	for (field = 0; field < MCFG2_SDRAM_BANK_SIZE_MAX; field++) {
		if (((4u << 20) << field) >= size)
			break;
	}

	return field;
}


/* count the populated SDRAM chip selects of the GR712RC memory window:
 * the measured alias period is the module span the chip selects share,
 * so the stride between two chip-select bases is that span divided by
 * the count; the largest count of the decode is tried first and accepted
 * only when a write to every upper chip-select base leaves the base
 * marker intact, which separates a board whose second chip select
 * answers from one whose single chip select is replicated over the whole
 * span (the FTMCTRL replays a device across the unpopulated part of the
 * window, so a marker alone does not prove a second device until the
 * first one is shown to be undisturbed)
 *
 * memctrl: the memory controller base address
 * base: the base of the sdram window
 * span: the measured module span in bytes
 * col: the sdram column size field kept by the period sweep
 *
 * returns the populated chip-select count, at least one
 */

static uint32_t sdram_chip_selects_gr712rc(uint32_t memctrl, uint32_t base, uint32_t span, int col)
{
	int k;
	int n;
	int cs;
	int field;

	uint32_t addr;
	uint32_t mark;
	uint32_t probe;
	uint32_t stride;


	/* the module span is shared by the chip selects, so the stride
	 * between two chip-select bases is the span divided by the count;
	 * the largest count of the decode is tried first and kept only
	 * when the base marker survives a write to every upper base
	 */
	for (n = MCFG2_SDRAM_CHIP_SELECTS; n >= 2; n--) {
		stride = span / (uint32_t)n;
		if (!stride || stride < MCFG2_SDRAM_SIZE_STEP)
			continue;

		for (cs = 0; cs < n; cs++) {
			addr = base + (uint32_t)cs * stride;
			if (addr >= base + MEMCTRL_SDRAM_WINDOW)
				break;
		}

		if (cs < n)
			continue;

		field = sdram_bank_field_for_col(col);

		probe = MEMCTRL_MCFG2_PROBE_BASE | MCFG2_RMW |
			(ram_bank_field << MCFG2_RAM_BANK_SIZE_SHIFT) |
			((uint32_t)field << MCFG2_SDRAM_BANK_SIZE_SHIFT) |
			(col << MCFG2_SDRAM_COL_SIZE_SHIFT);
		iowrite32(memctrl + MEMCTRL_MCFG2, probe);

		/* a real second chip select leaves the first one's cell
		 * untouched, so the base marker must survive a write to
		 * the upper base; a replicated single chip select instead
		 * makes the write land in the same cell and the base then
		 * reads the upper value; corruption makes a read unstable
		 * in either direction and a round is only accepted when
		 * the base marker is seen intact, so the probe errs toward
		 * the single chip select
		 */
		for (k = 0; k < 8; k++) {
			mark = 0x5a000000u | ((uint32_t)k << 8);
			if (!sdram_write_word(base, mark))
				continue;

			for (cs = 1; cs < n; cs++) {
				addr = base + (uint32_t)cs * stride;
				sdram_write_word(addr, ~mark);
			}

			if (sdram_read_stable(base) != mark)
				continue;

			if (sdram_read_stable(base) != mark)
				continue;

			if (sdram_read_stable(base) != mark)
				continue;

			if (sdram_read_stable(base) != mark)
				continue;

			return (uint32_t)n;
		}
	}

	return 1;
}


/* determine the column count of the SDRAM devices: the controller is
 * told to drive the largest column count and markers are planted at the
 * power-of-two word offsets that separate the column candidates, the
 * base marker last; a device with fewer column address bits ignores the
 * surplus lines and therefore returns the base marker from the first
 * offset that lies beyond its own column count, which is the smallest
 * offset seen to alias
 *
 * a device that really has the largest column count aliases at none of
 * the candidates and keeps the largest field; the reads are repeated
 * over several rounds so a single corrupted read cannot decide the
 * result
 *
 * memctrl: the memory controller base address
 * base: the base of the sdram window
 *
 * returns the sdram column size field (MCFG2 bits 22:21)
 */

static int sdram_col_size_detect(uint32_t memctrl, uint32_t base)
{
	int i;
	int col;
	int round;

	uint32_t val;
	uint32_t mark;
	uint32_t probe;

	int hits[MCFG2_SDRAM_COL_SIZE_MASK + 1];


	for (i = 0; i <= MCFG2_SDRAM_COL_SIZE_MASK; i++)
		hits[i] = 0;

	probe = (MEMCTRL_MCFG2_PROBE_BASE &
		 ~((uint32_t)MCFG2_SDRAM_COL_SIZE_MASK << MCFG2_SDRAM_COL_SIZE_SHIFT) &
		 ~(uint32_t)MCFG2_SDRAM_BANK_SIZE_MASK) |
		MCFG2_RMW | ((uint32_t)ram_bank_field << MCFG2_RAM_BANK_SIZE_SHIFT) |
		((uint32_t)MCFG2_SDRAM_COL_SIZE_MASK << MCFG2_SDRAM_COL_SIZE_SHIFT);
	iowrite32(memctrl + MEMCTRL_MCFG2, probe);

	for (round = 0; round < 8; round++) {
		mark = 0xc0de0000u | ((uint32_t)round << 8);

		for (i = MCFG2_SDRAM_COL_SIZE_MASK; i >= 0; i--)
			sdram_write_word(base + (0x400u << i), 0);

		if (!sdram_write_word(base, mark))
			continue;

		for (i = 0; i <= MCFG2_SDRAM_COL_SIZE_MASK; i++) {
			val = sdram_read_stable(base + (0x400u << i));
			if (val != mark)
				continue;

			hits[i]++;
			break;
		}
	}

	for (col = 0; col <= MCFG2_SDRAM_COL_SIZE_MASK; col++) {
		if (hits[col] >= 3)
			return col;
	}

	return MCFG2_SDRAM_COL_SIZE_MASK;
}


/* determine the size of the SDRAM behind the 0x60000000 window: the
 * bank size field alone does not describe a device, because the column
 * size field decides how many row address bits the controller drives
 * and therefore how much of the device is reachable, so the column size
 * is detected first and the period is then measured with the bank size
 * that matches it: four banks of 32-bit words over the 13 row-address
 * bits the controller drives at most, which is the largest span that
 * column count can cover
 *
 * the measured period is the module span the chip selects share, so the
 * populated chip-select count is determined next and the report carries
 * the count and the per-chip-select size rather than a single total
 *
 * every marker is planted and read through sdram_write_word and
 * sdram_read_stable because this board answers sdram accesses with
 * stale or corrupted words; the period probe keeps its access count low
 * and retries a candidate that comes back with neither marker
 *
 * memctrl: the memory controller base address
 *
 * returns the per-chip-select sdram bank size field (MCFG2 bits 25:23),
 *	   or -1 if no SDRAM is present behind the window base
 */

static int sdram_bank_size_detect(uint32_t memctrl)
{
	int col;
	int field;

	uint32_t cs;
	uint32_t best;
	uint32_t probe;
	uint32_t sdram;


	sdram = GR712RC_SDRAM_BASE;

	/* bring the devices through their power-up sequence before the
	 * window is used for the first time after a reset
	 */
	sdram_sequence_gr712rc(memctrl);

	/* the sdram window must be writable at its base before probing */
	if (!sdram_write_word(sdram, sdram))
		return -1;

	col = sdram_col_size_detect(memctrl, sdram);
	sdram_col_field = col;

	field = sdram_bank_field_for_col(col);
	probe = (MEMCTRL_MCFG2_PROBE_BASE &
		 ~((uint32_t)MCFG2_SDRAM_COL_SIZE_MASK << MCFG2_SDRAM_COL_SIZE_SHIFT) &
		 ~(uint32_t)MCFG2_SDRAM_BANK_SIZE_MASK) |
		MCFG2_RMW | ((uint32_t)ram_bank_field << MCFG2_RAM_BANK_SIZE_SHIFT) |
		((uint32_t)field << MCFG2_SDRAM_BANK_SIZE_SHIFT) |
		((uint32_t)col << MCFG2_SDRAM_COL_SIZE_SHIFT);
	best = sdram_period_gr712rc(memctrl, probe, sdram, MEMCTRL_SDRAM_WINDOW);

	/* the alias period is the module span the two chip selects share;
	 * the populated count splits it into the per-chip-select size, and
	 * the report keeps the two figures apart so a board with a single
	 * device is not given a phantom second one
	 */
	cs = sdram_chip_selects_gr712rc(memctrl, sdram, best, sdram_col_field);

	sdram_cs_count = cs;
	sdram_cs_mb    = (best / cs) >> 20;
	sdram_total_mb = best >> 20;

	for (field = 0; field < MCFG2_SDRAM_BANK_SIZE_MAX; field++) {
		if (((4u << 20) << field) >= (best / cs))
			break;
	}

	return field;
}


/* determine whether the GR712RC on-chip FT AHB SRAM is present from its
 * plug and play entry, without the marker sweep of ftahbram_size_detect():
 * a -ni attach reads plug n' play but does not touch the memory, so the
 * wash can still host its program there (GR712RC-UM v2.17 ch. 6)
 *
 * returns the size of the on-chip FT AHB SRAM in bytes, or 0 if absent
 */

static uint32_t ftahbram_size_pnp(void)
{
	uint32_t i;
	uint32_t n;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	n = ambapp_scan(AHB_PNP & ~AMBA_CONF_AREA, AMBAPP_VENDOR_GAISLER, AMBAPP_GAISLER_FTAHBRAM,
			AMBAPP_VISIT_AHBSLAVE | AMBAPP_VISIT_APBSLAVE, devs, AMBAPP_IDENT_MAX);

	for (i = 0; i < n; i++) {
		if (devs[i].device == AMBAPP_GAISLER_FTAHBRAM)
			return GR712RC_FTAHBRAM_SIZE;
	}

	return 0;
}


/* decode the GR712RC SRAM and SDRAM geometry from the MCFG2 register, so
 * a -ni attach and every later mcfg2 write use the configuration the
 * memory controller actually holds instead of the values probed at init
 */

static void mcfg_geometry_read(void)
{
	uint32_t mcfg2;
	uint32_t memctrl;


	memctrl = soc_target_get(connected_cpu_type).memctrl;
	mcfg2 = ioread32(memctrl + MEMCTRL_MCFG2);

	ram_bank_field   = (mcfg2 >> MCFG2_RAM_BANK_SIZE_SHIFT) & 0xf;
	sdram_size_field = (mcfg2 >> MCFG2_SDRAM_BANK_SIZE_SHIFT) & 0x7;
	sdram_col_field  = (mcfg2 >> MCFG2_SDRAM_COL_SIZE_SHIFT) & MCFG2_SDRAM_COL_SIZE_MASK;
	sdram_detected   = (mcfg2 & MCFG2_SDRAM_ENABLE) != 0;
	sdram_total_mb   = MCFG2_SDRAM_CHIP_SELECTS * (4u << sdram_size_field);
	if (sdram_total_mb > (MEMCTRL_SDRAM_WINDOW >> 20))
		sdram_total_mb = MEMCTRL_SDRAM_WINDOW >> 20;
}


/* determine the size of the GR712RC on-chip FT AHB SRAM at 0xa0000000
 * by planting an address marker at every 64 KiB stride and reading it
 * back from the base; the first stride that no longer reads its own
 * marker is the size of the area (192 KiB: 0xa0000000, 0xa0010000 and
 * 0xa0020000 read back, 0xa0030000 reads 0)
 *
 * returns the detected size in bytes, or 0 if no FTAHBRAM is present
 */

static uint32_t ftahbram_size_detect(void)
{
	uint32_t base;
	uint32_t offs;
	uint32_t size;


	base = GR712RC_FTAHBRAM_BASE;

	/* the area must be writable at its base before sweeping */
	iowrite32(base, base);

	if (ioread32(base) != base)
		return 0;

	/* plant markers at every candidate 64 KiB stride, largest first */
	for (offs = 0x30000; offs >= 0x10000; offs -= 0x10000)
		iowrite32(base + offs, base + offs);

	/* read the markers back from the base; the first stride that no
	 * longer reads its own marker reveals the size (the 192 KiB area
	 * stops at 0xa002ffff: 0xa0030000 reads 0)
	 */
	for (size = 0; size < 0x40000 && ioread32(base + size) == base + size; size += 0x10000)
		;

	/* clear the markers planted over the area */
	for (offs = 0; offs < size; offs += 0x10000)
		iowrite32(base + offs, 0);

	return size;
}


/* determine the GR740 SDRAM size over the 0x0 window with the same
 * alias-sweep mechanics as the GR712RC probe above, against the MMCTRL
 * SDCFG1 register instead (GR740-UM v2.10 ch. 10.6, Table 95): the
 * running configuration is preserved and only the bank size field is
 * enlarged for the probe, and the refresh enable (rf) of section 10.4.2
 * is set when the controller is not running yet, with the command field
 * cleared first as required by section 10.4.8
 *
 * with the preserved column size the alias period is one quarter of the
 * per-chip-select size as on the GR712RC; the bank size field encodes
 * 4 MiB * 2^field per chip select in half-width mode and 8 MiB * 2^field
 * in full-width mode, where the read-only 64-bit bus indicator (bit 15)
 * picks the scaling, so the field is the base-2 logarithm of the period
 * in MiB minus one in full-width mode
 *
 * sdcfg1: the probe configuration read back for the finals, with
 *		 the bank size field cleared and the refresh enabled
 *
 * returns the sdram bank size field (SDCFG1 bits 25:23), or -1 if no
 *	   SDRAM is present behind the window base
 */

static int gr740_sdram_size_detect(uint32_t *sdcfg1)
{
	int field;

	uint32_t size;
	uint32_t sdcfg;

	struct timespec d;


	sdcfg = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1);
	sdcfg &= ~(MMCTRL_SDCFG1_CMD_MASK | MMCTRL_SDCFG1_BSZ_MASK);
	if (!(sdcfg & MMCTRL_SDCFG1_RF)) {
		sdcfg |= MMCTRL_SDCFG1_RF;
		iowrite32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1, sdcfg);
		/* let the automatic initialization sequence of 10.4.2
		 * settle before probing the window
		 */
		d.tv_sec  = 0;
		d.tv_nsec = 2000000;
		nanosleep(&d, NULL);
	}

	(*sdcfg1) = sdcfg;

	/* the sdram window must be writable at its base before sweeping */
	iowrite32(GR740_SDRAM_BASE,       0x01324567);
	iowrite32(GR740_SDRAM_BASE + 0x4, 0);

	if (ioread32(GR740_SDRAM_BASE) != 0x01324567)
		return -1;

	size = sdram_alias_wrap(GR740_MMCTRL_BASE + MMCTRL_SDCFG1,
				sdcfg | (MCFG2_SDRAM_BANKSZ_PROBE << MMCTRL_SDCFG1_BSZ_SHIFT),
				GR740_SDRAM_BASE);
	if (!size)
		return -1;

	/* the alias period in MiB is a power of two; its base-2 logarithm
	 * is the half-width bank size field, one less in full-width mode
	 */
	for (field = 0; size > 1; field++)
		size >>= 1;
	field -= 20;

	if (sdcfg & MMCTRL_SDCFG1_64BIT)
		field--;

	if (field < 0 || field > 7)
		return -1;

	/* the alias period is a quarter of the per-chip-select size */
	return field;
}


/* count the populated chip selects of the decoded SDRAM window at the
 * programmed per-chip-select size: plant an address marker at the base
 * of every chip-select range of the decode (Table 85; four ranges at
 * the per-chip-select stride, or two at twice the stride in double
 * chip-select mode), then count the ranges that read their marker back;
 * a range without memory behind it echoes the preceding write data on
 * the data bus until other activity releases it, so only the delayed
 * read-back of the second pass separates the populated ranges from
 * phantom ones; the GR740 decode wraps beyond the decoded window, so
 * the total follows as the per-chip-select size times the populated
 * count, measured directly instead of guessing the board population
 * from the DCS bit; with the L2 cache bypassed, only the lower 256 MiB
 * read their markers back (two populated 128 MiB chip selects, the rest
 * of the first 512 MiB window reading zero)
 *
 * per_cs_mb: the per-chip-select size in MiB
 * sd2: the SDCFG2 value, for the double chip-select mode bit
 *
 * returns the populated chip-select count
 */

static uint32_t mmctrl_sdram_populated(uint32_t per_cs_mb, uint32_t sd2)
{
	uint32_t n;
	uint32_t addr;
	uint32_t base;
	uint32_t addr_mb;
	uint32_t step_mb;
	uint32_t populated;


	step_mb = per_cs_mb;
	n = 4;

	if (sd2 & MMCTRL_SDCFG2_DCS) {
		step_mb *= 2;
		n = 2;
	}

	/* plant the markers at every base, then read all of them back */
	for (base = 0; base < n; base++) {
		addr_mb = base * step_mb;
		if (addr_mb >= (MMCTRL_SDRAM_WINDOW >> 20))
			break;

		addr = addr_mb << 20;
		iowrite32(addr, addr);
	}
	populated = 0;
	for (base = 0; base < n; base++) {
		addr_mb = base * step_mb;
		if (addr_mb >= (MMCTRL_SDRAM_WINDOW >> 20))
			break;

		addr = addr_mb << 20;
		if (ioread32(addr) == addr) {
			populated++;
			iowrite32(addr, 0);
		}
	}

	return populated;
}


/* the decoded SDRAM total on the GR740: the per-chip-select size
 * (4 MiB * 2^field in half-width mode, 8 MiB * 2^field in full-width
 * mode, chosen by the 64-bit bus indicator of Table 95) times the
 * populated chip-select count, capped at the 2 GiB window
 *
 * bsz: the sdram bank size field read from SDCFG1
 * sd1: the SDCFG1 value the field was read from
 * populated: the populated chip-select count of the decode
 *
 * returns the total SDRAM size in MiB
 */

static uint32_t mmctrl_sdram_size(uint32_t bsz, uint32_t sd1, uint32_t populated)
{
	uint32_t sdram_mb;


	if (sd1 & MMCTRL_SDCFG1_64BIT)
		sdram_mb = 8u << bsz;
	else
		sdram_mb = 4u << bsz;

	sdram_mb *= populated;
	if (sdram_mb > (MMCTRL_SDRAM_WINDOW >> 20))
		sdram_mb = MMCTRL_SDRAM_WINDOW >> 20;

	return sdram_mb;
}


/* bypass the GR740 L2 cache around the SDRAM size probes: while the
 * cache is enabled the copy-back policy answers the read-back of a
 * freshly written address from the cache line, so a probe of an
 * unpopulated chip-select range would count a phantom chip select even
 * though no SDRAM backs the address; the pre-probe L2CC value is
 * returned for the paired restore
 */

static uint32_t mmctrl_l2_bypass(void)
{
	uint32_t l2cc;


	l2cc = ioread32(GR740_L2_BASE);
	if (!(l2cc & L2CC_EN))
		return 0;

	iowrite32(GR740_L2_BASE, l2cc & ~L2CC_EN);

	return l2cc;
}


/* restore the L2CC value saved by mmctrl_l2_bypass after the probes; a
 * value read back with the cache already disabled stays as-is
 */

static void mmctrl_l2_restore(uint32_t l2cc)
{
	if (l2cc & L2CC_EN)
		iowrite32(GR740_L2_BASE, l2cc);
}


/* probe the system clock frequency with the GPTIMER: the scaler is
 * programmed so the timers tick at sysclk / 10, timer 1 counts down from
 * 0xffffffff with the debug-mode freeze disabled, and the number of ticks
 * between two counter reads (separated by a fixed host-side wait) is
 * divided by the host-side elapsed time
 *
 * timers: the first general-purpose timer unit base address
 *
 * returns the system clock frequency in Hz, or 0 on failure
 */

static uint32_t clock_frequency_probe(uint32_t timers)
{
	uint32_t c0;
	uint32_t c1;
	uint32_t scaler;

	uint64_t freq;
	uint64_t elapsed;

	struct timespec t0;
	struct timespec t1;
	struct timespec sleep;


	/* timers tick at sysclk / 10 */
	scaler = 9;
	iowrite32(timers + GPTIMER_SCALER_RELOAD, scaler);
	iowrite32(timers + GPTIMER_TIMER1_RELOAD, 0xffffffff);
	iowrite32(timers + GPTIMER_CONFIG,        GPTIMER_CONFIG_DF);
	iowrite32(timers + GPTIMER_TIMER1_CTRL,   GPTIMER_TIMER_CTRL_EN | GPTIMER_TIMER_CTRL_LD);

	c0 = ioread32(timers + GPTIMER_TIMER1_COUNT);
	clock_gettime(CLOCK_MONOTONIC, &t0);

	/* keep the measurement window long enough that the jitter of the
	 * debug link does not dominate the tick count
	 */
	sleep.tv_sec  = 0;
	sleep.tv_nsec = 500000000;
	nanosleep(&sleep, NULL);

	c1 = ioread32(timers + GPTIMER_TIMER1_COUNT);
	clock_gettime(CLOCK_MONOTONIC, &t1);

	if (c1 == c0)
		return 0;

	elapsed = (uint64_t)(t1.tv_sec - t0.tv_sec) * 1000000000
		  + (uint64_t)(t1.tv_nsec - t0.tv_nsec);
	if (elapsed == 0)
		return 0;

	freq = (uint64_t)(c0 - c1) * (scaler + 1) * 1000000000 / elapsed;

	/* the console reports and uses the frequency in whole MHz, and the
	 * measurement window leaves a sub-MHz error (249.9 MHz for the GR740
	 * 250 MHz clock), so the result is rounded to the nearest MHz
	 */
	return (uint32_t)((freq + 500000) / 1000000 * 1000000);
}


/* leave one timer unit in the attach state: the scaler is reloaded from
 * the given value, every timer counter and reload is cleared and the
 * first timer of a tick unit is started with the restart bit.  The
 * configuration register is forced to 0x100 (separate interrupts, timer
 * freeze enabled) only for the unit that drives the system tick; the
 * feature bits stay as the hardware reports them.
 *
 * base: the timer unit base address
 * reload: the scaler reload value
 * tick: true for the unit used as the system tick
 * set_config: true when the configuration register is written
 */

static void timer_unit_attach(uint32_t base, uint32_t reload, bool tick, bool set_config)
{
	uint32_t i;
	uint32_t ctrl;
	uint32_t count;
	uint32_t config;
	uint32_t offset;


	if (set_config)
		iowrite32(base + GPTIMER_CONFIG, 0x100);

	iowrite32(base + GPTIMER_SCALER_RELOAD, reload);

	config = ioread32(base + GPTIMER_CONFIG);
	count = config & GPTIMER_TIMER_COUNT_MASK;

	for (i = 0; i < count; i++) {
		offset = GPTIMER_TIMER1_COUNT + i * GPTIMER_TIMER_STRIDE;
		iowrite32(base + offset,     0xffffffff);
		iowrite32(base + offset + 4, 0xffffffff);

		if (tick && i == 0)
			ctrl = 0x3;
		else
			ctrl = 0x0;

		iowrite32(base + offset + 8, ctrl);
	}
}


/* leave the timer units in the attach state: the measured clock is
 * programmed as the 1 MHz scaler of the system tick unit, and every other
 * timer unit of the GR740 is parked with the scaler at 0xffff and all
 * timers stopped
 */

static void timers_attach(void)
{
	uint32_t base;
	uint32_t unit;
	uint32_t scaler;


	if (target_sysclk < 1000000)
		return;

	scaler = target_sysclk / 1000000 - 1;

	if (connected_cpu_type == GR712RC) {
		base = soc_target_get(connected_cpu_type).memctrl;

		timer_unit_attach(base + GPTIMER_BASE_OFFS, scaler, true, true);
		timer_unit_attach(GRTIMER_BASE,             scaler, true, false);

		return;
	}

	if (connected_cpu_type == GR716) {
		base = soc_target_get(connected_cpu_type).memctrl;

		timer_unit_attach(base + GR716_GPTIMER0_OFFS, scaler, true,  true);
		timer_unit_attach(base + GR716_GPTIMER1_OFFS, 0xffff, false, false);

		return;
	}

	timer_unit_attach(GR740_GPTIMER0_BASE, scaler, true, true);
	for (unit = 1; unit < GR740_GPTIMER_COUNT; unit++) {
		timer_unit_attach(GR740_GPTIMER0_BASE + unit * GR740_GPTIMER_STRIDE,
				  0xffff, false, false);
	}
}


/* write the final GR712RC memory controller configuration (MCFG1-4) and
 * verify the registers by reading them back, at the end of memory setup
 * and again before every run; the MCFG4 value is written by the init path
 * only (the run preparation rewrites MCFG1-3, MCFG4 retaining its final
 * init value)
 */

static void mcfg_write_verify_gr712rc(void)
{
	uint32_t i;
	uint32_t mcfg2;
	uint32_t memctrl;

	uint32_t mcfg[4];

	static const uint32_t mcfg_offsets[4] = {
		MEMCTRL_MCFG1, MEMCTRL_MCFG2, MEMCTRL_MCFG3, MEMCTRL_MCFG4
	};


	memctrl = soc_target_get(connected_cpu_type).memctrl;

	mcfg2 = MEMCTRL_MCFG2_PROBE_BASE |
		(ram_bank_field << MCFG2_RAM_BANK_SIZE_SHIFT) | MCFG2_RMW;

	if (sdram_detected) {
		mcfg2 |= (sdram_size_field << MCFG2_SDRAM_BANK_SIZE_SHIFT) |
			 (sdram_col_field << MCFG2_SDRAM_COL_SIZE_SHIFT);
	} else {
		mcfg2 &= ~MCFG2_SDRAM_ENABLE;
	}

	mcfg[0] = 0x1803c0ff;
	mcfg[1] = mcfg2;
	mcfg[2] = 0x0826e0d6;

	if (edac_enabled)
		mcfg[2] |= MCFG3_EDAC_ENABLE;

	mcfg[3] = 0x000000d6;

	for (i = 0; i < 4; i++) {
		iowrite32(memctrl + mcfg_offsets[i], mcfg[i]);

		if (ioread32(memctrl + mcfg_offsets[i]) != mcfg[i]) {
			printf("WARNING: MCFG%u write-back mismatch\n", i + 1);
			break;
		}
	}
}


/* write the final GR740 memory controller configuration (SDCFG1/2) and
 * verify the registers by reading them back; the finals are the probe
 * configuration with the detected bank size field, keeping the
 * boot-programmed timing and column-size fields, and the clock-enable
 * bit of Table 96 (30) is driven for correct operation
 */

static void mmctrl_write_verify(void)
{
	uint32_t sd1;
	uint32_t sd2;


	sd1 = mmctrl_sdcfg1_config;
	sd2 = mmctrl_sdcfg2_config;

	iowrite32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1, sd1);

	if (ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1) != sd1) {
		printf("WARNING: SDCFG1 write-back mismatch\n");

		return;
	}

	iowrite32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2, sd2);

	if (ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2) != sd2)
		printf("WARNING: SDCFG2 write-back mismatch\n");
}


/* enable the BCH EDAC of the GR740 FTMCTRL by setting the RAM and PROM
 * EDAC enable bits of its MCFG3 register, so the reset command
 * re-asserts them with the rest of the FTMCTRL configuration; the rest
 * of the register keeps the boot firmware value (the GR740 SDRAM
 * controller is the MMCTRL, which has no BCH EDAC enable)
 */

static void ftmctrl_edac_enable(void)
{
	uint32_t mcfg3;
	uint32_t memctrl;


	memctrl = soc_target_get(connected_cpu_type).memctrl;

	mcfg3 = ioread32(memctrl + MEMCTRL_MCFG3) | MCFG3_EDAC_ENABLE;
	iowrite32(memctrl + MEMCTRL_MCFG3, mcfg3);
}


/* keep the FTMCTRL configuration registers as the stored reset values
 * the mcfg1/2/3 commands print and the reset command re-asserts; slots
 * 0-2 are MCFG1-3 on every target, slots 3-5 the GR740 MCFG5-7 (the
 * GR712RC FTMCTRL114 has no such registers and the GR716 path reads
 * MCFG1-3 only)
 */

static void mcfg_reset_value_seed(uint32_t memctrl)
{
	mcfg_reset_value[0] = ioread32(memctrl + MEMCTRL_MCFG1);
	mcfg_reset_value[1] = ioread32(memctrl + MEMCTRL_MCFG2);
	mcfg_reset_value[2] = ioread32(memctrl + MEMCTRL_MCFG3);

	if (connected_cpu_type != GR740)
		return;

	mcfg_reset_value[3] = ioread32(memctrl + MEMCTRL_MCFG5);
	mcfg_reset_value[4] = ioread32(memctrl + MEMCTRL_MCFG6);
	mcfg_reset_value[5] = ioread32(memctrl + MEMCTRL_MCFG7);
}


/* re-assert the detected memory controller finals before a run: MCFG1-4
 * on the GR712RC FTMCTRL114, the SDCFG1/2 on the GR740 MMCTRL
 */

static void mcfg_write_verify(void)
{
	if (connected_cpu_type == GR712RC) {
		mcfg_write_verify_gr712rc();

		return;
	}

	mmctrl_write_verify();
}


/* decode and report the memory controller configuration registers as read
 * back on the FTMCTRL114 (GR712RC-UM v2.17 ch. 5.13, tables 29-32); the
 * 0b11 i/o bus width of MCFG1 is not documented by the manual and is
 * reported raw
 */

static void mcfg_state_report(void)
{
	uint32_t i;
	uint32_t n;
	uint32_t bsz;
	uint32_t colsz;
	uint32_t memctrl;
	uint32_t ram_width;
	uint32_t prom_width;
	uint32_t rombank_mb;

	const char *sdram_state;

	uint32_t mcfg[4];

	static const uint32_t mcfg_offsets[4] = {
		MEMCTRL_MCFG1, MEMCTRL_MCFG2, MEMCTRL_MCFG3, MEMCTRL_MCFG4
	};


	memctrl = soc_target_get(connected_cpu_type).memctrl;

	for (i = 0; i < 4; i++)
		mcfg[i] = ioread32(memctrl + mcfg_offsets[i]);

	/* MCFG1 fields (table 29): prom width (9:8), i/o width (28:27),
	 * i/o waitstates (23:20), prom bank size (17:14, 0 = 256 MiB,
	 * otherwise 8 KiB * 2^field), prom write/read waitstates (7:4/3:0,
	 * twice the field value)
	 */
	n = (mcfg[0] >> 14) & 0xf;

	if (((mcfg[0] >> 8) & 3) == 2)
		prom_width = 32;
	else
		prom_width = 8;

	if (n)
		rombank_mb = (8192u << n) >> 20;
	else
		rombank_mb = 256;

	printf(" MCFG1    %#x prom %u-bit iobusw %#x, io ws %u, "
	       "prom ws %u/%u, rombank %u MiB\n",
	       mcfg[0],
	       prom_width,
	       (mcfg[0] >> 27) & 3,
	       (mcfg[0] >> 20) & 0xf,
	       ((mcfg[0] >> 4) & 0xf) * 2,
	       (mcfg[0] & 0xf) * 2,
	       rombank_mb);
	printf("          pbrdy %u abrdy %u ibrdy %u bexcn %u "
	       "ioen %u pwen %u\n",
	       (mcfg[0] >> 30) & 1, (mcfg[0] >> 29) & 1,
	       (mcfg[0] >> 26) & 1, (mcfg[0] >> 25) & 1,
	       (mcfg[0] >> 19) & 1, (mcfg[0] >> 11) & 1);

	/* MCFG2 fields (table 30): sdram refresh (31), trp (30), tRFC
	 * (29:27), cas (26), bank size per chip select (25:23), column
	 * size (22:21, 4096 only for bank size 7), command (20:19, reads
	 * back 0), enable (14), ram bank size (12:9), rmw (6), ram width
	 * (5:4, "1X" = 32), write/read waitstates (3:2/1:0)
	 */
	bsz   = (mcfg[1] >> 23) & 7;
	colsz = (mcfg[1] >> 21) & 3;
	if (colsz == 3 && bsz == 7)
		colsz = 4096;
	else
		colsz = 256u << colsz;

	if ((mcfg[1] >> 14) & 1)
		sdram_state = "on";
	else
		sdram_state = "off";

	if ((mcfg[1] >> 5) & 1)
		ram_width = 32;
	else
		ram_width = 8;

	printf(" MCFG2    %#x sdram %s %u MiB/cs %u col, "
	       "ram %u-bit %u MiB, ws %u/%u, rmw %u\n",
	       mcfg[1], sdram_state,
	       4u << bsz, colsz,
	       ram_width,
	       (8192u << ((mcfg[1] >> 9) & 0xf)) >> 20,
	       ((mcfg[1] >> 2) & 3), mcfg[1] & 3,
	       (mcfg[1] >> 6) & 1);
	printf("          trp %u clk, trfc %u clk, cas %u clk, cmd %u\n",
	       ((mcfg[1] >> 30) & 1) + 2, ((mcfg[1] >> 27) & 7) + 3,
	       ((mcfg[1] >> 26) & 1) + 2, (mcfg[1] >> 19) & 3);

	/* MCFG3 fields (table 31): rse (28), refresh counter (26:12),
	 * wb/rb/re/pe (11/10/9/8), tcb (7:0); the period between
	 * auto-refresh commands is (reload + 1) / sysclk
	 */
	printf(" MCFG3    %#x refresh %u, tcb %#x, rse %u, "
	       "wb %u rb %u re %u pe %u\n",
	       mcfg[2], (mcfg[2] >> 12) & 0x7fff, mcfg[2] & 0xff,
	       (mcfg[2] >> 28) & 1, (mcfg[2] >> 11) & 1,
	       (mcfg[2] >> 10) & 1, (mcfg[2] >> 9) & 1,
	       (mcfg[2] >> 8) & 1);

	/* MCFG4 fields (table 32): wb (16), tcb (15:0) */
	printf(" MCFG4    %#x tcb %#x, wb %u\n", mcfg[3], mcfg[3] & 0xffff, (mcfg[3] >> 16) & 1);
}


/* decode and report the GR740 memory controller configuration registers
 * as read back on the MMCTRL (GR740-UM v2.10 ch. 10.6, tables 95-96):
 * the bank size field (25:23) encodes the decoded size of each chip
 * select (Table 85), the column size (22:21) counts 4096 only for bank
 * size 7, the timing fields follow Table 83, and the reported total
 * follows the populated chip-select count measured at init
 */

static void mmctrl_state_report(void)
{
	uint32_t bsz;
	uint32_t sd1;
	uint32_t sd2;
	uint32_t colsz;
	uint32_t sdram_mb;
	uint32_t bus_width;
	uint32_t per_cs_mb;

	const char *bus_mode;


	sd1 = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1);
	sd2 = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2);

	bsz   = (sd1 >> 23) & 7;
	colsz = (sd1 >> 21) & 3;
	if (colsz == 3) {
		if (bsz == 7)
			colsz = 4096;
		else
			colsz = 2048;
	} else {
		colsz = 256u << colsz;
	}

	sdram_mb = mmctrl_sdram_size(bsz, sd1, mmctrl_populated_cs);

	if (sd1 & MMCTRL_SDCFG1_64BIT) {
		bus_mode  = "full";
		per_cs_mb = 8u << bsz;
		bus_width = 64;
	} else {
		bus_mode  = "half";
		per_cs_mb = 4u << bsz;
		bus_width = 32;
	}

	/* SDCFG1 fields (Table 95): rf (31), trp (30, 2 + field clocks),
	 * trfc (29:27, 3 + field clocks), tc (26, 2 + field clocks),
	 * bank size per chip select (25:23), column size (22:21), command
	 * (20:18), 64-bit bus indicator (15, read-only), refresh reload
	 * (14:0, period (reload + 1) / memclk)
	 */
	printf(" SDCFG1   %#x rf %u %s %u MiB/cs (%u MiB) %u col, "
	       "%u-bit bus, cas %u trp %u trfc %u, cmd %u, rfld %u\n",
	       sd1, (sd1 >> 31) & 1,
	       bus_mode,
	       per_cs_mb, sdram_mb,
	       colsz, bus_width,
	       ((sd1 >> 26) & 1) + 2, ((sd1 >> 30) & 1) + 2,
	       ((sd1 >> 27) & 7) + 3, (sd1 >> 18) & 7, sd1 & 0x7fff);

	/* SDCFG2 fields (Table 96): ce (30), en2t (15), dcs (14), bpark
	 * (13)
	 */
	printf(" SDCFG2   %#x ce %u en2t %u dcs %u bpark %u\n",
	       sd2, (sd2 >> 30) & 1, (sd2 >> 15) & 1,
	       (sd2 >> 14) & 1, (sd2 >> 13) & 1);
}


/* report the state of the peripheral blocks read back at the end of init:
 * the scaler, configuration and timer registers of the GRTIMER, the
 * IRQMP masks and the memory controller finals
 */

static void boot_peripheral_report(void)
{
	uint32_t base;
	uint32_t irqmp;
	uint32_t config;
	uint32_t t1_ctrl;
	uint32_t t2_ctrl;
	uint32_t t1_count;
	uint32_t t2_count;
	uint32_t t1_reload;
	uint32_t t2_reload;
	uint32_t scaler_value;
	uint32_t scaler_reload;


	base  = GRTIMER_BASE;
	irqmp = soc_target_get(connected_cpu_type).irqmp;

	scaler_value  = ioread32(base + GRTIMER_SCALER_VALUE);
	scaler_reload = ioread32(base + GRTIMER_SCALER_RELOAD);
	config        = ioread32(base + GRTIMER_CONFIG);
	t1_count      = ioread32(base + GRTIMER_T1_COUNT);
	t1_reload     = ioread32(base + GRTIMER_T1_RELOAD);
	t1_ctrl       = ioread32(base + GRTIMER_T1_CTRL);
	t2_count      = ioread32(base + 0x20);
	t2_reload     = ioread32(base + 0x24);
	t2_ctrl       = ioread32(base + 0x28);

	printf("Boot peripheral state:\n");
	printf(" GRTIMER  scaler %#x/%#x config %#x\n", scaler_value, scaler_reload, config);
	printf("          timer1 %#x/%#x ctrl %#x\n", t1_count, t1_reload, t1_ctrl);
	printf("          timer2 %#x/%#x ctrl %#x\n", t2_count, t2_reload, t2_ctrl);
	printf(" IRQMP    mask %#x/%#x force %#x/%#x\n",
	       ioread32(irqmp + IRQMP_CPU0_MASK),
	       ioread32(irqmp + IRQMP_CPU1_MASK),
	       ioread32(irqmp + IRQMP_CPU0_FORCE),
	       ioread32(irqmp + IRQMP_CPU1_FORCE));
	mcfg_state_report();
}


/* report the GR740 peripheral state read back at the end of init: the
 * scaler, configuration and timer registers of GPTIMER0 (the scaler and
 * timer offsets match the GR712RC timer blocks, GR740-UM v2.10 ch. 20
 * figure 36; the registers are only read back, no timer is armed), the
 * IRQMP masks and the memory controller finals
 */

static void gr740_peripheral_report(void)
{
	uint32_t base;
	uint32_t irqmp;
	uint32_t config;
	uint32_t t1_ctrl;
	uint32_t t2_ctrl;
	uint32_t t1_count;
	uint32_t t2_count;
	uint32_t t1_reload;
	uint32_t t2_reload;
	uint32_t scaler_value;
	uint32_t scaler_reload;


	base  = GR740_GPTIMER0_BASE;
	irqmp = soc_target_get(connected_cpu_type).irqmp;

	scaler_value  = ioread32(base + GRTIMER_SCALER_VALUE);
	scaler_reload = ioread32(base + GPTIMER_SCALER_RELOAD);
	config        = ioread32(base + GPTIMER_CONFIG);
	t1_count      = ioread32(base + GPTIMER_TIMER1_COUNT);
	t1_reload     = ioread32(base + GPTIMER_TIMER1_RELOAD);
	t1_ctrl       = ioread32(base + GPTIMER_TIMER1_CTRL);
	t2_count      = ioread32(base + 0x20);
	t2_reload     = ioread32(base + 0x24);
	t2_ctrl       = ioread32(base + 0x28);

	printf("Boot peripheral state:\n");
	printf(" GPTIMER0 scaler %#x/%#x config %#x\n", scaler_value, scaler_reload, config);
	printf("          timer1 %#x/%#x ctrl %#x\n", t1_count, t1_reload, t1_ctrl);
	printf("          timer2 %#x/%#x ctrl %#x\n", t2_count, t2_reload, t2_ctrl);
	printf(" IRQMP    mask %#x/%#x force %#x/%#x\n",
	       ioread32(irqmp + IRQMP_CPU0_MASK),
	       ioread32(irqmp + IRQMP_CPU1_MASK),
	       ioread32(irqmp + IRQMP_CPU0_FORCE),
	       ioread32(irqmp + IRQMP_CPU1_FORCE));
	mmctrl_state_report();
}


/* memory controller and peripheral setup for the GR712RC: make sure all
 * timers are stopped (in particular the watchdog), detect the RAM (SRAM)
 * bank size and the SDRAM size over the 0x60000000 window, re-assert the
 * memory controller finals and report the system clock and the peripheral
 * state at the end of init
 */

static void init_core_gr712rc(void)
{
	int field;

	uint32_t sysclk;
	uint32_t base_address;


	base_address = soc_target_get(connected_cpu_type).memctrl;

	/* make sure all timers are stopped, in particular timer 4 (watchdog) */
	iowrite32(base_address + GPTIMER_BASE_OFFS + GPTIMER_TIMER1_CTRL, 0);
	iowrite32(base_address + GPTIMER_BASE_OFFS + GPTIMER_TIMER2_CTRL, 0);
	iowrite32(base_address + GPTIMER_BASE_OFFS + GPTIMER_TIMER3_CTRL, 0);
	iowrite32(base_address + GPTIMER_BASE_OFFS + GPTIMER_TIMER4_CTRL, 0);

	/* detect the RAM bank size (SRAM side of the SRAM/SDRAM area) */
	field = ram_bank_size_detect(base_address);
	if (field < 0) {
		ram_bank_field = 10;
		printf("WARNING: RAM not found at %#x, "
		       "using default bank size 8 MiB\n",
		       soc_target_get(connected_cpu_type).sdram_start);
	} else {
		ram_bank_field = field;
		printf("Detected RAM size: %u MiB at %#x\n",
		       (8192u << field) >> 20,
		       soc_target_get(connected_cpu_type).sdram_start);
	}

	/* detect the SDRAM size at the 0x60000000 window base */
	field = sdram_bank_size_detect(base_address);
	if (field < 0) {
		sdram_detected = false;
		printf("WARNING: SDRAM not found at %#x, "
		       "SDRAM disabled in MCFG2\n",
		       GR712RC_SDRAM_BASE);
	} else {
		sdram_detected   = true;
		sdram_size_field = field;
		printf("Detected SDRAM size: %u * %u Mbyte at %#x\n",
		       sdram_cs_count, sdram_cs_mb, GR712RC_SDRAM_BASE);
	}

	/* detect the on-chip FT AHB SRAM at 0xa0000000, the third wash
	 * area after the SRAM and the SDRAM
	 */
	ftahbram_size = ftahbram_size_detect();
	if (ftahbram_size) {
		printf("Detected FT AHB SRAM size: %u KiB at %#x\n",
		       ftahbram_size >> 10, GR712RC_FTAHBRAM_BASE);
	} else {
		printf("WARNING: FT AHB SRAM not found at %#x\n", GR712RC_FTAHBRAM_BASE);
	}

	/* write the final memory controller configuration and verify the
	 * registers by reading them back at the end of memory setup
	 */
	mcfg_write_verify();

	/* keep the finals as the stored reset values the reset command
	 * re-asserts
	 */
	mcfg_reset_value_seed(base_address);

	/* clear the marker planted at the base of the ram area */
	iowrite32(soc_target_get(connected_cpu_type).sdram_start, 0);

	/* probe and report the system clock frequency */
	sysclk = clock_frequency_probe(base_address + GPTIMER_BASE_OFFS);
	target_sysclk = sysclk;

	if (sysclk > 0)
		printf("Detected frequency: %lu MHz\n", (unsigned long)ceil((double)sysclk / 1000000.0));

	/* report the boot peripheral state read back at the end of init */
	boot_peripheral_report();
}


/* memory detection and controller report for the GR740: the SDRAM window
 * at 0x0 is the only bulk memory, since this design maps RAM at 0x0 and
 * ROM at 0xc0000000 (GR740-UM v2.10 ch. 5.7.4), so the SRAM-side RAM
 * bank probe of the GR712RC has no counterpart; the MMCTRL finals are
 * stored for the re-assertion before every run, and the system clock and
 * the peripheral state are reported at the end of init
 */

static void init_core_gr740(void)
{
	int field;

	uint32_t l2cc;
	uint32_t sysclk;
	uint32_t sdcfg1;
	uint32_t sdcfg2;
	uint32_t sdram_mb;
	uint32_t per_cs_mb;
	uint32_t populated;


	/* bypass the L2 cache so the probes read the SDRAM and not the
	 * copy-back lines warmed by the boot firmware
	 */
	l2cc = mmctrl_l2_bypass();

	/* detect the SDRAM size at the 0x0 window base */
	field = gr740_sdram_size_detect(&sdcfg1);

	sdcfg2 = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2) | MMCTRL_SDCFG2_CE;

	if (field < 0) {
		if (sdcfg1 & MMCTRL_SDCFG1_64BIT)
			field = 3;
		else
			field = 4;

		printf("WARNING: SDRAM not found at 0x%x, "
		       "using default bank size 64 MiB/cs\n",
		       GR740_SDRAM_BASE);
	}

	/* store the finals: the detected bank size and the clock-enable
	 * bit of Table 96 driven for correct operation
	 */
	sdcfg1 = (sdcfg1 & ~MMCTRL_SDCFG1_BSZ_MASK) |
		 (field << MMCTRL_SDCFG1_BSZ_SHIFT);
	mmctrl_sdcfg1_config = sdcfg1;
	mmctrl_sdcfg2_config = sdcfg2;

	if (sdcfg2 & MMCTRL_SDCFG2_DCS)
		mmctrl_populated_cs = 2;
	else
		mmctrl_populated_cs = 4;

	/* write the final memory controller configuration and verify the
	 * registers by reading them back at the end of memory setup
	 */
	mmctrl_write_verify();

	/* enable the FTMCTRL BCH EDAC when the switch asked for it */
	if (edac_enabled)
		ftmctrl_edac_enable();

	/* keep the FTMCTRL MCFG1-3 as the stored reset values the mcfg1/2/3
	 * commands print (the GR740 SDRAM controller is the MMCTRL, so the
	 * three registers carry the PROM/IO configuration and the EDAC enable
	 * bits just set)
	 */
	mcfg_reset_value_seed(soc_target_get(connected_cpu_type).memctrl);

	if (field >= 0) {
		/* count the populated chip selects of the decode and
		 * report the decoded SDRAM total at the detected bank
		 * size
		 */
		if (sdcfg1 & MMCTRL_SDCFG1_64BIT)
			per_cs_mb = 8u << field;
		else
			per_cs_mb = 4u << field;

		populated = mmctrl_sdram_populated(per_cs_mb, sdcfg2);
		mmctrl_populated_cs = populated;
		sdram_mb = mmctrl_sdram_size(field, sdcfg1, populated);
		printf("Detected SDRAM size: %u MiB at 0x%x\n", sdram_mb, GR740_SDRAM_BASE);
	}

	/* re-enable the boot L2 configuration before reporting the
	 * peripherals
	 */
	mmctrl_l2_restore(l2cc);

	/* probe and report the system clock frequency */
	sysclk = clock_frequency_probe(GR740_GPTIMER0_BASE);
	target_sysclk = sysclk;

	if (sysclk > 0)
		printf("Detected frequency: %lu MHz\n", (unsigned long)ceil((double)sysclk / 1000000.0));

	/* report the boot peripheral state read back at the end of init */
	gr740_peripheral_report();
}


/* memory and boot environment setup for the GR716: the FTMCTRL belongs
 * to the GR712RC controller class, but the board layout differs, so the
 * conservative path only reads the running MCFG2 geometry, keeps the
 * hardware finals as the stored values the reset command re-asserts and
 * probes the GPTIMER0 clock; the GR712RC marker sweeps, the
 * board-specific MCFG1/3/4 finals and the FT AHB SRAM and GRTIMER probes
 * are not run
 */

static void init_core_gr716(void)
{
	uint32_t sysclk;
	uint32_t memctrl;


	memctrl = soc_target_get(connected_cpu_type).memctrl;

	mcfg_geometry_read();

	if (edac_enabled)
		ftmctrl_edac_enable();

	mcfg_reset_value_seed(memctrl);

	sysclk = clock_frequency_probe(memctrl + GR716_GPTIMER0_OFFS);
	target_sysclk = sysclk;

	if (sysclk > 0)
		printf("Detected frequency: %lu MHz\n", (unsigned long)ceil((double)sysclk / 1000000.0));
}


/* run the memory detection and the boot environment setup for the
 * connected CPU: the GR712RC probes the RAM (SRAM) bank size and the
 * SDRAM size over the 0x60000000 window and reports the peripherals;
 * the GR740 probes the SDRAM size at the 0x0 window only, since the
 * design maps RAM at 0x0 and has no SRAM-side bank register; the GR716
 * reads the running FTMCTRL geometry and leaves the controller alone
 */

static void init_core_1(void)
{
	if (connected_cpu_type == GR712RC) {
		init_core_gr712rc();

		return;
	}

	if (connected_cpu_type == GR716) {
		init_core_gr716();

		return;
	}

	init_core_gr740();
}


static void dsu_idle_cpu(uint32_t cpu, uint32_t tbr)
{
	dsu_set_noforce_debug_mode(cpu);
	dsu_set_cpu_break_on_iu_watchpoint(cpu);

	dsu_set_force_debug_on_watchpoint(cpu);

	dsu_set_reg_tbr(cpu, tbr);
	dsu_set_reg_pc(cpu, tbr);
	dsu_set_reg_npc(cpu, tbr + 0x4);

	dsu_clear_iu_reg_file(cpu);
	/* default invalid mask */
	dsu_set_reg_wim(cpu, 0x2);

	/* set CWP to 7 */
	dsu_set_reg_psr(cpu, 0xf34010e1);

	dsu_clear_cpu_break_on_iu_watchpoint(cpu);
	/* resume cpu 1 */
	dsu_clear_force_debug_on_watchpoint(cpu);

	dsu_clear_cpu_error_mode(cpu);
}


/* stop a running core and wait for it to enter debug mode; shared by the
 * run-loop interrupt path and by the process-wide run-time limit, so a
 * run stopped from an asynchronous context always leaves the core halted
 */

static void run_halt_cpu(uint8_t cpu_id)
{
	dsu_force_debug_mode(cpu_id);
}


static uint8_t run_until_stopped(uint8_t cpu_id)
{
	int count;

	uint32_t tt;
	uint32_t tbr_tt;
	uint32_t bitmask;

	bool stopped;


	stopped = false;

	while (!stopped) {
		/* a console ctrl+c or the lecture run-time limit stops the run
		 * and halts the core
		 */
		if (run_interrupt || timelock_expired()) {
			run_interrupt       = 0;
			run_was_interrupted = true;

			/* halt the core and wait for it to enter debug mode */
			run_halt_cpu(cpu_id);
			break;
		}

		/* drain the forwarding devices and only look for the debug
		 * mode once no more output was read
		 */
		count = forward_poll();

		/* feed a scripted console line to the target receiver */
		forward_input_poll();

		/* feed text typed on the host to the target receiver */
		forward_stdin_poll();

		if (count == 0)
			stopped = dsu_get_cpu_in_debug_mode(cpu_id);
	}

	/* get bits 4 to 11 */
	bitmask = (1 << (11 - 4 + 1)) - 1;
	/* shift the bitmask to align with the start position */
	bitmask <<= 4;
	/* use bitwise AND to extract the desired bits */
	tt = dsu_get_reg_trap(cpu_id) & bitmask;
	/* shift the result back to the rightmost position */
	tt >>= 4;
	/* use bitwise AND to extract the desired bits */
	tbr_tt = dsu_get_reg_tbr(cpu_id) & bitmask;
	/* shift the result back to the rightmost position */
	tbr_tt >>= 4;
	target_running = false;

	if (tt == 0x80 && tbr_tt != 0x80)
		return tbr_tt;

	/* actually not needed because we're monitoring both DSU reg and
	 * TBR reg
	 * if (dsu_get_global_reg(cpu_id, 1) != 1 && tt == 0x80)
	 * // Check if global failed when tt is OK
	 * {
	 * 	return 0x82; // Return a Software trap instruction
	 * }
	 */

	return tt;
}


/* reset and drain every UART on the board before a run: each APBUART
 * gets its control register cleared, the status register and the receive
 * data/FIFO registers read at both the data and the FIFO offset, then
 * the control register is set again and cleared once more and the scaler
 * loaded; the first instance is brought back up with the transmitter and
 * receiver enabled
 *
 * the purpose of the intermediate control write is unclear; the five
 * UARTs of the second APB bank sit at 0x80100100-0x80100500 on the
 * GR712RC, the GR716 places its six UARTs at a 0x1000 stride from the
 * first instance, and the GR740 APB layout differs
 */

static void uart_setup_cycle(void)
{
	uint32_t i;
	uint32_t uart;


	if (connected_cpu_type != GR712RC && connected_cpu_type != GR716)
		return;

	for (i = 0; i < GR716_UART_COUNT; i++) {
		if (connected_cpu_type == GR716) {
			uart = soc_target_get(connected_cpu_type).uart0_start +
			       i * GR716_UART_STRIDE;
		} else if (i == 0) {
			uart = soc_target_get(connected_cpu_type).uart0_start;
		} else {
			uart = 0x80100100 + (i - 1) * 0x100;
		}

		iowrite32(uart + UART0_CTRL_REG, 0);
		(void)ioread32(uart + UART0_STATUS_REG);
		(void)ioread32(uart + UART0_DATA_REG);
		(void)ioread32(uart + UART0_DATA_REG);

		iowrite32(uart + UART0_CTRL_REG, 0x800);
		(void)ioread32(uart + UART0_STATUS_REG);
		(void)ioread32(uart + UART0_FIFO_REG);
		(void)ioread32(uart + UART0_FIFO_REG);

		iowrite32(uart + UART0_CTRL_REG,       0);
		iowrite32(uart + UART0_CTRL_REG + 0x4, 0x103);

		if (i == 0)
			iowrite32(uart + UART0_CTRL_REG, UART_CTRL_TE_RE);
	}
}


/* re-assert the boot environment before a run, right before resuming the
 * target: rewrite the memory controller finals, set the DSU debug mode
 * mask so the cores enter debug mode together, disable every IRQMP
 * interrupt line, re-arm the LEON3FT ASR and cache-control state, clear
 * the diagnostic ASI state, the timetag and the FPU register file, and
 * reset and drain all console UARTs
 *
 * the register layout follows the GR712RC-UM v2.17: the cache control
 * register (ASI 0x02, offset 0, table 19) is armed with both caches
 * enabled, flushed and snooping (0x00e1000f: ICS/DCS = 11, FI/FD, DS,
 * IB per fig. 8), the MMU control register (ASI 0x19, offset 0, table
 * 20) is cleared (MMU off), ASR16 clears the register-file protection
 * control (EDAC on, test injection off, section 4.8.2) and ASR17 is
 * carried over read-modify-write since it is a read-only configuration
 * register (section 4.2.10)
 *
 * the ASR18/20/22 writes follow the leon3v3 core the LEON3FT is built
 * on: ASR18 holds the MAC accumulator (no MAC on the GR712RC), ASR20
 * carries the window-pointer/partition fields (only implemented with the
 * AWPEN/RFPART options) and ASR22 bit 31 disables the per-CPU up-counter
 * feeding the DSU time-tag counter. The GR712RC-UM lists ASR16-31 only
 * as "when implemented" without detailing these effects
 */

static void target_run_prep(uint32_t cpu)
{
	uint32_t asr17;
	uint32_t irqmp;


	/* re-assert the memory controller configuration recorded at attach;
	 * the GR712RC re-asserts the stored MCFG1-3 so the boot firmware's
	 * board-specific configuration is kept instead of being replaced
	 * with the eval-board finals, while the GR740 re-asserts its
	 * SDCFG1/2 finals
	 */
	if (connected_cpu_type == GR712RC)
		target_mcfg_reset_apply();
	else
		mcfg_write_verify();

	/* the DSU mode mask sits in the cpu 0 DSU map only */
	iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_MODE_MASK, 0xfffc0003);

	/* mask and force every interrupt line so none reaches the cores */
	irqmp = soc_target_get(connected_cpu_type).irqmp;
	iowrite32(irqmp + IRQMP_CPU0_MASK,  0x00000000);
	iowrite32(irqmp + IRQMP_CPU0_FORCE, 0xfffe0000);
	iowrite32(irqmp + IRQMP_CPU1_MASK,  0x00000000);
	iowrite32(irqmp + IRQMP_CPU1_FORCE, 0xfffe0000);

	/* re-arm the special-register window: clear the register-file
	 * protection control (ASR16), carry the processor configuration
	 * register (ASR17) over unchanged, and write the MAC (ASR18),
	 * window-pointer/partition (ASR20) and up-counter (ASR22) registers;
	 * see the function comment for the register layout
	 */
	asr17 = ioread32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR17);
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR16, 0x00000000);
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR17, asr17);
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR18, 0x00000000);
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR20, 0x00070000);
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_REG_ASR22, 0x80000000);

	/* clear the cache-control and MMU register state through the
	 * diagnostic ASIs (GR712RC-UM v2.17 Table 16: 0x02 = system
	 * control registers, 0x19 = MMU registers)
	 */
	dsu_set_asi_reg(cpu, 0x02);
	dsu_asi_write(cpu, 0x0, 0x00e1000f);
	dsu_set_asi_reg(cpu, 0x19);
	dsu_asi_write(cpu, 0x0, 0x00000000);

	/* clear the timetag and the FPU register file */
	iowrite32((uint32_t)DSU_BASE(cpu) + DSU_TIMETAG, 0x00000000);
	dsu_clear_fpu_reg_file(cpu);

	uart_setup_cycle();
}


static void set_other_cores_idle(void)
{
	int i;
	int core_count;

	uint32_t tmp;


	/* initialize the debug support unit for one CPU core
	 * Taken from setup.c: sxi_dpu_setup_cpu_entry()
	 */

	/* XXX this is needed for SXI DPU; the boot sw cannot start
	 * in SMP mode, so the second CPU is still at 0x0 initially
	 *
	 * we temporarily do this here to get ready for the EMC test
	 *
	 * we use the GR712RC debug support unit for this
	 */

	/* set trap base register to be the same as on CPU0 and point %pc
	 * and %npc there
	 */
	tmp = dsu_get_reg_tbr(0) & ~0xfff;

	/* set core count depending on the cpu_type
	 * this will probably need a proper function at some point
	 */
	core_count = target_get_cpu_count();

	for (i = 1; i < core_count; i++) {
		printf("Configuring CPU core %d idle... ", i + 1);

		dsu_idle_cpu(i, tmp);

		printf("done.\n");
	}
}


static void reset_all_cores_asi(void)
{
	int i;
	int core_count;

	uint32_t asi_value;


	core_count = target_get_cpu_count();
	for (i = 0; i < core_count; i++) {
		dsu_set_asi_reg(i, 0x00000002);
		dsu_asi_write(i, 0x0, 0x00e1000f);
		dsu_set_asi_reg(i, 0x00000019);
		dsu_asi_write(i, 0x0, 0x00000000);
		dsu_set_asi_reg(i, 0x00000002);

		if (connected_cpu_type == GR740)
			asi_value = 0x00ea800f;
		else
			asi_value = 0x00eb800f;

		dsu_asi_write(i, 0x0, asi_value);

		dsu_set_asi_reg(i, 0x00000019);
		dsu_asi_write(i, 0x0, 0x00000000);
	}
}


/* restore the I/O state the reset leaves behind: run every APBUART
 * through the disable, FIFO-reset, disable cycle with the reset scaler,
 * clear the interrupt controller and, on the GR712RC, the GPIO direction
 * and interrupt-mask registers and the AHB status pair. The GR740
 * interrupt map is the identity map the controller loads at reset,
 * written through the eight map registers the manual documents
 */

static void reset_io_state(void)
{
	uint32_t i;
	uint32_t base;
	uint32_t ctrl;
	uint32_t uart;
	uint32_t word;


	if (connected_cpu_type == GR712RC) {
		for (i = 0; i < 6; i++) {
			if (i == 0)
				uart = soc_target_get(connected_cpu_type).uart0_start;
			else
				uart = 0x80100100 + (i - 1) * 0x100;

			iowrite32(uart + UART0_CTRL_REG,   0);
			iowrite32(uart + UART0_CTRL_REG,   UART_CTRL_FL);
			iowrite32(uart + UART0_CTRL_REG,   0);
			iowrite32(uart + UART0_SCALER_REG, UART_SCALER_RESET);

			if (i == 0)
				iowrite32(uart + UART0_CTRL_REG, UART_CTRL_TE_RE);
		}

		base = soc_target_get(connected_cpu_type).irqmp;

		iowrite32(base + IRQMP_ASMP_CTRL, 0);
		iowrite32(base + IRQMP_ICSEL0,    0);
		iowrite32(base + IRQMP_ICSEL1,    0);

		for (i = 0; i < 2; i++) {
			iowrite32(base + IRQMP_CPU0_MASK + 4 * i,  0);
			iowrite32(base + IRQMP_CPU0_FORCE + 4 * i, 0xfffe0000);
		}

		iowrite32(base + IRQMP_LEVEL,     0);
		iowrite32(base + IRQMP_PENDING,   0);
		iowrite32(base + IRQMP_BROADCAST, 0);

		iowrite32(GR712RC_GPIO1_DIR,          0);
		iowrite32(GR712RC_GPIO1_IMASK,        0);
		iowrite32(GR712RC_GPIO2_DIR,          0);
		iowrite32(GR712RC_GPIO2_IMASK,        0);
		iowrite32(GR712RC_AHBSTAT_BASE,       0);
		iowrite32(GR712RC_AHBSTAT_BASE + 0x4, 0);

		return;
	}

	if (connected_cpu_type == GR716) {
		for (i = 0; i < GR716_UART_COUNT; i++) {
			uart = soc_target_get(connected_cpu_type).uart0_start +
			       i * GR716_UART_STRIDE;

			iowrite32(uart + UART0_CTRL_REG,   0);
			iowrite32(uart + UART0_CTRL_REG,   UART_CTRL_FL);
			iowrite32(uart + UART0_CTRL_REG,   0);
			iowrite32(uart + UART0_SCALER_REG, UART_SCALER_RESET);

			if (i == 0)
				iowrite32(uart + UART0_CTRL_REG, UART_CTRL_TE_RE);
		}

		base = soc_target_get(connected_cpu_type).irqmp;

		iowrite32(base + IRQMP_ASMP_CTRL, 0);
		iowrite32(base + IRQMP_ICSEL0,    0);
		iowrite32(base + IRQMP_ICSEL1,    0);

		iowrite32(base + IRQMP_CPU0_MASK,  0);
		iowrite32(base + IRQMP_CPU0_FORCE, 0xfffe0000);

		iowrite32(base + IRQMP_LEVEL,     0);
		iowrite32(base + IRQMP_PENDING,   0);
		iowrite32(base + IRQMP_BROADCAST, 0);

		iowrite32(GR716_GPIO0_DIR,           0);
		iowrite32(GR716_GPIO0_IMASK,         0);
		iowrite32(GR716_GPIO1_DIR,           0);
		iowrite32(GR716_GPIO1_IMASK,         0);
		iowrite32(GR716_AHBSTAT0_BASE,       0);
		iowrite32(GR716_AHBSTAT0_BASE + 0x4, 0);
		iowrite32(GR716_AHBSTAT1_BASE,       0);
		iowrite32(GR716_AHBSTAT1_BASE + 0x4, 0);

		return;
	}

	for (i = 0; i < 2; i++) {
		uart = soc_target_get(connected_cpu_type).uart0_start + i * 0x1000;

		iowrite32(uart + UART0_CTRL_REG,   0);
		iowrite32(uart + UART0_CTRL_REG,   UART_CTRL_FL);
		iowrite32(uart + UART0_CTRL_REG,   0);
		iowrite32(uart + UART0_SCALER_REG, UART_SCALER_RESET);

		if (i == 0)
			iowrite32(uart + UART0_CTRL_REG, UART_CTRL_TE_RE);
	}

	base = soc_target_get(connected_cpu_type).irqmp;

	iowrite32(base + IRQMP_ASMP_CTRL, GR740_IRQMP_ASMP_NCTRL);
	iowrite32(base + IRQMP_ICSEL0,    0);
	iowrite32(base + IRQMP_ICSEL1,    0);

	for (i = 0; i < GR740_IRQMP_COUNT; i++) {
		ctrl = base + i * GR740_IRQMP_WINDOW;

		iowrite32(ctrl + IRQMP_LEVEL,     0);
		iowrite32(ctrl + IRQMP_PENDING,   0);
		iowrite32(ctrl + IRQMP_BROADCAST, 0);
	}

	for (i = 0; i < GR740_IRQMP_COUNT; i++) {
		iowrite32(base + IRQMP_CPU0_MASK + 4 * i,  0);
		iowrite32(base + IRQMP_CPU0_FORCE + 4 * i, 0xfffe0000);
	}

	for (i = 0; i < GR740_IRQMP_MAP_WORDS; i++) {
		word = ((i * 4) << 24) | ((i * 4 + 1) << 16) | ((i * 4 + 2) << 8) | (i * 4 + 3);
		iowrite32(base + GR740_IRQMP_MAP + 4 * i, word);
	}
}


/* map the AMBA plug and play identification of a CPU core to a supported
 * CPU type; the GR716 family carries a newer LEON3FT (version 3) and
 * LEON3DSU (version 2) than the GR712RC, so the version selects the
 * family and the catch-all entries keep the older cores on the GR712RC
 * and the LEON4 cores on the GR740
 */

static int get_cpu_type(uint8_t vendor, uint16_t device, uint8_t ver)
{
	uint32_t i;


	if (vendor != AMBAPP_VENDOR_GAISLER)
		return -1;

	for (i = 0; i < KNOWN_CPUS; i++) {
		if (device != CPU_MAP[i][0])
			continue;

		if (CPU_MAP[i][1] != CPU_MAP_ANY_VERSION && ver != CPU_MAP[i][1])
			continue;

		return CPU_MAP[i][2];
	}

	return -1;
}


/* the resume tail shared by the program loader and the wash runner:
 * wake the cpu, clear the break/force-debug/error bits and apply the
 * forwarding UART mode, then re-arm the DSU mode mask and control
 * register; the release itself (target_resume_go) is a separate step
 * so the special registers can be armed between the two
 */

static void target_resume_prep(uint32_t cpu)
{
	/* CPU wake from setup.c */
	dsu_set_cpu_wake_up(cpu);
	/* not strictly needed with the iowrite down below */
	dsu_clear_cpu_break_on_iu_watchpoint(cpu);
	/* not strictly needed with the iowrite down below */
	dsu_clear_cpu_error_mode(cpu);

	/* put the forwarding UARTs back into their selected mode; without
	 * an enabled forwarding device no control register is touched
	 */
	forward_apply_mode();

	/* re-arm the DSU before a run: the mode mask goes to 0xfffe0001,
	 * written after dsu_set_noforce_debug_mode() read-modify-wrote the
	 * same register, and the control register to 0x000002ef
	 * (TE|BE|BW|BS|BZ|PE plus the DM/bit-7 read-back bits). The -nb
	 * switch drops the break-on-error-traps bit (BZ), giving
	 * 0x000002cf (GR712RC-UM v2.17 ch. 9.6.1 and 9.6.2)
	 */
	iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_MODE_MASK, 0xfffe0001);

	if (no_break_on_traps)
		iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl, 0x000002cf);
	else
		iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl, 0x000002ef);
}


/* release the core through the DSU break and single step register; the
 * write has to stay the last debug-related access: a DSU control write
 * after it re-blocks the leave-debug transition and the core never
 * runs. Only the running cpu's break-now bit is cleared (0x0000fffe on
 * a two-core part), since a second core stuck in debug mode does not
 * release the first one (GR712RC-UM v2.17 ch. 9.6.1 and 9.6.2)
 */

static void target_resume_go(uint32_t cpu)
{
	/* needed to resume cpu */
	iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_BREAK_STEP, 0x0000ffff & ~(1 << cpu));
}


/* reset the core, re-assert the boot environment, arm the program
 * counter at the given address and run until the core stops
 *
 * cpu_id: the cpu to run
 * addr: the address the execution starts at
 *
 * returns the trap status of the stopped core
 */

static uint8_t run_start(uint8_t cpu_id, uint32_t addr)
{
	uint32_t start;


	run_interrupt       = 0;
	run_was_interrupted = false;

	/* reset CPU first in case a crash happened in a previous execution */
	target_reset(cpu_id);

	/* a running core ignores the DSU register writes, so force it
	 * into debug mode before touching the processor registers
	 */
	dsu_force_debug_mode(cpu_id);

	/* re-assert the boot environment before a run */
	target_run_prep(cpu_id);

	dsu_set_noforce_debug_mode(cpu_id);
	dsu_set_cpu_break_on_iu_watchpoint(cpu_id);
	dsu_set_cpu_halt_mode(cpu_id);

	dsu_clear_iu_reg_file(cpu_id);

	start = target_get_stack_pointer(cpu_id);

	dsu_set_reg_sp(cpu_id, 0, start);

	target_resume_prep(cpu_id);

	dsu_set_reg_tbr(cpu_id, addr);
	dsu_set_reg_pc(cpu_id, addr);
	dsu_set_reg_npc(cpu_id, addr + 0x4);

	/* default invalid mask */
	dsu_set_reg_wim(cpu_id, 0x2);
	/* reset PSR before a run (CWP 0, EF off) */
	dsu_set_reg_psr(cpu_id, 0xf30010e0);

	target_resume_go(cpu_id);

	return run_until_stopped(cpu_id);
}


/* read the memory controller configuration from the registers for the
 * -ni attach: the GR712RC FTMCTRL114 MCFG1-3 and the GR740 MMCTRL
 * SDCFG1/2 are stored as the reset values a load re-asserts, and the
 * RAM/SDRAM size fields of the storage are derived from the register
 * bits, so the boot firmware values are kept; nothing is written and no
 * core or timer is touched, so a running program is not interrupted
 */

static void target_mcfg_read_regs(void)
{
	uint32_t sdcfg1;
	uint32_t sdcfg2;


	if (connected_cpu_type == GR712RC) {
		uint32_t memctrl;


		memctrl = soc_target_get(connected_cpu_type).memctrl;

		mcfg_reset_value_seed(memctrl);
		mcfg_geometry_read();

		/* the device probe of the initialization does not run on
		 * this path, so presence is taken from plug n' play
		 */
		ftahbram_size = ftahbram_size_pnp();

		return;
	}

	sdcfg1 = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1);
	sdcfg2 = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2);

	mmctrl_sdcfg1_config = sdcfg1;
	mmctrl_sdcfg2_config = sdcfg2;

	if (sdcfg2 & MMCTRL_SDCFG2_DCS)
		mmctrl_populated_cs = 2;
	else
		mmctrl_populated_cs = 4;

	mcfg_reset_value_seed(soc_target_get(connected_cpu_type).memctrl);
}


/* reprogram timers at reset: rather than zeroing all timer controls as
 * attach does, write the reset state: the divisor from the attach clock
 * probe, timer1 reload 0xffffffff and timer1 control 0x7 on each
 * unit/timer block
 */

static void target_halt_timers(void)
{
	uint32_t base;
	uint32_t unit;
	uint32_t scaler;


	/* the divisor from the clock probe scales the system clock to a
	 * 1 MHz timer tick; a -ni attach never probes and the reset writes
	 * zero there
	 */
	scaler = 0;

	if (target_sysclk >= 1000000)
		scaler = target_sysclk / 1000000 - 1;

	if (connected_cpu_type == GR712RC) {
		base = soc_target_get(connected_cpu_type).memctrl + GPTIMER_BASE_OFFS;
		iowrite32(base + GPTIMER_SCALER_RELOAD, scaler);
		iowrite32(base + GPTIMER_TIMER1_RELOAD, 0xffffffff);
		iowrite32(base + GPTIMER_TIMER1_CTRL,   0x7);
		base = GRTIMER_BASE;
		iowrite32(base + GPTIMER_SCALER_RELOAD, scaler);
		iowrite32(base + GPTIMER_TIMER1_RELOAD, 0xffffffff);
		iowrite32(base + GPTIMER_TIMER1_CTRL,   0x7);

		return;
	}

	for (unit = 0; unit < GR740_GPTIMER_COUNT; unit++) {
		base = GR740_GPTIMER0_BASE + unit * GR740_GPTIMER_STRIDE;
		iowrite32(base + GPTIMER_SCALER_RELOAD, scaler);
		iowrite32(base + GPTIMER_TIMER1_RELOAD, 0xffffffff);
		iowrite32(base + GPTIMER_TIMER1_CTRL,   0x7);
	}
}


static void target_reset_cpu(uint8_t cpu_id)
{
	dsu_set_reg_y(cpu_id, 0x0);
	dsu_set_reg_psr(cpu_id, 0x0);
	dsu_set_reg_wim(cpu_id, 0x0);
	dsu_set_reg_tbr(cpu_id, 0x0);
	dsu_set_reg_pc(cpu_id, 0x0);
	dsu_set_reg_npc(cpu_id, 0x0);
	dsu_set_reg_fsr(cpu_id, 0x0);
	dsu_set_reg_cpsr(cpu_id, 0x0);
	dsu_clear_iu_reg_file(cpu_id);
	dsu_clear_fpu_reg_file(cpu_id);

	/* re-arm the DSU control with PE set (0x2ef, or 0x2cf with -nb
	 * which drops break-on-error-traps)
	 */
	if (no_break_on_traps)
		iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_OFFSET_CPU(cpu_id), 0x000002cf);
	else
		iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_OFFSET_CPU(cpu_id), 0x000002ef);
}


void debug_interface_set(struct debug_interface *new_iface)
{
	iface = new_iface;
}


void target_set_no_init(bool no_init)
{
	skip_target_init = no_init;
}


bool target_get_no_init(void)
{
	return skip_target_init;
}


/* -nb suppresses the break-on-error-traps bit (BZ) of the DSU control
 * register, so the cores do not enter debug mode when an error trap
 * occurs
 */

void target_set_no_break_on_traps(bool no_break_on)
{
	no_break_on_traps = no_break_on;
}


/* -edac enables the BCH EDAC of the memory controllers that have it,
 * by setting the RAM and PROM EDAC enable bits of the controllers'
 * MCFG3 register (GR712RC-UM v2.17 ch. 5.13.3, GR740-UM v2.10 FTMCTRL
 * MCFG3); the bits are set in the recorded finals, so the reset command
 * re-asserts them
 */

void target_set_edac(bool edac)
{
	edac_enabled = edac;
}


jtag_status target_open(uint32_t device_index)
{
	uint32_t i;

	jtag_status status;


	active_cpu = 0;
	for (i = 0; i < TARGET_CPU_MAX; i++)
		cpu_enabled[i] = true;

	/* the CPU type is detected from the target */
	connected_cpu_type = -1;
	target_sysclk = 0;

	status = iface->open(device_index);
	if (status != JTAG_STATUS_OK)
		return status;

	/* try to autodetect CPU type */
	if (connected_cpu_type == -1) {
		uint32_t n;

		struct ambapp_dev devs[AMBAPP_IDENT_MAX];


		printf("Autodetecting CPU...");

		n = ambapp_scan(AHB_PNP & ~AMBA_CONF_AREA, 0, 0,
				AMBAPP_VISIT_AHBMASTER | AMBAPP_VISIT_AHBSLAVE,
				devs, AMBAPP_IDENT_MAX);

		for (i = 0; i < n; i++) {
			connected_cpu_type = get_cpu_type(devs[i].vendor,
							   devs[i].device, devs[i].ver);
			if (connected_cpu_type != -1) {
				printf("%s CPU detected.\n", CPU_NAMES[connected_cpu_type]);
				break;
			}
		}

		if (connected_cpu_type == -1) {
			printf("Unknown CPU type\n");
			exit(-1);
		}
	}

	if (connected_cpu_type < 0 || connected_cpu_type >= SUPPORTED_CPUS) {
		fprintf(stderr,
			"Invalid CPU type %d; must be 0 (GR712RC), "
			"1 (GR740) or 2 (GR716).\n",
			connected_cpu_type);

		return JTAG_STATUS_INVALID_PARAMETER;
	}

	/* move this to another step? */
	if (!skip_target_init) {
		/* initialize core 1 (this will run all the programs) */
		init_core_1();
		/* _initCore2();  // Initialize core 2 (this will be idle) */
		/* can be the second core for GR712RC or core 2,3,4 for GR740 */
		set_other_cores_idle();

		/* the timer state is programmed after the other cores have
		 * been idled, since their DSU setup briefly resumes the
		 * boot core and the timer freeze must hold from there on
		 */
		timers_attach();
	} else {
		/* a -ni attach reads the memory controller configuration
		 * from the registers, so the recorded reset values are
		 * the boot firmware's and a load does not clobber them
		 */
		target_mcfg_read_regs();
		printf("Attached without target initialization.\n");
	}

	return JTAG_STATUS_OK;
}


void target_close(void)
{
	iface->close();
}


int target_get_connected_cpu_type(void)
{
	return connected_cpu_type;
}


uint32_t target_get_cpu_count(void)
{
	return soc_target_get(connected_cpu_type).cpu_count;
}


/* return the system clock frequency measured at init in Hz, or 0 when it
 * could not be detected (the GR712RC and every -ni attach)
 */

uint32_t target_get_clock_frequency(void)
{
	return target_sysclk;
}


void target_set_active_cpu(uint32_t cpu)
{
	if (cpu >= target_get_cpu_count())
		return;

	active_cpu = cpu;
}


uint32_t target_get_active_cpu(void)
{
	return active_cpu;
}


/* session enable state of one cpu, as the cpu command toggles it; the
 * hardware wake register is not touched and every detected core starts
 * enabled
 *
 * @param cpu the cpu number
 *
 * @return true when the cpu is enabled
 */

bool target_get_cpu_enabled(uint32_t cpu)
{
	if (cpu >= TARGET_CPU_MAX)
		return false;

	return cpu_enabled[cpu];
}


/* set the session enable state of one cpu
 *
 * @param cpu the cpu number
 * @param enabled the new session state
 */

void target_set_cpu_enabled(uint32_t cpu, bool enabled)
{
	if (cpu >= TARGET_CPU_MAX)
		return;

	cpu_enabled[cpu] = enabled;
}


/* detect the writable RAM areas of the connected target for the wash
 * command: the SRAM, the two SDRAM chip selects and the on-chip FT AHB
 * SRAM on the GR712RC, the SDRAM window on the GR740; the sizes follow
 * the field values detected at init
 */

uint32_t target_get_ram_banks(struct target_ram_bank *banks, uint32_t max_banks)
{
	uint32_t size;
	uint32_t count;
	uint32_t sdram_mb;


	if (!banks || !max_banks)
		return 0;

	count = 0;

	if (connected_cpu_type == GR712RC) {
		/* a -ni attach does not probe the memories, so the sram
		 * and sdram geometry follows the MCFG2 the user configured
		 * (by hand or through mcfg2)
		 */
		if (skip_target_init)
			mcfg_geometry_read();

		size = 8192u << ram_bank_field;

		if (count < max_banks) {
			banks[count].start     = soc_target_get(connected_cpu_type).sdram_start;
			banks[count].size      = size;
			banks[count].kind      = RAM_BANK_SRAM;
			banks[count].cacheable = true;
			count++;
		}

		sdram_mb = sdram_total_mb;
		if (count < max_banks && sdram_detected && sdram_mb) {
			banks[count].start     = GR712RC_SDRAM_BASE;
			banks[count].size      = sdram_mb << 20;
			banks[count].kind      = RAM_BANK_SDRAM;
			banks[count].cacheable = true;
			count++;
		}

		if (count < max_banks && ftahbram_size) {
			banks[count].start     = GR712RC_FTAHBRAM_BASE;
			banks[count].size      = ftahbram_size;
			banks[count].kind      = RAM_BANK_AHB_SRAM;
			banks[count].cacheable = false;
			count++;
		}
	} else if (connected_cpu_type == GR716) {
		/* the GR716 SDRAM (extram) sits at the address map base; a
		 * -ni attach reads the running FTMCTRL geometry, the init
		 * path has already stored it
		 */
		if (skip_target_init)
			mcfg_geometry_read();

		if (count < max_banks && sdram_detected && sdram_total_mb) {
			banks[count].start     = soc_target_get(connected_cpu_type).sdram_start;
			banks[count].size      = sdram_total_mb << 20;
			banks[count].kind      = RAM_BANK_SDRAM;
			banks[count].cacheable = true;
			count++;
		}
	} else {
		uint32_t bsz;


		/* a -ni attach does not probe the memories, so the sdram
		 * geometry follows the running MMCTRL configuration
		 */
		if (skip_target_init) {
			mmctrl_sdcfg1_config = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG1);
			mmctrl_sdcfg2_config = ioread32(GR740_MMCTRL_BASE + MMCTRL_SDCFG2);
			if (mmctrl_sdcfg2_config & MMCTRL_SDCFG2_DCS)
				mmctrl_populated_cs = 2;
			else
				mmctrl_populated_cs = 4;
		}

		/* the GR740 SDRAM total follows the populated chip-select
		 * count measured at init, decoded at the 0x0 window base
		 */
		bsz = (mmctrl_sdcfg1_config & MMCTRL_SDCFG1_BSZ_MASK) >>
		      MMCTRL_SDCFG1_BSZ_SHIFT;
		sdram_mb = mmctrl_sdram_size(bsz, mmctrl_sdcfg1_config, mmctrl_populated_cs);

		if (count < max_banks) {
			banks[count].start     = GR740_SDRAM_BASE;
			banks[count].size      = sdram_mb << 20;
			banks[count].kind      = RAM_BANK_SDRAM;
			banks[count].cacheable = true;
			count++;
		}
	}

	return count;
}


/* base address of the first detected RAM bank, the fallback the entry
 * point getter supplies when no override and no loaded object set one
 *
 * @return true when a ram bank has been detected
 */

bool target_get_ram_base(uint32_t *base)
{
	uint32_t count;

	struct target_ram_bank banks[4];


	count = target_get_ram_banks(banks, 4);
	if (count == 0)
		return false;

	if (base != NULL)
		(*base) = banks[0].start;

	return true;
}


/* SDRAM geometry of the GR712RC memory controller for the info sys bank
 * report: the per-chip-select size and the populated chip-select count
 * measured at init, or the register bank size with a single chip select
 * for a -ni attach that did not probe the devices
 */

uint32_t target_get_sdram_bank_size(uint32_t *count)
{
	uint32_t n;


	/* a -ni attach follows the MCFG2 the user configured, as the wash
	 * bank list does
	 */
	if (skip_target_init && connected_cpu_type != GR740)
		mcfg_geometry_read();

	if (!sdram_detected)
		return 0;

	n = sdram_cs_count;
	if (!n)
		n = 1;

	if (count)
		(*count) = n;

	if (!sdram_cs_count)
		return 4u << sdram_size_field;

	return sdram_cs_mb;
}


/* SDCFG1 of the GR740 MMCTRL for the info sys SDRAM detail report: the
 * running configuration, or the boot firmware's configuration after a
 * -ni attach that did not touch the controller
 */

uint32_t target_get_sdram_config(void)
{
	if (connected_cpu_type != GR740)
		return 0;

	return mmctrl_sdcfg1_config;
}


/* populated chip-select count of the GR740 MMCTRL for the info sys SDRAM
 * detail report: measured at init, or the single/double grouping of the
 * boot firmware configuration after a -ni attach
 */

uint32_t target_get_sdram_cs_count(void)
{
	if (connected_cpu_type != GR740)
		return 0;

	return mmctrl_populated_cs;
}


/* SRAM data width of the GR712RC memory controller for the info sys bank
 * report: the initialization configures the controller for the 32-bit
 * on-board SRAM, while a -ni attach leaves the boot firmware's
 * configuration in place and the width follows the RAM width field of
 * MCFG2
 */

uint32_t target_get_sram_width(void)
{
	if (skip_target_init)
		return 16u << ((mcfg_reset_value[1] >> MCFG2_RAM_WIDTH_SHIFT) & 3);

	return 32;
}


void target_set_cpu_idle(uint32_t cpu)
{
	uint32_t tmp;


	tmp = dsu_get_reg_tbr(0) & ~0xfff;

	dsu_idle_cpu(cpu, tmp);
}


void target_reset(uint8_t cpu_id)
{
	target_halt_timers();
	target_mcfg_reset_apply();
	reset_all_cores_asi();
	target_reset_cpu(cpu_id);
	/* do not clear PE at reset (DSU ctrl remains 0x2ef) */
}


/**
 * @brief reset the DSU state of every processor
 *
 * Reprogram the timers and re-assert the memory controller finals as
 * the reset command does, then clear the special registers and the
 * register files of every processor of the connected target.
 */

void target_reset_all(void)
{
	int i;
	int core_count;


	core_count = target_get_cpu_count();
	target_running = false;

	/* a running core ignores the DSU register writes, so stop every
	 * core that is not in debug mode before the register clears; the
	 * break-now and debug-entry bits are left set for every core,
	 * matching the reset DSU state
	 */
	for (i = 0; i < core_count; i++) {
		dsu_set_force_enter_debug_mode(i);
		dsu_clear_noforce_debug_mode(i);
		dsu_set_force_debug_on_watchpoint(i);
	}

	for (i = 0; i < core_count; i++) {
		if (dsu_get_cpu_state(i) || dsu_get_cpu_in_debug_mode(i))
			continue;

		dsu_force_debug_mode(i);
	}

	target_halt_timers();
	target_mcfg_reset_apply();
	reset_all_cores_asi();

	for (i = 0; i < core_count; i++)
		target_reset_cpu(i);

	reset_io_state();

	/* do not clear PE at reset (DSU ctrl remains 0x2ef) */
}


/* return the stored memory controller reset value (MCFG1-3) the mcfg1/2/3
 * commands print and the reset command re-asserts; the index selects
 * MCFG1/2/3
 */

uint32_t target_mcfg_get_reset_value(uint32_t index)
{
	if (index > 2)
		return 0;

	return mcfg_reset_value[index];
}


/* write a new memory controller value and store the hardware read-back as
 * the reset value the reset command re-asserts; the written value is not
 * masked and the read-back can differ from it (the controller latches
 * some fields)
 */

uint32_t target_mcfg_set_reset_value(uint32_t index, uint32_t value)
{
	uint32_t memctrl;


	if (index > 2)
		return 0;

	memctrl = soc_target_get(connected_cpu_type).memctrl;

	/* write the full value and keep the latched read-back */
	iowrite32(memctrl + MEMCTRL_MCFG1 + 4 * index, value);
	mcfg_reset_value[index] = ioread32(memctrl + MEMCTRL_MCFG1 + 4 * index);

	return mcfg_reset_value[index];
}


/* re-assert the stored FTMCTRL reset values before a CPU reset: MCFG1-3
 * on every target plus the GR740 MCFG5-7 (the GR712RC FTMCTRL114 MCFG4
 * keeps its final init value and is not rewritten, and the GR740 MCFG4
 * reads as zero and is neither probed nor written); the GR740 SDRAM
 * controller is the MMCTRL, whose SDCFG1/2 is left alone at reset
 */

void target_mcfg_reset_apply(void)
{
	uint32_t i;
	uint32_t memctrl;


	memctrl = soc_target_get(connected_cpu_type).memctrl;

	for (i = 0; i < 3; i++)
		iowrite32(memctrl + MEMCTRL_MCFG1 + 4 * i, mcfg_reset_value[i]);

	if (connected_cpu_type != GR740)
		return;

	iowrite32(memctrl + MEMCTRL_MCFG5, mcfg_reset_value[3]);
	iowrite32(memctrl + MEMCTRL_MCFG6, mcfg_reset_value[4]);
	iowrite32(memctrl + MEMCTRL_MCFG7, mcfg_reset_value[5]);
}


/* store the entry point override of one cpu, set by the ep command
 */

void target_set_entry_point(uint32_t cpu, uint32_t entry)
{
	if (cpu >= TARGET_CPU_MAX)
		return;

	run_entry[cpu]     = entry;
	run_entry_set[cpu] = true;
}


/* forget the entry point override of one cpu, so the next run falls
 * back to the default entry point of the last loaded object
 */

void target_clear_entry_point(uint32_t cpu)
{
	if (cpu >= TARGET_CPU_MAX)
		return;

	run_entry_set[cpu] = false;
}


/* read the entry point of one cpu: the per-cpu override when one is
 * set, otherwise the default entry point of the last loaded object
 *
 * @return true when the cpu has an entry point
 */

bool target_get_entry_point(uint32_t cpu, uint32_t *entry)
{
	if (cpu < TARGET_CPU_MAX && run_entry_set[cpu]) {
		if (entry != NULL)
			(*entry) = run_entry[cpu];

		return true;
	}

	if (default_entry_set) {
		if (entry != NULL)
			(*entry) = default_entry;

		return true;
	}

	return false;
}


/* store the initial stack pointer of one cpu
 */

void target_set_stack_pointer(uint32_t cpu, uint32_t sp)
{
	if (cpu >= TARGET_CPU_MAX)
		return;

	stack_pointer[cpu]     = sp;
	stack_pointer_set[cpu] = true;
}


/* read the initial stack pointer of one cpu; a cpu without an override
 * reports the auto-detected end of main memory
 */

uint32_t target_get_stack_pointer(uint32_t cpu)
{
	if (cpu < TARGET_CPU_MAX && stack_pointer_set[cpu])
		return stack_pointer[cpu];

	return target_get_default_stack_pointer();
}


/* the auto-detected default stack pointer: the end of main memory with
 * the 16 byte area left free at its top
 */

uint32_t target_get_default_stack_pointer(void)
{
	uint32_t count;

	struct target_ram_bank banks[4];


	count = target_get_ram_banks(banks, 4);
	if (count == 0)
		return 0;

	return banks[0].start + banks[0].size - 16;
}


/* store the default entry point of the last loaded object, shared by
 * every cpu that has no entry point override of its own
 */

void target_set_run_entry(uint32_t entry)
{
	default_entry     = entry;
	default_entry_set = true;
}


/* request a stop of the running core from an asynchronous context (the
 * ctrl+c handler); only sets a flag, the run loop performs the halting
 */

void target_run_interrupt(void)
{
	run_interrupt = 1;
}


bool target_run_was_interrupted(void)
{
	return run_was_interrupted;
}


void target_set_loaded_object(const char *path, uint32_t entry, uint32_t cpu)
{
	snprintf(loaded_object_path, sizeof(loaded_object_path), "%s", path);
	loaded_object_entry = entry;
	loaded_object_cpu   = cpu;
	loaded_object_valid = true;
}


void target_clear_loaded_object(void)
{
	loaded_object_path[0] = '\0';
	loaded_object_entry   = 0;
	loaded_object_valid   = false;
}


bool target_get_loaded_object(char *path, size_t path_len, uint32_t *entry, uint32_t *cpu)
{
	if (!loaded_object_valid)
		return false;

	if (path != NULL)
		snprintf(path, path_len, "%s", loaded_object_path);

	if (entry != NULL)
		(*entry) = loaded_object_entry;

	if (cpu != NULL)
		(*cpu) = loaded_object_cpu;

	return true;
}


uint8_t target_run(uint8_t cpu_id)
{
	uint32_t addr;


	if (!target_get_entry_point(cpu_id, &addr)) {
		if (!target_get_ram_base(&addr))
			addr = soc_target_get(connected_cpu_type).sdram_start;
	}

	return run_start(cpu_id, addr);
}


/* run the active cpu from the given address instead of the entry point
 * of the last loaded object, as the run command does with an address
 * parameter
 *
 * @param cpu_id the cpu to run
 * @param addr the address the execution starts at
 *
 * @return the trap status of the stopped core
 */

uint8_t target_run_from(uint8_t cpu_id, uint32_t addr)
{
	return run_start(cpu_id, addr);
}


static uint32_t target_extract_trap(uint32_t cpu)
{
	uint32_t tt;
	uint32_t tbr_tt;


	tt = dsu_get_reg_trap(cpu) & 0xff0;
	tt >>= 4;
	tbr_tt = dsu_get_reg_tbr(cpu) & 0xff0;
	tbr_tt >>= 4;

	if (tt == 0x80 && tbr_tt != 0x80)
		return tbr_tt;

	return tt;
}


static void target_fill_stop_info(uint32_t cpu, struct target_stop_info *info)
{
	uint32_t tt;


	tt = target_extract_trap(cpu);

	memset(info, 0, sizeof((*info)));
	info->cpu  = cpu;
	info->tt   = (uint8_t)tt;
	info->pc   = dsu_get_reg_pc(cpu);
	info->npc  = dsu_get_reg_npc(cpu);
	info->signal = target_signal_from_trap(tt);

	if (tt == 0x81)
		info->kind = TARGET_STOP_BREAKPOINT;
	else if (tt == 0x0b)
		info->kind = TARGET_STOP_WATCHPOINT;
	else
		info->kind = TARGET_STOP_TRAP;
}


/**
 * @brief translate a SPARC trap type to a GDB signal number
 *
 * @param tt: the 8-bit DSU trap type
 *
 * @return the signal number reported to GDB
 */

uint8_t target_signal_from_trap(uint32_t tt)
{
	/* GDB wire signal numbers, not the host Linux <signal.h> values */
#define TARGET_GDB_SIGNAL_HUP	1
#define TARGET_GDB_SIGNAL_INT	2
#define TARGET_GDB_SIGNAL_ILL	4
#define TARGET_GDB_SIGNAL_TRAP	5
#define TARGET_GDB_SIGNAL_EMT	7
#define TARGET_GDB_SIGNAL_FPE	8
#define TARGET_GDB_SIGNAL_BUS	10
#define TARGET_GDB_SIGNAL_SEGV	11

	if (tt >= 0x80)
		return TARGET_GDB_SIGNAL_TRAP;

	if (tt >= 0x11 && tt <= 0x1f)
		return TARGET_GDB_SIGNAL_INT;

	switch (tt) {
	case 0x02:
	case 0x03:
		return TARGET_GDB_SIGNAL_ILL;
	case 0x08:
	case 0x2a:
		return TARGET_GDB_SIGNAL_FPE;
	case 0x04:
	case 0x0a:
	case 0x24:
		return TARGET_GDB_SIGNAL_EMT;
	case 0x07:
		return TARGET_GDB_SIGNAL_BUS;
	case 0x01:
	case 0x09:
	case 0x2b:
		return TARGET_GDB_SIGNAL_SEGV;
	case 0x0b:
		return TARGET_GDB_SIGNAL_TRAP;
	default:
		return TARGET_GDB_SIGNAL_HUP;
	}
}


/**
 * @brief halt the selected processor for GDB attach if it is running
 *
 * @param cpu: the processor number
 *
 * @return JTAG_STATUS_OK when the processor is stopped in debug mode
 */

jtag_status target_attach_cpu(uint32_t cpu)
{
	if (cpu >= target_get_cpu_count())
		return JTAG_STATUS_INVALID_PARAMETER;

	if (dsu_get_cpu_state(cpu))
		return JTAG_STATUS_IO_ERROR;

	if (!dsu_get_cpu_in_debug_mode(cpu)) {
		if (!dsu_force_debug_mode(cpu))
			return JTAG_STATUS_IO_ERROR;
	}

	target_running = false;

	return JTAG_STATUS_OK;
}


/**
 * @brief detach from the selected processor, leaving it stopped
 *
 * @param cpu: the processor number
 */

void target_detach_cpu(uint32_t cpu)
{
	(void)cpu;
}


/**
 * @brief resume a stopped processor from its current state without reset
 *
 * @param cpu: the processor number
 *
 * @return JTAG_STATUS_OK when the resume request was issued
 */

jtag_status target_continue(uint32_t cpu)
{
	if (cpu >= target_get_cpu_count())
		return JTAG_STATUS_INVALID_PARAMETER;

	if (dsu_get_cpu_state(cpu))
		return JTAG_STATUS_IO_ERROR;

	if (!dsu_get_cpu_in_debug_mode(cpu)) {
		if (!dsu_force_debug_mode(cpu))
			return JTAG_STATUS_IO_ERROR;
	}

	run_interrupt       = 0;
	run_was_interrupted = false;

	target_resume_prep(cpu);
	target_resume_go(cpu);
	target_running = true;

	return JTAG_STATUS_OK;
}


/**
 * @brief single-step a stopped processor for one instruction
 *
 * @param cpu: the processor number
 *
 * @return JTAG_STATUS_OK when the single-step request was issued
 */

jtag_status target_step(uint32_t cpu)
{
	uint32_t value;


	if (cpu >= target_get_cpu_count() || cpu >= 16)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (dsu_get_cpu_state(cpu))
		return JTAG_STATUS_IO_ERROR;

	if (!dsu_get_cpu_in_debug_mode(cpu)) {
		if (!dsu_force_debug_mode(cpu))
			return JTAG_STATUS_IO_ERROR;
	}

	run_interrupt       = 0;
	run_was_interrupted = false;

	target_resume_prep(cpu);

	value = (0x0000ffffu & ~(1u << cpu)) | (1u << (16 + cpu));
	iowrite32(soc_target_get(connected_cpu_type).dsu_ctrl + DSU_BREAK_STEP, value);
	target_running = true;

	return JTAG_STATUS_OK;
}


/**
 * @brief poll the selected processor and forwarding devices for a GDB stop
 *
 * @param cpu: the processor number
 * @param info: receives the stop state when the processor is stopped
 *
 * @return 1 when stopped, 0 while running, -1 on an error
 */

int target_poll_stop(uint32_t cpu, struct target_stop_info *info)
{
	int count;


	if (!info || cpu >= target_get_cpu_count())
		return -1;

	if (target_running && (run_interrupt || timelock_expired())) {
		bool was_interrupt;


		was_interrupt = run_interrupt != 0;
		run_interrupt = 0;
		run_was_interrupted = true;

		if (!dsu_get_cpu_in_debug_mode(cpu)) {
			if (!dsu_force_debug_mode(cpu))
				return -1;
		}

		target_fill_stop_info(cpu, info);
		info->kind        = was_interrupt ? TARGET_STOP_INTERRUPT : TARGET_STOP_TIMELOCK;
		info->signal      = SIGINT;
		info->interrupted = true;
		target_running    = false;

		return 1;
	}

	if (target_running) {
		count = forward_poll();
		forward_input_poll();
		forward_stdin_poll();

		if (count != 0)
			return 0;
	}

	if (!dsu_get_cpu_in_debug_mode(cpu))
		return 0;

	target_fill_stop_info(cpu, info);
	target_running = false;

	return 1;
}


static bool target_memory_range_valid(uint32_t addr, size_t len)
{
	return (uint64_t)addr + (uint64_t)len <= 0x100000000ULL;
}


static jtag_status target_mem_read_physical(uint32_t addr, uint8_t *buf, size_t len)
{
	jtag_status status;

	uint32_t value;
	uint32_t word;
	uint32_t word_addr;
	uint32_t lane;
	uint32_t take;
	uint32_t words;
	uint32_t i;
	uint32_t scratch[256];


	if (!len)
		return JTAG_STATUS_OK;

	if (!iface || !iface->ioread32_status || !iface->ioread32_inc_status)
		return JTAG_STATUS_INVALID_PARAMETER;

	while (len) {
		lane = addr & 3u;

		if (lane != 0 || len < 4) {
			word_addr = addr & ~3u;
			status = iface->ioread32_status(word_addr, &word);
			if (status != JTAG_STATUS_OK)
				return status;

			take = 4 - lane;
			if ((size_t)take > len)
				take = (uint32_t)len;

			for (i = 0; i < take; i++)
				buf[i] = (uint8_t)(word >> (8 * (3 - (lane + i))));

			addr += take;
			buf  += take;
			len  -= take;
			continue;
		}

		words = (uint32_t)(len / 4);
		if (words > 256)
			words = 256;

		status = iface->ioread32_inc_status(addr, scratch, (uint16_t)words);
		if (status != JTAG_STATUS_OK)
			return status;

		for (i = 0; i < words; i++) {
			value = scratch[i];
			buf[i * 4 + 0] = (uint8_t)(value >> 24);
			buf[i * 4 + 1] = (uint8_t)(value >> 16);
			buf[i * 4 + 2] = (uint8_t)(value >> 8);
			buf[i * 4 + 3] = (uint8_t)value;
		}

		addr += words * 4;
		buf  += words * 4;
		len  -= words * 4;
	}

	return JTAG_STATUS_OK;
}


static jtag_status target_mem_write_physical(uint32_t addr, const uint8_t *buf, size_t len)
{
	jtag_status status;

	uint32_t value;
	uint32_t word;
	uint32_t word_addr;
	uint32_t lane;
	uint32_t take;
	uint32_t words;
	uint32_t i;
	uint32_t shift;
	uint32_t mask;
	uint32_t scratch[256];


	if (!len)
		return JTAG_STATUS_OK;

	if (!iface || !iface->ioread32_status || !iface->iowrite32_status ||
	    !iface->iowrite32_inc_status)
		return JTAG_STATUS_INVALID_PARAMETER;

	while (len) {
		lane = addr & 3u;

		if (lane != 0 || len < 4) {
			word_addr = addr & ~3u;
			status = iface->ioread32_status(word_addr, &word);
			if (status != JTAG_STATUS_OK)
				return status;

			take = 4 - lane;
			if ((size_t)take > len)
				take = (uint32_t)len;

			for (i = 0; i < take; i++) {
				shift = 8 * (3 - (lane + i));
				mask  = 0xffu << shift;
				word  = (word & ~mask) | ((uint32_t)buf[i] << shift);
			}

			status = iface->iowrite32_status(word_addr, word);
			if (status != JTAG_STATUS_OK)
				return status;

			addr += take;
			buf  += take;
			len  -= take;
			continue;
		}

		words = (uint32_t)(len / 4);
		if (words > 256)
			words = 256;

		for (i = 0; i < words; i++) {
			scratch[i] = ((uint32_t)buf[i * 4 + 0] << 24) |
				     ((uint32_t)buf[i * 4 + 1] << 16) |
				     ((uint32_t)buf[i * 4 + 2] << 8) |
				     (uint32_t)buf[i * 4 + 3];
		}

		status = iface->iowrite32_inc_status(addr, scratch, (uint16_t)words);
		if (status != JTAG_STATUS_OK)
			return status;

		addr += words * 4;
		buf  += words * 4;
		len  -= words * 4;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief read arbitrary bytes from target memory or the enabled MMU space
 *
 * @param cpu: the processor whose MMU and debug path are used
 * @param addr: the target address
 * @param buf: the destination buffer
 * @param len: the number of bytes to read
 *
 * @return JTAG_STATUS_OK on success
 */

jtag_status target_mem_read(uint32_t cpu, uint32_t addr, uint8_t *buf, size_t len)
{
	jtag_status status;

	uint32_t pa;
	uint32_t pte;
	uint32_t chunk;
	uint32_t page_left;

	enum mmu_translate_status translate_status;

	int mmu_mode;
	int mmu_checked;


	if (!buf || len > 0xffffffffULL)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (!len)
		return JTAG_STATUS_OK;

	if (!target_memory_range_valid(addr, len))
		return JTAG_STATUS_INVALID_PARAMETER;

	if (!iface)
		return JTAG_STATUS_INVALID_PARAMETER;

	mmu_mode    = -1;
	mmu_checked = 0;

	while (len) {
		if (mmu_mode == 0) {
			pa    = addr;
			chunk = (uint32_t)len;
		} else {
			translate_status = mmu_translate(cpu, addr, 0, false, false, &pa, &pte);
			if (translate_status == MMU_TRANSLATE_DISABLED) {
				if (mmu_checked && mmu_mode != 0)
					return JTAG_STATUS_IO_ERROR;

				mmu_mode    = 0;
				mmu_checked = 1;
				pa          = addr;
				chunk       = (uint32_t)len;
			} else if (translate_status == MMU_TRANSLATE_VALID) {
				mmu_mode    = 1;
				mmu_checked = 1;
				page_left   = 0x1000u - (addr & 0xfffu);
				chunk       = page_left;
				if ((size_t)chunk > len)
					chunk = (uint32_t)len;
			} else {
				return JTAG_STATUS_IO_ERROR;
			}
		}

		status = target_mem_read_physical(pa, buf, chunk);
		if (status != JTAG_STATUS_OK)
			return status;

		addr += chunk;
		buf  += chunk;
		len  -= chunk;
	}

	return JTAG_STATUS_OK;
}


/**
 * @brief write arbitrary bytes to target memory or the enabled MMU space
 *
 * @param cpu: the processor whose MMU and debug path are used
 * @param addr: the target address
 * @param buf: the source buffer
 * @param len: the number of bytes to write
 *
 * @return JTAG_STATUS_OK on success
 */

jtag_status target_mem_write(uint32_t cpu, uint32_t addr, const uint8_t *buf, size_t len)
{
	jtag_status status;

	uint32_t pa;
	uint32_t pte;
	uint32_t chunk;
	uint32_t page_left;

	enum mmu_translate_status translate_status;

	int mmu_mode;
	int mmu_checked;


	if (!buf || len > 0xffffffffULL)
		return JTAG_STATUS_INVALID_PARAMETER;

	if (!len)
		return JTAG_STATUS_OK;

	if (!target_memory_range_valid(addr, len))
		return JTAG_STATUS_INVALID_PARAMETER;

	if (!iface)
		return JTAG_STATUS_INVALID_PARAMETER;

	mmu_mode    = -1;
	mmu_checked = 0;

	while (len) {
		if (mmu_mode == 0) {
			pa    = addr;
			chunk = (uint32_t)len;
		} else {
			translate_status = mmu_translate(cpu, addr, 0, false, false, &pa, &pte);
			if (translate_status == MMU_TRANSLATE_DISABLED) {
				if (mmu_checked && mmu_mode != 0)
					return JTAG_STATUS_IO_ERROR;

				mmu_mode    = 0;
				mmu_checked = 1;
				pa          = addr;
				chunk       = (uint32_t)len;
			} else if (translate_status == MMU_TRANSLATE_VALID) {
				mmu_mode    = 1;
				mmu_checked = 1;
				page_left   = 0x1000u - (addr & 0xfffu);
				chunk       = page_left;
				if ((size_t)chunk > len)
					chunk = (uint32_t)len;
			} else {
				return JTAG_STATUS_IO_ERROR;
			}
		}

		status = target_mem_write_physical(pa, buf, chunk);
		if (status != JTAG_STATUS_OK)
			return status;

		addr += chunk;
		buf  += chunk;
		len  -= chunk;
	}

	return JTAG_STATUS_OK;
}


/* run the on-target wash program on the CPU: reset the core, apply the
 * boot preparation, arm the program's register arguments and the trap
 * base, then resume the core; the host polls the marker word until the
 * wash ends (see verbs/wash.c)
 */

void target_wash_run(uint32_t cpu, const struct target_wash_args *args)
{
	/* reset CPU first in case a crash happened in a previous execution */
	target_reset(cpu);

	/* re-assert the boot environment before a run */
	target_run_prep(cpu);

	dsu_set_noforce_debug_mode(cpu);
	dsu_set_cpu_break_on_iu_watchpoint(cpu);
	dsu_set_cpu_halt_mode(cpu);

	dsu_set_force_debug_on_watchpoint(cpu);

	/* the program's register arguments are armed after the register
	 * file is cleared, so the %o window holds exactly the packed
	 * range below
	 */
	dsu_clear_iu_reg_file(cpu);

	dsu_set_output_reg(cpu, 0, 0, args->start);
	dsu_set_output_reg(cpu, 0, 1, args->end);
	dsu_set_output_reg(cpu, 0, 2, args->marker);
	dsu_set_output_reg(cpu, 0, 4, args->value);
	dsu_set_output_reg(cpu, 0, 6, args->sp);

	target_resume_prep(cpu);

	/* the special-register block written after the DSU control write,
	 * in order: Y, PSR, WIM, TBR, PC, NPC and FSR
	 */
	dsu_set_reg_y(cpu, 0x0);
	dsu_set_reg_psr(cpu, 0xf30010e0);
	dsu_set_reg_wim(cpu, 0x2);
	dsu_set_reg_tbr(cpu, args->tbr);
	dsu_set_reg_pc(cpu, args->prog_addr);
	dsu_set_reg_npc(cpu, args->prog_addr + 0x4);
	dsu_set_reg_fsr(cpu, 0x00040000);

	target_resume_go(cpu);
}


uint32_t ioread32(uint32_t addr)
{
	return iface->ioread32(addr);
}


void iowrite32(uint32_t addr, uint32_t data)
{
	iface->iowrite32(addr, data);
}


void ioread32_buffer(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	ioread32_progress(start_addr, data, size, false);
}


void ioread32_progress(uint32_t start_addr, uint32_t *data, uint16_t size, bool progress)
{
	uint16_t read_size;
	uint16_t read_chunks;

	uint32_t addr;

	size_t i;
	size_t j;

	/* allocate the temp_data array outside the loop with max size */
	uint32_t temp_data[256];


	/* optional terminal progress output */
	if (progress)
		printf("Reading data from memory...\n");

	/* how many individual read chunks are needed */
	read_chunks = ceil((float)size / 256.0);

	for (i = 0; i < read_chunks; i++) {
		addr = start_addr + 1024 * i;

		/* number of DWORDS to read */
		/* last read is not a full 1024B chunk */
		if (i == read_chunks - 1 && size % 256 != 0)
			/* remainder */
			read_size = size % 256;
		else
			read_size = 256;

		memset(temp_data, 0, sizeof(temp_data[0]) * read_size);

		iface->ioread32_inc(addr, temp_data, read_size);

		for (j = 0; j < read_size; j++)
			data[i * 256 + j] = temp_data[j];

		/* optional terminal progress output */
		if (progress)
			print_progress_bar(i + 1, read_chunks, "reading");
	}

	/* optional terminal progress output */
	if (progress)
		printf("\nReading data from memory... completed.\n");
}


void iowrite32_buffer(uint32_t start_addr, uint32_t *data, uint16_t size)
{
	iowrite32_progress(start_addr, data, size, false);
}


void iowrite32_progress(uint32_t start_addr, uint32_t *data, uint16_t size, bool progress)
{
	uint16_t write_size;
	uint16_t write_chunks;

	uint32_t addr;

	size_t i;
	size_t j;

	/* allocate the temp_data array outside the loop with max size */
	uint32_t temp_data[256];


	/* optional terminal progress output */
	if (progress)
		printf("Writing data to memory...\n");

	/* how many individual write chunks are needed */
	write_chunks = ceil((float)size / 256.0);

	for (i = 0; i < write_chunks; i++) {
		addr = start_addr + 1024 * i;

		/* number of DWORDS to write */
		/* last write is not a full 1024B chunk */
		if (i == write_chunks - 1 && size % 256 != 0)
			/* remainder */
			write_size = size % 256;
		else
			write_size = 256;

		for (j = 0; j < write_size; j++)
			temp_data[j] = data[i * 256 + j];

		iface->iowrite32_inc(addr, temp_data, write_size);

		/* optional terminal progress output */
		if (progress)
			print_progress_bar(i + 1, write_chunks, "writing");
	}

	/* optional terminal progress output */
	if (progress)
		printf("\nWriting data to memory... completed.\n");
}
