/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/info_mkprom2.c
 *
 * @brief the info mkprom2 console subcommand
 *
 * Prints the basic mkprom2 command line switches for the connected
 * target, derived from the memory controller configuration and the
 * output UART. The switch list omits every value equal to the mkprom2
 * default. Values derived from an unreadable controller, such as the
 * GR712RC refresh and tRFC/tRP fields at an undetected clock frequency,
 * are printed in their fallback form.
 *
 * @author Armin Luntzer (armin.luntzer@univie.ac.at)
 * @date   October, 2026
 */

#include <stdint.h>
#include <stdio.h>

#include <address_map.h>
#include <ambapp.h>
#include <info_mkprom2.h>
#include <info_sys.h>
#include <target.h>


/* mkprom2 defaults: a switch is printed only when its value differs */
#define MKPROM_DEFAULT_FREQ		50

#define MKPROM_DEFAULT_BAUD		19200

#define MKPROM_DEFAULT_PNP		0xfffff800

#define MKPROM_DEFAULT_MEMC		0x80000000

#define MKPROM_DEFAULT_UART		0x80000100

#define MKPROM_DEFAULT_IRQMP		0x80000200

#define MKPROM_DEFAULT_GPT		0x80000300

#define MKPROM_DEFAULT_RAMSIZE		2048

#define MKPROM_DEFAULT_RAMWIDTH		32

#define MKPROM_DEFAULT_SDRAM		0

#define MKPROM_DEFAULT_COL		9

#define MKPROM_DEFAULT_TRFC		66

#define MKPROM_DEFAULT_TRP		20

#define MKPROM_DEFAULT_CAS		2

#define MKPROM_DEFAULT_DDRRAM		64

#define MKPROM_DEFAULT_DDRFREQ		90

#define MKPROM_DEFAULT_DDRCOL		1024

/* a refresh period is compared and printed as tenths of a microsecond,
 * so 7.8 us is the default and the value is rounded before the test
 */
#define MKPROM_REFRESH_TENTHS		78

/* GR712RC on-chip static RAM data width: the board uses 64 bits even
 * though the memory controller field carries the 32-bit encoding, so
 * the width is a target property here
 */
#define MKPROM_GR712RC_RAMWIDTH		64

/* MCFG2 field layout (GR712RC-UM v2.17 ch. 5.13.2, Table 30) */
#define MCFG2_TRP			(1U << 30)

#define MCFG2_TRFC_SHIFT		27

#define MCFG2_TRFC_MASK			7

#define MCFG2_TCAS			(1U << 26)

#define MCFG2_SDRAM_BANKSZ_SHIFT	23

#define MCFG2_SDRAM_BANKSZ_MASK		7

#define MCFG2_SDRAM_COLSZ_SHIFT		21

#define MCFG2_SDRAM_COLSZ_MASK		3

#define MCFG2_SDRAM_ENABLE		(1U << 14)

#define MCFG2_RAM_BANKSZ_SHIFT		9

#define MCFG2_RAM_BANKSZ_MASK		0xf

#define MCFG2_RMW			(1U << 6)

#define MCFG2_RAM_WS_SHIFT		2

#define MCFG2_RAM_WS_MASK		3

/* MCFG3 refresh counter (GR712RC-UM v2.17 ch. 5.13.3, Table 31) */
#define MCFG3_REFRESH_SHIFT		12

#define MCFG3_REFRESH_MASK		0x7fff

/* GR740 DDR controller register used to read the DDR geometry; the
 * device reports its register bank at address zero (the SDRAM window),
 * so the configuration register read returns the SDRAM contents there
 */
#define MKPROM_DDR_CONFIG_ADDR		0x4

#define MKPROM_DDR_BSIZE_SHIFT		23

#define MKPROM_DDR_BSIZE_MASK		7

#define MKPROM_DDR_COLSZ_SHIFT		21

#define MKPROM_DDR_COLSZ_MASK		3

#define MKPROM_DDR_REFRESH_MASK		0x7fff


/* refresh period in tenths of a microsecond from the reload value and
 * the clock in Hz; a zero clock yields zero so the caller prints the
 * unreadable form
 */

static uint32_t mkprom_refresh_tenths(uint32_t reload, uint32_t freq_hz)
{
	uint64_t scaled;


	if (!freq_hz)
		return 0;

	scaled = (uint64_t)(reload + 1) * 10000000ULL;

	return (uint32_t)((scaled + freq_hz / 2) / freq_hz);
}


/* print the refresh switch when the period differs from the default */

static void mkprom_print_refresh(uint32_t reload, uint32_t freq_hz, const char *sw)
{
	double period;


	if (!freq_hz) {
		printf(" %s inf", sw);
		return;
	}

	if (mkprom_refresh_tenths(reload, freq_hz) == MKPROM_REFRESH_TENTHS)
		return;

	period = (double)(reload + 1) * 1000000.0 / (double)freq_hz;
	printf(" %s %.1f", sw, period);
}


/* tRFC and tRP timing in ns from the MCFG2 fields and the clock; an
 * undetected clock yields INT32_MIN
 */

static int32_t mkprom_timing(uint32_t cycles, uint32_t freq_hz)
{
	uint32_t freq_mhz;


	if (!freq_hz)
		return INT32_MIN;

	freq_mhz = freq_hz / 1000000;

	return (int32_t)(cycles * 1000 / freq_mhz);
}


/* static SRAM switches: read-modify-write, total size and wait states;
 * the width is the GR712RC board constant
 */

static void mkprom_print_sram(uint32_t mcfg2)
{
	int cpu;

	uint32_t ramws;
	uint32_t ramsize;


	if (mcfg2 & MCFG2_RMW)
		printf(" -rmw");

	ramsize = 8U << ((mcfg2 >> MCFG2_RAM_BANKSZ_SHIFT) & MCFG2_RAM_BANKSZ_MASK);
	if (ramsize != MKPROM_DEFAULT_RAMSIZE)
		printf(" -ramsize %u", ramsize);

	cpu = target_get_connected_cpu_type();
	if (cpu != GR740 && MKPROM_GR712RC_RAMWIDTH != MKPROM_DEFAULT_RAMWIDTH)
		printf(" -ramwidth %u", MKPROM_GR712RC_RAMWIDTH);

	ramws = (mcfg2 >> MCFG2_RAM_WS_SHIFT) & MCFG2_RAM_WS_MASK;
	if (ramws)
		printf(" -ramws %u", ramws);
}


/* FTMCTRL SDRAM switches: total size, column bits, refresh and timings */

static void mkprom_print_sdram(uint32_t mcfg2, uint32_t mcfg3, uint32_t freq_hz)
{
	int32_t trp;
	int32_t trfc;

	uint32_t cas;
	uint32_t colsz;
	uint32_t sdram;
	uint32_t banksz;
	uint32_t reload;


	if (!(mcfg2 & MCFG2_SDRAM_ENABLE))
		return;

	banksz = (mcfg2 >> MCFG2_SDRAM_BANKSZ_SHIFT) & MCFG2_SDRAM_BANKSZ_MASK;
	colsz  = (mcfg2 >> MCFG2_SDRAM_COLSZ_SHIFT) & MCFG2_SDRAM_COLSZ_MASK;
	reload = (mcfg3 >> MCFG3_REFRESH_SHIFT) & MCFG3_REFRESH_MASK;

	sdram = 4U << banksz;
	if (sdram != MKPROM_DEFAULT_SDRAM)
		printf(" -sdram %u", sdram);

	if (8 + colsz != MKPROM_DEFAULT_COL)
		printf(" -col %u", 8 + colsz);

	mkprom_print_refresh(reload, freq_hz, "-refresh");

	trfc = mkprom_timing(((mcfg2 >> MCFG2_TRFC_SHIFT) & MCFG2_TRFC_MASK) + 3, freq_hz);
	if (trfc != MKPROM_DEFAULT_TRFC)
		printf(" -trfc %d", trfc);

	if (mcfg2 & MCFG2_TRP)
		trp = 1;
	else
		trp = 0;

	trp = mkprom_timing(2 + trp, freq_hz);
	if (trp != MKPROM_DEFAULT_TRP)
		printf(" -trp %d", trp);

	if (mcfg2 & MCFG2_TCAS)
		cas = 1;
	else
		cas = 0;

	cas = 2 + cas;
	if (cas != MKPROM_DEFAULT_CAS)
		printf(" -cas %u", cas);
}


/* GR740 DDR switches, decoded from the controller register and the
 * detected clock
 */

static void mkprom_print_ddr(uint32_t freq_hz)
{
	uint32_t bsize;
	uint32_t colsz;
	uint32_t config;
	uint32_t ddrcol;
	uint32_t ddrram;
	uint32_t reload;
	uint32_t freq_mhz;


	config = ioread32(MKPROM_DDR_CONFIG_ADDR);

	bsize  = (config >> MKPROM_DDR_BSIZE_SHIFT) & MKPROM_DDR_BSIZE_MASK;
	colsz  = (config >> MKPROM_DDR_COLSZ_SHIFT) & MKPROM_DDR_COLSZ_MASK;
	reload = config & MKPROM_DDR_REFRESH_MASK;

	ddrram = 8U << bsize;
	if (ddrram != MKPROM_DEFAULT_DDRRAM)
		printf(" -ddrram %u", ddrram);

	freq_mhz = freq_hz / 1000000;
	if (freq_mhz != MKPROM_DEFAULT_DDRFREQ)
		printf(" -ddrfreq %u", freq_mhz);

	mkprom_print_refresh(reload, freq_hz, "-ddrrefresh");

	ddrcol = 512U << colsz;
	if (ddrcol != MKPROM_DEFAULT_DDRCOL)
		printf(" -ddrcol %u", ddrcol);
}


/* APB base of the first GPTIMER, falling back to the GR712RC offset */

static uint32_t mkprom_gptimer_base(void)
{
	uint32_t i;
	uint32_t n;

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);

	for (i = 0; i < n; i++) {
		if (devs[i].vendor == AMBAPP_VENDOR_GAISLER &&
		    devs[i].device == AMBAPP_GAISLER_GPTIMER)
			return devs[i].base;
	}

	return soc_target_get(target_get_connected_cpu_type()).memctrl + 0x300;
}


/**
 * @brief print the basic mkprom2 switches of the connected target
 */

void info_mkprom2(void)
{
	uint32_t gpt;
	uint32_t pnp;
	uint32_t baud;
	uint32_t uart;
	uint32_t mcfg2;
	uint32_t mcfg3;
	uint32_t scaler;
	uint32_t freq_hz;
	uint32_t freq_mhz;

	bool nosram;

	struct soc_target target;


	target = soc_target_get(target_get_connected_cpu_type());

	freq_hz  = target_get_clock_frequency();
	freq_mhz = freq_hz / 1000000;

	mcfg2 = target_mcfg_get_reset_value(1);
	mcfg3 = target_mcfg_get_reset_value(2);

	uart = target.uart0_start;

	gpt = mkprom_gptimer_base();

	pnp = info_sys_scan_root() + AMBA_CONF_AREA + 0x800;

	nosram = target_get_connected_cpu_type() == GR740;

	if (!freq_hz) {
		baud = 38400;
	} else {
		scaler = ioread32(uart + 0xc) & 0xfff;
		baud   = freq_hz / (8 * (scaler + 1));
	}

	printf("  Mkprom2 switches:\n");
	printf("  -leon3");

	if (freq_mhz != MKPROM_DEFAULT_FREQ)
		printf(" -freq %u", freq_mhz);

	if (pnp != MKPROM_DEFAULT_PNP)
		printf(" -pnp 0x%x", pnp);

	if (target.memctrl != MKPROM_DEFAULT_MEMC)
		printf(" -memc 0x%x", target.memctrl);

	if (nosram) {
		if (mcfg2 & MCFG2_RMW)
			printf(" -rmw");
		printf(" -nosram");
	} else {
		mkprom_print_sram(mcfg2);
	}

	mkprom_print_sdram(mcfg2, mcfg3, freq_hz);

	if (uart != MKPROM_DEFAULT_UART)
		printf(" -uart 0x%x", uart);

	if (baud != MKPROM_DEFAULT_BAUD)
		printf(" -baud %u", baud);

	if (target.irqmp != MKPROM_DEFAULT_IRQMP)
		printf(" -irqmp 0x%x", target.irqmp);

	if (gpt != MKPROM_DEFAULT_GPT)
		printf(" -gpt 0x%x", gpt);

	if (nosram)
		mkprom_print_ddr(freq_hz);

	printf("\n");
}
