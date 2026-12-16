/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    verbs/info_reg.c
 *
 * @brief the info reg console subcommand
 *
 * Prints the registers of the devices the 'info sys' report lists, in that
 * report order. Every device type carries a descriptor of its register
 * block: the offset, the repeat count, the repeat stride and the short and
 * long names. A descriptor item prints a single register, repeats a register
 * over an index, or groups a nested descriptor per index. The short names
 * are the ones a register selector accepts, the long names are printed by
 * the listing.
 *
 * @author Armin Luntzer (armin.luntzer@univie.ac.at)
 * @date   October, 2026
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <address_map.h>
#include <ambapp.h>
#include <info_reg.h>
#include <info_sys.h>
#include <leon_dsu.h>
#include <target.h>


#define NROWS(a)	(sizeof(a) / sizeof((a)[0]))

/* repeat counts of a descriptor item; the fixed sizes carry their value,
 * the remaining ones are computed from the device configuration before the
 * walk
 */

enum info_reg_count {
	INFO_REG_CNT_ONE,
	INFO_REG_CNT_2,
	INFO_REG_CNT_4,
	INFO_REG_CNT_7,
	INFO_REG_CNT_8,
	INFO_REG_CNT_224,
	INFO_REG_CNT_DMA,
	INFO_REG_CNT_PORTS,
	INFO_REG_CNT_TIMERS,
	INFO_REG_CNT_CPUS,
	INFO_REG_CNT_IRQCPU,
	INFO_REG_CNT_IRQCTRL,
	INFO_REG_CNT_IOMSTS,
	INFO_REG_CNT_IOGRPS,
	INFO_REG_CNT_L2MTRR,
	INFO_REG_CNT_PULSE,
	INFO_REG_CNT_NR
};

struct info_reg_field {
	uint8_t msb;			/*!< most significant bit */
	uint8_t lsb;			/*!< least significant bit */
	const char *name;		/*!< field short name */
	const char *desc;		/*!< printed field description */
};

struct info_reg_row {
	uint32_t off;			/*!< block offset */
	uint32_t stride;		/*!< repeat stride */
	uint8_t count;			/*!< repeat count selector */
	uint8_t first;			/*!< first index of the repeat */
	bool hidden;			/*!< printed only with -all */
	const char *short_name;		/*!< selector name template */
	const char *name;		/*!< printed name template */
	const struct info_reg_row *sub;	/*!< nested descriptor */
	uint8_t nsub;			/*!< nested descriptor entries */
	const struct info_reg_field *fields;	/*!< decoded field table */
	uint8_t nfields;		/*!< field table entries */
	bool no_addr;			/*!< printed without a block address */
	bool list_only;			/*!< printed only by the name listing */
};

struct info_reg_ctx {
	uint32_t count[INFO_REG_CNT_NR];	/*!< resolved repeat counts */
};

struct info_reg_out {
	const struct info_sys_entry *entry;	/*!< device being walked */
	const struct info_sys_entry *last;	/*!< device whose header printed */
	const char *instance;		/*!< instance name of the device */
	const char *vendor;		/*!< vendor name of the device */
	const char *header;		/*!< block header */
	const char *sel;		/*!< register selector */
	uint64_t value;			/*!< constant register value */
	uint32_t cpu;			/*!< cpu of the diagnostic window */
	bool constant;			/*!< use the constant value */
	bool list;			/*!< print the register names only */
	bool asi;			/*!< read through the diagnostic window */
	bool pending;			/*!< field block separator pending */
};

static const struct info_reg_field info_reg_spw_ctrl_fields[] = {
	{31, 31, "ra",   "RMAP available"},
	{30, 30, "rx",   "RX unaligned access"},
	{29, 29, "rc",   "RMAP CRC available"},
	{28, 27, "nch",  "Number of DMA channels"},
	{26, 26, "po",   "Number of ports"},
	{25, 25, "cc",   "CCSDS/CCITT CRC-16 available"},
	{24, 24, "id",   "Interrupt distribution available"},
	{22, 22, "le",   "Loop-back enable"},
	{21, 21, "ps",   "Port select"},
	{20, 20, "np",   "No port force"},
	{19, 18, "pnpa", "SpaceWire Plug-and-Play available"},
	{17, 17, "rd",   "RMAP buffer disable"},
	{16, 16, "re",   "RMAP Enable"},
	{15, 15, "pe",   "SpaceWire Plug-and-Play enable"},
	{13, 13, "tl",   "Transmitter enable lock control"},
	{12, 12, "tf",   "Time-code control flag filter"},
	{11, 11, "tr",   "Time Rx Enable"},
	{10, 10, "tt",   "Time Tx Enable"},
	{9,  9,  "li",   "Link error IRQ"},
	{8,  8,  "tq",   "Tick-out IRQ"},
	{6,  6,  "rs",   "Reset"},
	{5,  5,  "pm",   "Promiscuous Mode"},
	{4,  4,  "ti",   "Tick In"},
	{3,  3,  "ie",   "Interrupt Enable"},
	{2,  2,  "as",   "Autostart"},
	{1,  1,  "ls",   "Link Start"},
	{0,  0,  "ld",   "Link Disable"}
};

static const struct info_reg_field info_reg_spw_dma_ctrl_fields[] = {
	{31, 31, "ra",  "RMAP available"},
	{30, 30, "rx",  "RX unaligned access"},
	{29, 29, "rc",  "RMAP CRC available"},
	{28, 27, "nch", "Number of DMA channels"},
	{24, 24, "id",  "Interrupt distribution available"},
	{23, 23, "me",  "Memory error truncation enable"},
	{17, 17, "rd",  "RMAP buffer disable"},
	{16, 16, "re",  "RMAP Enable"},
	{8,  8,  "tq",  "Tick-out IRQ"},
	{6,  6,  "rs",  "Reset"},
	{5,  5,  "pm",  "Promiscuous Mode"},
	{4,  4,  "ti",  "Tick In"},
	{3,  3,  "ie",  "Interrupt Enable"}
};

static const struct info_reg_field info_reg_spw_status_fields[] = {
	{27, 26, "nrxd", "Number of receive descriptors"},
	{25, 24, "ntxd", "Number of transmit descriptors"},
	{23, 21, "ls",   "Link State"},
	{9,  9,  "ap",   "Active port"},
	{8,  8,  "ee",   "Early EOP/EEP"},
	{7,  7,  "ia",   "Invalid Address"},
	{4,  4,  "pe",   "Parity Error"},
	{3,  3,  "de",   "Disconnect Error"},
	{2,  2,  "er",   "Escape Error"},
	{1,  1,  "ce",   "Credit Error"},
	{0,  0,  "to",   "Tick Out"}
};

static const struct info_reg_field info_reg_spw_dma_status_fields[] = {
	{30, 28, "nirq", "Number of interrupts"},
	{27, 26, "nrxd", "Number of receive descriptors"},
	{25, 24, "ntxd", "Number of transmit descriptors"},
	{12, 12, "me",   "Memory error packet truncation"},
	{8,  8,  "ee",   "Early EOP/EEP"},
	{7,  7,  "ia",   "Invalid Address"},
	{0,  0,  "to",   "Tick Out"}
};

static const struct info_reg_field info_reg_spw_defaddr_fields[] = {
	{15, 8, "defmask", "Default mask"},
	{7,  0, "defaddr", "Default address"}
};

static const struct info_reg_field info_reg_spw_clkdiv_fields[] = {
	{15, 8, "clkdivstart", "Clock divisor startup"},
	{7,  0, "clkdivrun",   "Clock divisor run"}
};

static const struct info_reg_field info_reg_spw_dkey_fields[] = {
	{7, 0, "destkey", "Destination key"}
};

static const struct info_reg_field info_reg_spw_time_fields[] = {
	{7, 6, "tctrl",   "Time control flags"},
	{5, 0, "timecnt", "Time counter"}
};

static const struct info_reg_field info_reg_spw_dma_time_fields[] = {
	{31, 24, "tcmsk",   "Time-code filter mask"},
	{23, 16, "tcval",   "Time-code filter value"},
	{7,  6,  "tctrl",   "Time control flags"},
	{5,  0,  "timecnt", "Time counter"}
};

static const struct info_reg_field info_reg_spw_intctrl_fields[] = {
	{31, 26, "intnum", "Interrupt number"},
	{24, 24, "ee",     "Int-code transmit on early EOP/EEP"},
	{23, 23, "ia",     "Int-code transmit on invalid address"},
	{20, 20, "tq",     "Int-code timeout IRQ enable"},
	{19, 19, "aq",     "Int-code-ack receive IRQ enable"},
	{18, 18, "iq",     "Int-code receive IRQ enable"},
	{15, 15, "aa",     "Handle all interrupt ack codes"},
	{14, 14, "at",     "Int. ack / ext. int. tickout enable"},
	{13, 13, "it",     "Int. tickout enable"},
	{7,  7,  "id",     "Int-code discarded"},
	{6,  6,  "ii",     "Interrupt-code tick-in"},
	{5,  0,  "txint",  "Transmit int-code / int-ack-code"}
};

static const struct info_reg_field info_reg_spw_ch_ctrl_fields[] = {
	{31, 26, "intnum", "Interrupt-number"},
	{23, 23, "ep",     "EEP termination"},
	{22, 22, "tr",     "Truncated"},
	{21, 21, "ie",     "Int-code transmit enable on EEP"},
	{20, 20, "it",     "Int-code transmit enable on truncation"},
	{19, 19, "rp",     "Receive packet IRQ"},
	{18, 18, "tp",     "Transmit packet IRQ"},
	{17, 17, "tl",     "Transmitter enable lock"},
	{16, 16, "le",     "Link error disable"},
	{15, 15, "sp",     "Strip pid"},
	{14, 14, "sa",     "Strip addr"},
	{13, 13, "en",     "Enable addr"},
	{12, 12, "ns",     "No spill"},
	{11, 11, "rd",     "Rx descriptors available"},
	{10, 10, "rx",     "RX active"},
	{9,  9,  "at",     "Abort TX"},
	{8,  8,  "ra",     "RX AHB error"},
	{7,  7,  "ta",     "TX AHB error"},
	{6,  6,  "pr",     "Packet received"},
	{5,  5,  "ps",     "Packet sent"},
	{4,  4,  "ai",     "AHB error interrupt"},
	{3,  3,  "ri",     "Receive interrupt"},
	{2,  2,  "ti",     "Transmit interrupt"},
	{1,  1,  "re",     "Receiver enable"},
	{0,  0,  "te",     "Transmitter enable"}
};

static const struct info_reg_field info_reg_spw_ch_rxmax_fields[] = {
	{24, 2, "rxmaxlen", "RX maximum length"}
};

static const struct info_reg_field info_reg_spw_ch_dma_ctrl_fields[] = {
	{31, 26, "intnum", "Interrupt-number"},
	{23, 23, "ep",     "EEP termination"},
	{22, 22, "tr",     "Truncated"},
	{21, 21, "ie",     "Int-code transmit enable on EEP"},
	{20, 20, "it",     "Int-code transmit enable on truncation"},
	{19, 19, "rp",     "Receive packet IRQ"},
	{18, 18, "tp",     "Transmit packet IRQ"},
	{15, 15, "sp",     "Strip pid"},
	{14, 14, "sa",     "Strip addr"},
	{13, 13, "en",     "Enable addr"},
	{12, 12, "ns",     "No spill"},
	{11, 11, "rd",     "Rx descriptors available"},
	{10, 10, "rx",     "RX active"},
	{9,  9,  "at",     "Abort TX"},
	{8,  8,  "ra",     "RX AHB error"},
	{7,  7,  "ta",     "TX AHB error"},
	{6,  6,  "pr",     "Packet received"},
	{5,  5,  "ps",     "Packet sent"},
	{4,  4,  "ai",     "AHB error interrupt"},
	{3,  3,  "ri",     "Receive interrupt"},
	{2,  2,  "ti",     "Transmit interrupt"},
	{1,  1,  "re",     "Receiver enable"},
	{0,  0,  "te",     "Transmitter enable"}
};

static const struct info_reg_field info_reg_spw_ch_addr_fields[] = {
	{15, 8, "mask", "Mask"},
	{7,  0, "addr", "Address"}
};

static const struct info_reg_field info_reg_iommu_cap0_fields[] = {
	{31, 31, "a",    "APV"},
	{30, 30, "ac",   "APV Cache"},
	{29, 29, "ca",   "APV Cache Addressing"},
	{28, 28, "cp",   "APV Cache Pipeline"},
	{23, 20, "narb", "ASMP Register Blocks"},
	{19, 19, "cs",   "Configurable Page Size"},
	{18, 17, "ft",   "Fault Tolerance"},
	{16, 16, "st",   "Statistics"},
	{15, 15, "i",    "IOMMU functionality enable"},
	{14, 14, "it",   "IOMMU TLB"},
	{13, 13, "ia",   "IOMMU Addressing"},
	{12, 12, "ip",   "IOMMU TLB ADdress Pipeline"},
	{8,  8,  "mb",   "Multi-bus"},
	{7,  4,  "grps", "Number of groups"},
	{3,  0,  "msts", "Number of masters"},
};

static const struct info_reg_field info_reg_iommu_ctrl_fields[] = {
	{20, 18, "pgsz",  "Page Size"},
	{17, 17, "lb",    "Lookup bus"},
	{16, 16, "sp",    "SPLIT support"},
	{15, 12, "itr",   "IOMMU Translation Range"},
	{11, 11, "dp",    "Disable Prefetch"},
	{10, 10, "siv",   "Save Invalid IOPTE"},
	{9,  8,  "hprot", "HPROT encoding"},
	{7,  7,  "au",    "Always Update"},
	{6,  6,  "wp",    "Write Protection Only"},
	{5,  5,  "dm",    "Diagnostic Mode"},
	{4,  4,  "gs",    "Group-Set-addressing"},
	{3,  3,  "ce",    "Cache/TLB Enable"},
	{2,  1,  "pm",    "Protection Mode"},
	{0,  0,  "en",    "Enable"},
};

static const struct info_reg_field info_reg_iommu_flush_fields[] = {
	{7, 4, "fgrp", "Flush Group"},
	{1, 1, "gf",   "Group Flush"},
	{0, 0, "f",    "Flush"},
};

static const struct info_reg_field info_reg_iommu_status_fields[] = {
	{5, 5, "pe", "Parity Error"},
	{4, 4, "de", "Diagnostic Mode Enabled"},
	{3, 3, "fc", "Flush Completed"},
	{2, 2, "fl", "Flush Started"},
	{1, 1, "ad", "Access Denied"},
	{0, 0, "te", "Translation Error"},
};

static const struct info_reg_field info_reg_iommu_imask_fields[] = {
	{5, 5, "pei", "Parity Error Interrupt"},
	{3, 3, "fci", "Flush Completed Interrupt"},
	{2, 2, "fli", "Flush Started Interrupt"},
	{1, 1, "adi", "Access Denied Interrupt"},
	{0, 0, "tei", "Translateion Error Interrupt"},
};

static const struct info_reg_field info_reg_iommu_fail_fields[] = {
	{31, 5, "faddr",   "Failing Address"},
	{4,  4, "fw",      "Failing Write"},
	{3,  0, "fmaster", "Failing Master"},
};

static const struct info_reg_field info_reg_iommu_diaga_fields[] = {
	{31, 31, "da",      "Diagnostic Access"},
	{30, 30, "rw",      "Read/Write"},
	{21, 21, "dp",      "Data Parity error"},
	{20, 20, "tp",      "Tag Parity error"},
	{18, 0,  "setaddr", "Cache Set Address"},
};

static const struct info_reg_field info_reg_l2c_ctrl_fields[] = {
	{31, 31, "en",    "Cache enable"},
	{30, 30, "edac",  "EDAC enable"},
	{29, 28, "repl",  "Replacement policy"},
	{18, 16, "bbs",   "Backend bus size"},
	{15, 12, "iway",  "Way to replace"},
	{11, 8,  "lock",  "Number of locked ways"},
	{5,  5,  "hprhb", "Read access bypass (HPROT)"},
	{4,  4,  "hpb",   "All accesses are bufferable (HPROT)"},
	{3,  3,  "uc",    "Bus usage status mode"},
	{2,  2,  "hc",    "Hit rate status mode"},
	{1,  1,  "wp",    "Write policy"},
	{0,  0,  "hp",    "Use HPROT to determine cachability."},
};

static const struct info_reg_field info_reg_l2c_status_fields[] = {
	{31, 29, "rev",    "Revision"},
	{25, 25, "dp",     "Data priming supported"},
	{24, 24, "lsize",  "Cache line size"},
	{23, 23, "fttime", "FT access timing is simulated"},
	{22, 22, "edac",   "Memory protection implemented"},
	{21, 16, "mtrr",   "Number of MTRR registers"},
	{15, 13, "bbw",    "Backend bus width"},
	{12, 2,  "css",    "Cache set size in kB"},
	{1,  0,  "way",    "Multi-Way configuration"},
};

static const struct info_reg_field info_reg_l2c_error_fields[] = {
	{31, 28, "ahbmst",   "AHB master that generated the access"},
	{27, 27, "scrub",    "Error was trigged by the scrubber"},
	{26, 24, "type",     "Access/Error type"},
	{23, 23, "td",       "Tag or data error"},
	{22, 22, "cor",      "Correctable or uncorrectable"},
	{21, 21, "multi",    "Multiple error has occurred"},
	{20, 20, "valid",    "Error register contains valid error"},
	{19, 19, "diseresp", "Disable error resp. for uncorr. error"},
	{18, 16, "cec",      "Correctable EDAC error counter"},
	{15, 12, "irqp",     "Interrupt pending"},
	{11, 8,  "irqm",     "Interrupt mask"},
	{7,  6,  "selcb",    "Select the data-CB for diag. write"},
	{5,  4,  "seltcb",   "Select the tag-CB for diag. write"},
	{3,  3,  "xcb",      "XOR the next data- or tag-CB write"},
	{2,  2,  "rcb",      "Diag. data read returns the CB"},
	{1,  1,  "comp",     "Compare and generate AHB error resp."},
	{0,  0,  "rst",      "Resets the register"},
};

static const struct info_reg_field info_reg_memscrub_ahbstat_fields[] = {
	{31, 22, "cecnt",   "Global correctable error count"},
	{21, 14, "uecnt",   "Global uncorrectable error count"},
	{13, 13, "done",    "Scrubber run completed"},
	{11, 11, "sec",     "Scrubber error threshold exceeded"},
	{10, 10, "sbc",     "Scrubber block err threshold exceeded"},
	{9,  9,  "ce",      "Correctable Erro"},
	{8,  8,  "ne",      "New Error"},
	{7,  7,  "hwrite",  "The HWRITE signal from the error"},
	{6,  3,  "hmaster", "The HMASTER signal from the error"},
	{2,  0,  "hsize",   "The HSIZE signal from the error"},
};

static const struct info_reg_field info_reg_memscrub_ahbaddr_fields[] = {
	{31, 0, "haddr", "The HADDR signal from the error"},
};

static const struct info_reg_field info_reg_memscrub_ahberrconf_fields[] = {
	{31, 22, "cect",  "Interrupt threshold for corr. error"},
	{21, 14, "uect",  "Interrupt threshold for uncorr. error"},
	{1,  1,  "cecte", "Interrupt enable for corr. error"},
	{0,  0,  "uecte", "Interrupt enable for uncorr. error"},
};

static const struct info_reg_field info_reg_memscrub_scrubstat_fields[] = {
	{31, 22, "sec",      "Number of corr. errs in current run"},
	{21, 14, "sbc",      "Number of corr. errs in current block"},
	{13, 13, "done",     "Scrubber run completed"},
	{3,  1,  "burstlen", "Burst length in 2-log cycles"},
	{0,  0,  "active",   "Current scrubber state"},
};

static const struct info_reg_field info_reg_memscrub_scrubconf_fields[] = {
	{15, 8, "delay", "Delay time between processed blocks"},
	{7,  7, "irqd",  "Interrupt when scrubber has finished"},
	{6,  6, "ec",    "External clear counter enable"},
	{5,  5, "sera",  "Second memory range enable"},
	{4,  4, "loop",  "Loop mode"},
	{3,  2, "mode",  "Scrubber mode"},
	{1,  1, "es",    "External start enable"},
	{0,  0, "scen",  "Scrubber enable"},
};

static const struct info_reg_field info_reg_memscrub_scruberrthr_fields[] = {
	{31, 22, "rect",  "Interrupt threshold for run error"},
	{21, 14, "bect",  "Interrupt threshold for block error"},
	{1,  1,  "recte", "Interrupt enable for run error"},
	{0,  0,  "becte", "Interrupt enable for block error"},
};

static const struct info_reg_field info_reg_ahbtrace_ctrl_fields[] = {
	{31, 16, "dcnt", "Trace buffer delay counter"},
	{15, 15, "ba",   "Bus select available"},
	{14, 12, "bsel", "Bus select"},
	{8,  8,  "pf",   "Performance counter filter"},
	{7,  6,  "bw",   "Bus width"},
	{5,  5,  "rf",   "Retry filter"},
	{4,  4,  "af",   "Address filter"},
	{3,  3,  "fr",   "Filter reads"},
	{2,  2,  "fw",   "Filter writes"},
	{1,  1,  "dm",   "Delay counter mode"},
	{0,  0,  "en",   "Trace enable"},
};

static const struct info_reg_field info_reg_ahbtrace_fltmask_fields[] = {
	{31, 16, "smask", "Slave mask"},
	{15, 0,  "mmask", "Master mask"},
};

static const struct info_reg_field info_reg_ahbtrace_bp1mask_fields[] = {
	{31, 2, "mask", "Breakpoint mask bit 32-2"},
	{1,  1, "ld",   "Break on data store address"},
	{0,  0, "st",   "Break on data load address"},
};

static const struct info_reg_field info_reg_ahbtrace_bp2mask_fields[] = {
	{31, 2, "mask", "Breakpoint mask bit 32-2"},
	{1,  1, "ld",   "Break on data store address"},
	{0,  0, "st",   "Break on data load address"},
};

static const struct info_reg_field info_reg_mcfg_fields[] = {
	{31, 31, "refresh", "SDRAM refresh enable"},
	{30, 30, "trp",     "SDRAM TRP parameter"},
	{29, 27, "trfc",    "SDRAM TRFC parameter"},
	{26, 26, "tcas",    "SDRAM TCAS parameter"},
	{25, 23, "banksz",  "SDRAM bank size"},
	{22, 21, "colsz",   "SDRAM column size"},
	{20, 18, "cmd",     "SDRAM command"},
	{17, 17, "pb",      "Pageburst"},
	{16, 16, "ms",      "Mobile SDR support"},
	{15, 15, "d64",     "SDRAM 64-bit data bus"},
	{14, 0,  "reload",  "Refresh reload value"},
};

static const struct info_reg_field info_reg_sdcfg2_fields[] = {
	{30, 30, "ce",    "Clock enable"},
	{15, 15, "en2t",  "Enable 2T signaling"},
	{14, 14, "dcs",   "Double chip select mode"},
	{13, 13, "bpark", "Bus parking enable"},
};

static const struct info_reg_field info_reg_mcfg5_fields[] = {
	{29, 23, "iohws",  "IO lead out"},
	{13, 7,  "romhws", "ROM lead out"},
};

static const struct info_reg_field info_reg_mcfg6_fields[] = {
	{13, 7, "ramhws", "RAM lead out"},
};

static const struct info_reg_field info_reg_mcfg7_fields[] = {
	{31, 16, "brdyncnt", "Bus ready count"},
	{15, 0,  "brdynrld", "Bus ready reload value"},
};

static const struct info_reg_field info_reg_router_rtrcfg_fields[] = {
	{31, 27, "sp", "SpaceWire ports"},
	{26, 22, "ap", "AMBA ports"},
	{21, 17, "fp", "FIFO ports"},
	{15, 15, "sr", "Static routing enable"},
	{14, 14, "pe", "SpaceWire Plug-and-Play enable"},
	{13, 13, "ic", "ISR change timer enable"},
	{12, 12, "is", "Dist. int. code selection routine"},
	{11, 11, "ip", "Dist. int. code priority"},
	{10, 10, "ai", "Aux dist. int. enable"},
	{9,  9,  "at", "Aux time-code enable"},
	{8,  8,  "ie", "Dist. int. code enable"},
	{7,  7,  "re", "Reset"},
	{6,  6,  "ee", "Enable extended dist. int."},
	{5,  5,  "aa", "Asynchronous auxiliary interface"},
	{4,  4,  "sa", "Self addressing enable"},
	{3,  3,  "tf", "Time-code control flag mode"},
	{2,  2,  "me", "Memory error"},
	{1,  1,  "ta", "Timers available"},
	{0,  0,  "pp", "Plug and Play available"},
};

static const struct info_reg_field info_reg_router_tc_fields[] = {
	{9, 9, "re", "Reset time-code"},
	{8, 8, "en", "Enable time-codes"},
	{7, 6, "cf", "Time-control flags"},
	{5, 0, "tc", "Time-counter"},
};

static const struct info_reg_field info_reg_router_ver_fields[] = {
	{31, 24, "ma", "Major version"},
	{23, 16, "mi", "Minor version"},
	{15, 8,  "pa", "Patch version"},
	{7,  0,  "id", "Instance ID"},
};

static const struct info_reg_field info_reg_router_idiv_fields[] = {
	{7, 0, "id", "Initialization clock divisor"},
};

static const struct info_reg_field info_reg_router_cfgwe_fields[] = {
	{0, 0, "we", "Configuration write enable"},
};

static const struct info_reg_field info_reg_router_prescaler_fields[] = {
	{15, 0, "rl", "Timer prescaler reload"},
};

static const struct info_reg_field info_reg_router_imask_fields[] = {
	{10, 10, "pe", "Spw PnP error"},
	{9,  9,  "sr", "Spill if not ready"},
	{8,  8,  "rs", "Run-state entry"},
	{7,  7,  "tt", "Time/int-code tick truncation"},
	{6,  6,  "pl", "Packet length trunkation"},
	{5,  5,  "ts", "Timeout spill"},
	{4,  4,  "ac", "Aux configuration port error"},
	{3,  3,  "re", "RMAP error"},
	{2,  2,  "ia", "Invalid address"},
	{1,  1,  "le", "Link error"},
};

static const struct info_reg_field info_reg_router_icodegen_fields[] = {
	{20, 20, "ua", "Int-code generation un-ack mode"},
	{19, 19, "ah", "Int-ack-code handling"},
	{18, 18, "it", "Interrupt type"},
	{19, 19, "te", "Int-ack-code to int-code enable"},
	{16, 16, "en", "Int-code generation enable"},
	{4,  0,  "in", "Interrupt number"},
};

static const struct info_reg_field info_reg_router_cap_fields[] = {
	{22, 20, "pf", "Port N-char FIFO size"},
	{18, 16, "rm", "RMAP maximum data length"},
	{14, 14, "aa", "Async. aux time-code/int-code support"},
	{13, 13, "ax", "Aux time-code/int-code support"},
	{12, 12, "dp", "Dual-port support"},
	{11, 11, "id", "Interrupt dist. support"},
	{10, 10, "sd", "SpaceWire-D support"},
	{9,  5,  "pc", "Port packet counter bits"},
	{4,  0,  "cc", "Port character counter bits"},
};

static const struct info_reg_field info_reg_router_pnpvend_fields[] = {
	{31, 16, "vi", "Spw PnP vendor ID"},
	{15, 0,  "pi", "Spw PnP product ID"},
};

static const struct info_reg_field info_reg_router_pnpuvend_fields[] = {
	{31, 16, "vi", "Spw PnP unit vendor ID"},
	{15, 0,  "pi", "Spw PnP unit product ID"},
};

static const struct info_reg_field info_reg_gpio_cap_fields[] = {
	{18, 18, "pu",     "Pulse register available"},
	{17, 17, "ier",    "Input enable register available"},
	{16, 16, "ifl",    "Interrupt flag register available"},
	{12, 8,  "irqgen", "Interrupt generation setting"},
	{4,  0,  "nlines", "Number of pins in GPIO port - 1"}
};

static const struct info_reg_field info_reg_gpio_irqmap0_fields[] = {
	{28, 24, "irqmap0", "IRQ for I/O line 0"},
	{20, 16, "irqmap1", "IRQ for I/O line 1"},
	{12, 8,  "irqmap2", "IRQ for I/O line 2"},
	{4,  0,  "irqmap3", "IRQ for I/O line 3"},
};

static const struct info_reg_field info_reg_gpio_irqmap1_fields[] = {
	{28, 24, "irqmap4", "IRQ for I/O line 4"},
	{20, 16, "irqmap5", "IRQ for I/O line 5"},
	{12, 8,  "irqmap6", "IRQ for I/O line 6"},
	{4,  0,  "irqmap7", "IRQ for I/O line 7"},
};

static const struct info_reg_field info_reg_gpio_irqmap2_fields[] = {
	{28, 24, "irqmap8",  "IRQ for I/O line 8"},
	{20, 16, "irqmap9",  "IRQ for I/O line 9"},
	{12, 8,  "irqmap10", "IRQ for I/O line 10"},
	{4,  0,  "irqmap11", "IRQ for I/O line 11"},
};

static const struct info_reg_field info_reg_gpio_irqmap3_fields[] = {
	{28, 24, "irqmap12", "IRQ for I/O line 12"},
	{20, 16, "irqmap13", "IRQ for I/O line 13"},
	{12, 8,  "irqmap14", "IRQ for I/O line 14"},
	{4,  0,  "irqmap15", "IRQ for I/O line 15"},
};

static const struct info_reg_field info_reg_irqmp_status_fields[] = {
	{31, 28, "ncpu",   "Number of CPUs - 1"},
	{27, 27, "ba",     "Broadcast Available"},
	{26, 26, "er",     "Extended boot registers available"},
	{19, 16, "eirq",   "Extended IRQ"},
	{1,  0,  "status", "Power-down status of CPU n"},
};

static const struct info_reg_field info_reg_irqmp_status4_fields[] = {
	{31, 28, "ncpu",   "Number of CPUs - 1"},
	{27, 27, "ba",     "Broadcast Available"},
	{26, 26, "er",     "Extended boot registers available"},
	{19, 16, "eirq",   "Extended IRQ"},
	{3,  0,  "status", "Power-down status of CPU n"},
};

static const struct info_reg_field info_reg_irqmp_actrl_fields[] = {
	{31, 28, "nctrl", "Number of internal controllers - 1"},
	{1,  1,  "icf",   "Inter-controller Force"},
	{0,  0,  "l",     "Lock"},
};

static const struct info_reg_field info_reg_irqmp_select1_fields[] = {
	{31, 28, "icsel0", "controller select for cpu 0"},
	{27, 24, "icsel1", "controller select for cpu 1"},
	{23, 20, "icsel2", "controller select for cpu 2"},
	{19, 16, "icsel3", "controller select for cpu 3"},
	{15, 12, "icsel4", "controller select for cpu 4"},
	{11, 8,  "icsel5", "controller select for cpu 5"},
	{7,  4,  "icsel6", "controller select for cpu 6"},
	{3,  0,  "icsel7", "controller select for cpu 7"},
};

static const struct info_reg_field info_reg_irqmp_select2_fields[] = {
	{31, 28, "icsel8",  "controller select for cpu 8"},
	{27, 24, "icsel9",  "controller select for cpu 9"},
	{23, 20, "icsel10", "controller select for cpu 10"},
	{19, 16, "icsel11", "controller select for cpu 11"},
	{15, 12, "icsel12", "controller select for cpu 12"},
	{11, 8,  "icsel13", "controller select for cpu 13"},
	{7,  4,  "icsel14", "controller select for cpu 14"},
	{3,  0,  "icsel15", "controller select for cpu 15"},
};

static const struct info_reg_field info_reg_irqmp_cpuack4_fields[] = {
	{4, 0, "eid", "Extended interrupt ID"},
};

static const struct info_reg_field info_reg_irqmp_errstat_fields[] = {
	{3, 0, "em", "Error mode status of CPU n"},
};

static const struct info_reg_field info_reg_irqmp_baddr_fields[] = {
	{31, 3, "addr", "Entry point for booting"},
	{0,  0, "as",   "Start processor immediately"},
};

static const struct info_reg_field info_reg_irqmp_map0_fields[] = {
	{31, 24, "irqmap0", "Interrupt map for line 0"},
	{23, 16, "irqmap1", "Interrupt map for line 1"},
	{15, 8,  "irqmap2", "Interrupt map for line 2"},
	{7,  0,  "irqmap3", "Interrupt map for line 3"},
};

static const struct info_reg_field info_reg_irqmp_map1_fields[] = {
	{31, 24, "irqmap4", "Interrupt map for line 4"},
	{23, 16, "irqmap5", "Interrupt map for line 5"},
	{15, 8,  "irqmap6", "Interrupt map for line 6"},
	{7,  0,  "irqmap7", "Interrupt map for line 7"},
};

static const struct info_reg_field info_reg_irqmp_map2_fields[] = {
	{31, 24, "irqmap8",  "Interrupt map for line 8"},
	{23, 16, "irqmap9",  "Interrupt map for line 9"},
	{15, 8,  "irqmap10", "Interrupt map for line 10"},
	{7,  0,  "irqmap11", "Interrupt map for line 11"},
};

static const struct info_reg_field info_reg_irqmp_map3_fields[] = {
	{31, 24, "irqmap12", "Interrupt map for line 12"},
	{23, 16, "irqmap13", "Interrupt map for line 13"},
	{15, 8,  "irqmap14", "Interrupt map for line 14"},
	{7,  0,  "irqmap15", "Interrupt map for line 15"},
};

static const struct info_reg_field info_reg_irqmp_map4_fields[] = {
	{31, 24, "irqmap16", "Interrupt map for line 16"},
	{23, 16, "irqmap17", "Interrupt map for line 17"},
	{15, 8,  "irqmap18", "Interrupt map for line 18"},
	{7,  0,  "irqmap19", "Interrupt map for line 19"},
};

static const struct info_reg_field info_reg_irqmp_map5_fields[] = {
	{31, 24, "irqmap20", "Interrupt map for line 20"},
	{23, 16, "irqmap21", "Interrupt map for line 21"},
	{15, 8,  "irqmap22", "Interrupt map for line 22"},
	{7,  0,  "irqmap23", "Interrupt map for line 23"},
};

static const struct info_reg_field info_reg_irqmp_map6_fields[] = {
	{31, 24, "irqmap24", "Interrupt map for line 24"},
	{23, 16, "irqmap25", "Interrupt map for line 25"},
	{15, 8,  "irqmap26", "Interrupt map for line 26"},
	{7,  0,  "irqmap27", "Interrupt map for line 27"},
};

static const struct info_reg_field info_reg_irqmp_map7_fields[] = {
	{31, 24, "irqmap28", "Interrupt map for line 28"},
	{23, 16, "irqmap29", "Interrupt map for line 29"},
	{15, 8,  "irqmap30", "Interrupt map for line 30"},
	{7,  0,  "irqmap31", "Interrupt map for line 31"},
};

static const struct info_reg_field info_reg_greth_ctrl_712_fields[] = {
	{31, 31, "ea", "EDCL available"},
	{30, 28, "bs", "EDCL buffer size"},
	{26, 26, "ma", "MDIO interrupts available"},
	{25, 25, "mc", "Multicast available"},
	{14, 14, "ed", "EDCL Disable"},
	{13, 13, "rd", "RAM debug enable"},
	{12, 12, "dd", "Disable duplex detection"},
	{11, 11, "me", "Multicast enable"},
	{10, 10, "pi", "PHY status change interrupt enable"},
	{7,  7,  "sp", "Speed"},
	{6,  6,  "rs", "Reset"},
	{5,  5,  "pm", "Promiscuous mode"},
	{4,  4,  "fd", "Full duplex"},
	{3,  3,  "ri", "Receiver interrupt"},
	{2,  2,  "ti", "Transmitter interrupt"},
	{1,  1,  "re", "Receive enable"},
	{0,  0,  "te", "Transmit enable"},
};

static const struct info_reg_field info_reg_greth_ctrl_740_fields[] = {
	{31, 31, "ea", "EDCL available"},
	{30, 28, "bs", "EDCL buffer size"},
	{27, 27, "ga", "GBit MAC Available"},
	{26, 26, "ma", "MDIO interrupts available"},
	{25, 25, "mc", "Multicast available"},
	{24, 24, "id", "Internal debug mode"},
	{14, 14, "ed", "EDCL Disable"},
	{13, 13, "rd", "RAM debug enable"},
	{12, 12, "dd", "Disable duplex detection"},
	{11, 11, "me", "Multicast enable"},
	{10, 10, "pi", "PHY status change interrupt enable"},
	{9,  9,  "bm", "Burstmode"},
	{8,  8,  "gb", "Gigabit"},
	{7,  7,  "sp", "Speed"},
	{6,  6,  "rs", "Reset"},
	{5,  5,  "pm", "Promiscuous mode"},
	{4,  4,  "fd", "Full duplex"},
	{3,  3,  "ri", "Receiver interrupt"},
	{2,  2,  "ti", "Transmitter interrupt"},
	{1,  1,  "re", "Receive enable"},
	{0,  0,  "te", "Transmit enable"},
};

static const struct info_reg_field info_reg_greth_status_fields[] = {
	{8, 8, "ps", "PHY status changes"},
	{7, 7, "ia", "Invalid address"},
	{6, 6, "ts", "Too small"},
	{5, 5, "ta", "Transmitter AHB error"},
	{4, 4, "ra", "Receiver AHB error"},
	{3, 3, "ti", "Transmitter interrupt"},
	{2, 2, "ri", "Receiver interrupt"},
	{1, 1, "te", "Transmitter error"},
	{0, 0, "re", "Receiver error"},
};

static const struct info_reg_field info_reg_greth_mdio_fields[] = {
	{31, 16, "data",    "Data"},
	{15, 11, "phyaddr", "PHY address"},
	{10, 6,  "regaddr", "Register address"},
	{4,  4,  "nv",      "Not valid"},
	{3,  3,  "bu",      "Busy"},
	{2,  2,  "lf",      "Linkfail"},
	{1,  1,  "rd",      "Read"},
	{0,  0,  "wr",      "Write"},
};

static const struct info_reg_field info_reg_greth_txptr_fields[] = {
	{31, 10, "baseaddr", "Transmitter descriptor table address"},
	{9,  3,  "descpnt",  "Descriptor pointer"},
};

static const struct info_reg_field info_reg_greth_rxptr_fields[] = {
	{31, 10, "baseaddr", "Receiver descriptor table address"},
	{9,  3,  "descpnt",  "Descriptor pointer"},
};

static const struct info_reg_field info_reg_gpreg_740_fields[] = {
	{25, 25, "b10",    "Reset value of JTAG_TRST"},
	{24, 24, "b9",     "Reset value of DSU_EN"},
	{23, 23, "b8",     "Reset value of BREAK"},
	{22, 22, "b7",     "Reset value of PLL_BYPASS[2] (SpW)"},
	{21, 21, "b6",     "Reset value of PLL_BYPASS[1] (SDRAM)"},
	{20, 20, "b5",     "Reset value of PLL_BYPASS[0] (System)"},
	{19, 19, "b4",     "Reset value of PLL_IGNLOCK"},
	{18, 18, "b3",     "Reset value of PCIMODE_ENABLE"},
	{17, 17, "b2",     "Reset value of MEM_CLKSEL"},
	{16, 16, "b1",     "Reset value of MEM_IFWIDTH"},
	{15, 15, "gpio15", "PROM/IO Enable"},
	{14, 14, "gpio14", "PROM EDAC enable"},
	{13, 12, "gpio12", "SpW Rtr instance ID LSb"},
	{11, 11, "gpio11", "SpW Rtr clockgate setting"},
	{10, 10, "gpio10", "PROM width (0=8bit, 1=16bit"},
	{9,  9,  "gpio9",  "EDCL1 bus select (0=master, 1=debug)"},
	{8,  8,  "gpio8",  "EDCL0 bus select (0=master, 1=debug)"},
	{7,  6,  "gpio6",  "SpW Rtr Distributed Interrupt cfg"},
	{5,  4,  "gpio4",  "Top nibble bits for EDCL1"},
	{3,  2,  "gpio2",  "Top nibble bits for EDCL0"},
	{1,  0,  "gpio0",  "Bottom nibble bits for EDCL0/EDCL1"},
};

static const struct info_reg_field info_reg_gpregbank_lvdsmclk_fields[] = {
	{17, 17, "smem",   "Enable single-ended SDRAM clk output"},
	{16, 16, "dmem",   "Enable differential SDRAM clk output"},
	{7,  7,  "spwoe7", "Enable LVDS output drivers for SPW 7"},
	{6,  6,  "spwoe6", "Enable LVDS output drivers for SPW 6"},
	{5,  5,  "spwoe5", "Enable LVDS output drivers for SPW 5"},
	{4,  4,  "spwoe4", "Enable LVDS output drivers for SPW 4"},
	{3,  3,  "spwoe3", "Enable LVDS output drivers for SPW 3"},
	{2,  2,  "spwoe2", "Enable LVDS output drivers for SPW 2"},
	{1,  1,  "spwoe1", "Enable LVDS output drivers for SPW 1"},
	{0,  0,  "spwoe0", "Enable LVDS output drivers for SPW 0"},
};

static const struct info_reg_field info_reg_gpregbank_pllnewcfg_fields[] = {
	{28, 27, "swtag",     "Software tag"},
	{26, 18, "spwpllcfg", "New SPWPLL configuration"},
	{17, 9,  "mempllcfg", "New MEMPLL configuration"},
	{8,  0,  "syspllcfg", "New SYSPLL configuration"},
};

static const struct info_reg_field info_reg_gpregbank_pllcurcfg_fields[] = {
	{28, 27, "swtag",     "Software tag"},
	{26, 18, "spwpllcfg", "New SPWPLL configuration"},
	{17, 9,  "mempllcfg", "New MEMPLL configuration"},
	{8,  0,  "syspllcfg", "New SYSPLL configuration"},
};

static const struct info_reg_field info_reg_gpregbank_drvstr1_fields[] = {
	{19, 18, "s9", "Setting for output group 9"},
	{17, 16, "s8", "Setting for output group 8"},
	{15, 14, "s7", "Setting for output group 7"},
	{13, 12, "s6", "Setting for output group 6"},
	{11, 10, "s5", "Setting for output group 5"},
	{9,  8,  "s4", "Setting for output group 4"},
	{7,  6,  "s3", "Setting for output group 3"},
	{5,  4,  "s2", "Setting for output group 2"},
	{3,  2,  "s1", "Setting for output group 1"},
	{1,  0,  "s0", "Setting for output group 0"},
};

static const struct info_reg_field info_reg_gpregbank_drvstr2_fields[] = {
	{19, 18, "s19", "Setting for output group 19"},
	{17, 16, "s18", "Setting for output group 18"},
	{15, 14, "s17", "Setting for output group 17"},
	{13, 12, "s16", "Setting for output group 16"},
	{11, 10, "s15", "Setting for output group 15"},
	{9,  8,  "s14", "Setting for output group 14"},
	{7,  6,  "s13", "Setting for output group 13"},
	{5,  4,  "s12", "Setting for output group 12"},
	{3,  2,  "s11", "Setting for output group 11"},
	{1,  0,  "s10", "Setting for output group 10"},
};

static const struct info_reg_field info_reg_gpregbank_lockdown_fields[] = {
	{23, 16, "permanent", "Permanent lock bit mask"},
	{7,  0,  "revocable", "Revocable lock bit mask"},
};

static const struct info_reg_field info_reg_spwtdp_conf0_fields[] = {
	{24, 24, "je",      "Jitter correction enable"},
	{21, 21, "st",      "Sync. using SpW TC enable"},
	{20, 20, "ep",      "External ET increment polarity"},
	{19, 19, "et",      "External ET increment enable"},
	{18, 18, "sp",      "Set ET external polarity"},
	{17, 17, "se",      "Set ET external enable"},
	{16, 16, "le",      "Latency enable"},
	{15, 15, "ae",      "AMBA interrupt enable"},
	{12, 8,  "mapping", "Mapping of SpW TC vs CCSDS TC"},
	{7,  7,  "td",      "Enable TDP"},
	{6,  6,  "mu",      "Multiport enable"},
	{5,  4,  "sel",     "Select for SpW TC and dist. interrupt"},
	{3,  3,  "me",      "Mitigation enable"},
	{2,  2,  "re",      "Receiver enable"},
	{1,  1,  "te",      "Transmit enable"},
	{0,  0,  "rs",      "Reset core"},
};

static const struct info_reg_field info_reg_spwtdp_conf1_fields[] = {
	{29, 0, "fsinc", "Freq. synthesizer increment"},
};

static const struct info_reg_field info_reg_spwtdp_conf2_fields[] = {
	{31, 8, "cv",    "Compensation value"},
	{7,  0, "etinc", "Elapsed time increment"},
};

static const struct info_reg_field info_reg_spwtdp_conf3_fields[] = {
	{31, 28, "outport", "Enable outports"},
	{27, 24, "inport",  "Enable inports"},
	{21, 16, "stm",     "Spw TC mask"},
	{13, 13, "di64r",   "MSb received distributed interrupt"},
	{12, 12, "di64t",   "MSb transmitted distributed interrupt"},
	{11, 11, "di64",    "Enable distributed interrupts 64"},
	{10, 10, "di",      "Distributed interrupt method"},
	{9,  5,  "inrx",    "Interrupt received"},
	{4,  0,  "intx",    "Interrupt transmitted"},
};

static const struct info_reg_field info_reg_spwtdp_stat0_fields[] = {
	{31, 31, "ma",     "Mitigation unit available"},
	{30, 29, "rp",     "Received port"},
	{27, 27, "eds3",   "External Datation 3 Status"},
	{26, 26, "eds2",   "External Datation 2 Status"},
	{25, 25, "eds1",   "External Datation 1 Status"},
	{24, 24, "eds0",   "External Datation 0 Status"},
	{22, 16, "fw",     "Fine width"},
	{13, 8,  "cw",     "Coarse width"},
	{3,  3,  "arm",    "Armed"},
	{2,  2,  "lc",     "Latency corrected"},
	{1,  1,  "tcq",    "Time message is qualified"},
	{0,  0,  "insync", "In sync at Time-Code level"},
};

static const struct info_reg_field info_reg_spwtdp_stat1_fields[] = {
	{29, 0, "iv", "Increment variation"},
};

static const struct info_reg_field info_reg_spwtdp_ctrl_fields[] = {
	{31, 31, "nc",    "New command"},
	{30, 30, "is",    "Init or sync"},
	{23, 16, "spwtc", "SpaceWire Time-Code"},
	{15, 0,  "cpf",   "Command preamble field"},
};

static const struct info_reg_field info_reg_spwtdp_ie_fields[] = {
	{19, 19, "nctce", "Non consecutive SpW TC received"},
	{18, 18, "pe7",   "Pulse 7"},
	{17, 17, "pe6",   "Pulse 6"},
	{16, 16, "pe5",   "Pulse 5"},
	{15, 15, "pe4",   "Pulse 4"},
	{14, 14, "pe3",   "Pulse 3"},
	{13, 13, "pe2",   "Pulse 2"},
	{12, 12, "pe1",   "Pulse 1"},
	{10, 10, "sete",  "ET external"},
	{9,  9,  "edie3", "External datation 3"},
	{8,  8,  "edie2", "External datation 2"},
	{7,  7,  "edie1", "External datation 1"},
	{6,  6,  "edie0", "External datation 0"},
	{5,  5,  "dite",  "Distributed interrupt transmitted"},
	{4,  4,  "dire",  "Distributed interrupt received"},
	{3,  3,  "tte",   "SpW TC transmitted"},
	{2,  2,  "tme",   "Time Message transmit"},
	{1,  1,  "tre",   "SpW TC received"},
	{0,  0,  "se",    "Sync"},
};

static const struct info_reg_field info_reg_spwtdp_is_fields[] = {
	{19, 19, "nctc", "Non consecutive SpW TC received"},
	{18, 18, "p7",   "Pulse 7"},
	{17, 17, "p6",   "Pulse 6"},
	{16, 16, "p5",   "Pulse 5"},
	{15, 15, "p4",   "Pulse 4"},
	{14, 14, "p3",   "Pulse 3"},
	{13, 13, "p2",   "Pulse 2"},
	{12, 12, "p1",   "Pulse 1"},
	{10, 10, "set",  "ET external"},
	{9,  9,  "edi3", "External datation 3"},
	{8,  8,  "edi2", "External datation 2"},
	{7,  7,  "edi1", "External datation 1"},
	{6,  6,  "edi0", "External datation 0"},
	{5,  5,  "dit",  "Distributed interrupt transmitted"},
	{4,  4,  "dir",  "Distributed interrupt received"},
	{3,  3,  "tt",   "SpW TC transmitted"},
	{2,  2,  "tm",   "Time message transmit"},
	{1,  1,  "tr",   "SpW TC received"},
	{0,  0,  "s",    "Sync"},
};

static const struct info_reg_field info_reg_spwtdp_dc_fields[] = {
	{14, 0, "dc", "delay count"},
};

static const struct info_reg_field info_reg_spwtdp_ds_fields[] = {
	{31, 31, "en", "Enable"},
	{23, 0,  "cd", "Delay"},
};

static const struct info_reg_field info_reg_spwtdp_pf_fields[] = {
	{15, 0, "pf", "Preamble field"},
};

static const struct info_reg_field info_reg_spwtdp_ttpf_fields[] = {
	{31, 24, "tstc", "Time stamp time code"},
	{15, 0,  "ttpf", "Time stamp Preamble Field"},
};

static const struct info_reg_field info_reg_spwtdp_cet0_fields[] = {
	{31, 24, "cet", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_cet1_fields[] = {
	{31, 24, "cet", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_cet2_fields[] = {
	{31, 24, "cet", "Bits 96:64"},
};

static const struct info_reg_field info_reg_spwtdp_cet3_fields[] = {
	{31, 24, "cet", "Bits 128:96"},
};

static const struct info_reg_field info_reg_spwtdp_cet4_fields[] = {
	{30, 24, "cet", "Bits 135:128"},
};

static const struct info_reg_field info_reg_spwtdp_det0_fields[] = {
	{31, 24, "det", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_det1_fields[] = {
	{31, 24, "det", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_tr0_fields[] = {
	{31, 24, "tr", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_tr1_fields[] = {
	{31, 24, "tr", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_tt0_fields[] = {
	{31, 24, "tt", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_tt1_fields[] = {
	{31, 24, "tt", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_le0_fields[] = {
	{31, 24, "le", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_le1_fields[] = {
	{31, 24, "le", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_ed0et0_fields[] = {
	{31, 24, "ed0et", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_ed0et1_fields[] = {
	{31, 24, "ed0et", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_ed1et0_fields[] = {
	{31, 24, "ed1et", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_ed1et1_fields[] = {
	{31, 24, "ed1et", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_ed2et0_fields[] = {
	{31, 24, "ed2et", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_ed2et1_fields[] = {
	{31, 24, "ed2et", "Bits 64:32"},
};

static const struct info_reg_field info_reg_spwtdp_ed3et0_fields[] = {
	{31, 24, "ed3et", "Bits 32:0"},
};

static const struct info_reg_field info_reg_spwtdp_ed3et1_fields[] = {
	{31, 24, "ed3et", "Bits 64:32"},
};

static const struct info_reg_row info_reg_spw_ch[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "dma%uctrl", "DMA Channel %u control/status", NULL, 0,
	 info_reg_spw_ch_ctrl_fields, NROWS(info_reg_spw_ch_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "dma%urxmax",
	 "DMA Channel %u rx maximum length", NULL, 0,
	 info_reg_spw_ch_rxmax_fields, NROWS(info_reg_spw_ch_rxmax_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "dma%utd",
	 "DMA Channel %u tx desc. table address", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "dma%urd",
	 "DMA Channel %u rx desc. table address", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "dma%uaddr",
	 "DMA Channel %u address register", NULL, 0,
	 info_reg_spw_ch_addr_fields, NROWS(info_reg_spw_ch_addr_fields)}
};

static const struct info_reg_row info_reg_spw_ch_dma[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "dma%uctrl", "DMA Channel %u control/status", NULL, 0,
	 info_reg_spw_ch_dma_ctrl_fields, NROWS(info_reg_spw_ch_dma_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "dma%urxmax",
	 "DMA Channel %u rx maximum length", NULL, 0,
	 info_reg_spw_ch_rxmax_fields, NROWS(info_reg_spw_ch_rxmax_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "dma%utd",
	 "DMA Channel %u tx desc. table address", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "dma%urd",
	 "DMA Channel %u rx desc. table address", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "dma%uaddr",
	 "DMA Channel %u address register", NULL, 0,
	 info_reg_spw_ch_addr_fields, NROWS(info_reg_spw_ch_addr_fields)}
};

static const struct info_reg_row info_reg_spw2[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Control register",
	 NULL, 0, info_reg_spw_ctrl_fields, NROWS(info_reg_spw_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status",
	 "Status/Interrupt-source", NULL, 0, info_reg_spw_status_fields,
	 NROWS(info_reg_spw_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "defaddr", "Default address",
	 NULL, 0, info_reg_spw_defaddr_fields, NROWS(info_reg_spw_defaddr_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "clkdiv", "Clock divisor",
	 NULL, 0, info_reg_spw_clkdiv_fields, NROWS(info_reg_spw_clkdiv_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "dkey", "Destination key",
	 NULL, 0, info_reg_spw_dkey_fields, NROWS(info_reg_spw_dkey_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "time", "Time", NULL, 0,
	 info_reg_spw_time_fields, NROWS(info_reg_spw_time_fields)},
	{0x20, 0x20, INFO_REG_CNT_DMA, 0, false, NULL, NULL,
	 info_reg_spw_ch, NROWS(info_reg_spw_ch)}
};

static const struct info_reg_row info_reg_spw_dma[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Control register", NULL, 0,
	 info_reg_spw_dma_ctrl_fields, NROWS(info_reg_spw_dma_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status",
	 "Status/Interrupt-source", NULL, 0, info_reg_spw_dma_status_fields,
	 NROWS(info_reg_spw_dma_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "defaddr", "Default address",
	 NULL, 0, info_reg_spw_defaddr_fields, NROWS(info_reg_spw_defaddr_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "dkey", "Destination key",
	 NULL, 0, info_reg_spw_dkey_fields, NROWS(info_reg_spw_dkey_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "time", "Time", NULL, 0,
	 info_reg_spw_dma_time_fields, NROWS(info_reg_spw_dma_time_fields)},
	{0x20, 0x20, INFO_REG_CNT_DMA, 0, false, NULL, NULL,
	 info_reg_spw_ch_dma, NROWS(info_reg_spw_ch_dma)},
	{0xa0, 0, INFO_REG_CNT_ONE, 0, false, "intctrl", "Interrupt distribution control", NULL, 0,
	 info_reg_spw_intctrl_fields, NROWS(info_reg_spw_intctrl_fields)},
	{0xa4, 0, INFO_REG_CNT_ONE, 0, false, "intrx", "Interrupt receive", NULL, 0},
	{0xa8, 0, INFO_REG_CNT_ONE, 0, false, "intrxext",
	 "Interrupt ack / receive extended", NULL, 0},
	{0xac, 0, INFO_REG_CNT_ONE, 0, false, "intto", "Interrupt timeout", NULL, 0},
	{0xb0, 0, INFO_REG_CNT_ONE, 0, false, "inttoext", "Interrupt timeout extended", NULL, 0},
	{0xb4, 0, INFO_REG_CNT_ONE, 0, false, "tickmask", "Interrupt tick-out mask", NULL, 0},
	{0xb8, 0, INFO_REG_CNT_ONE, 0, false, "tickmaskext",
	 "Interrupt tick-out mask extended", NULL, 0}
};

static const struct info_reg_field info_reg_mcfg1_fields[] = {
	{30, 30, "pbrdy",      "PROM area bus ready enable"},
	{29, 29, "abrdy",      "Asynchronous bus ready enable"},
	{28, 27, "iobusw",     "I/O bus width"},
	{26, 26, "ibrdy",      "I/O bus ready enable"},
	{25, 25, "bexcn",      "Bus error enable"},
	{23, 20, "iows",       "I/O wait states"},
	{19, 19, "ioen",       "I/O enable"},
	{17, 14, "prombanksz", "PROM bank size"},
	{11, 11, "pwen",       "PROM write enable"},
	{9,  8,  "promwidth",  "PROM width"},
	{7,  4,  "promwws",    "PROM write wait states"},
	{3,  0,  "promrws",    "PROM read wait states"}
};

static const struct info_reg_field info_reg_mcfg2_fields[] = {
	{31, 31, "sdramrf",     "SDRAM refresh enable"},
	{30, 30, "sdramtrp",    "SDRAM TRP parameter"},
	{29, 27, "sdramtrfc",   "SDRAM TRFC parameter"},
	{26, 26, "sdramtcas",   "SDRAM TCAS parameter"},
	{25, 23, "sdrambanksz", "SDRAM bank size"},
	{22, 21, "sdramcolsz",  "SDRAM column size"},
	{20, 19, "sdramcmd",    "SDRAM command"},
	{18, 18, "d64",         "SDRAM 64-bit data bus"},
	{17, 17, "sdpb",        "SDRAM page burst"},
	{14, 14, "se",          "SDRAM enable"},
	{13, 13, "si",          "SRAM disable"},
	{12, 9,  "rambanksz",   "RAM bank size"},
	{7,  7,  "rbrdy",       "RAM bus ready enable"},
	{6,  6,  "rmw",         "Read-modify-write enable"},
	{5,  4,  "ramwidth",    "RAM width"},
	{3,  2,  "ramwws",      "RAM write wait states"},
	{1,  0,  "ramrws",      "RAM read wait states"}
};

static const struct info_reg_field info_reg_mcfg3_fields[] = {
	{28, 28, "rse",         "Reed-Solomon EDAC enable"},
	{27, 27, "me",          "Memory EDAC available"},
	{26, 12, "sdramreload", "SDRAM refresh counter reload value"},
	{11, 11, "wb",          "EDAC diagnostic write bypass enable"},
	{10, 10, "rb",          "EDAC diagnostic read bypass enable"},
	{9,  9,  "re",          "RAM EDAC enable"},
	{8,  8,  "pe",          "PROM EDAC enable"},
	{7,  0,  "tcb",         "Test checkbits"}
};

static const struct info_reg_field info_reg_dsu_bss_fields[] = {
	{31, 16, "ss", "Single-step"},
	{15, 0,  "bn", "Break now"}
};

static const struct info_reg_field info_reg_dsu_timetag_fields[] = {
	{31, 0, "ttag", "Time tag value"}
};

static const struct info_reg_field info_reg_dsu_dmm_fields[] = {
	{31, 16, "dm", "Debug mode mask"},
	{15, 0,  "ed", "Enter debug mode"}
};

static const struct info_reg_field info_reg_cpu_ccr_fields[] = {
	{29, 29, "rft", "Register file test select"},
	{28, 28, "ps",  "Parity Select"},
	{27, 24, "tb",  "Test Bits"},
	{23, 23, "ds",  "Data cache snoop enable"},
	{22, 22, "fd",  "Flush data cache"},
	{21, 21, "fi",  "Flush Instruction cache"},
	{20, 19, "ft",  "FT scheme"},
	{17, 17, "st",  "Separate snoop tags"},
	{16, 16, "ib",  "Instruction burst fetch"},
	{15, 15, "ip",  "Instruction cache flush pending"},
	{14, 14, "dp",  "Data cache flush pending"},
	{13, 12, "ite", "Instruction Tag Errors"},
	{11, 10, "ide", "Instruction Data Errors"},
	{9,  8,  "dte", "Data Tag Errors"},
	{7,  6,  "dde", "Data Data Errors"},
	{5,  5,  "df",  "Data Cache Freeze on Interrupt"},
	{4,  4,  "if",  "Inst. Cache Freeze on Interrupt"},
	{3,  2,  "dcs", "Data Cache state"},
	{1,  0,  "ics", "Instruction Cache state"},
};

static const struct info_reg_field info_reg_cpu_cache_cfg_fields[] = {
	{31, 31, "cl",      "Cache locking"},
	{30, 28, "repl",    "Cache replacement policy"},
	{27, 27, "sn",      "Cache snooping"},
	{26, 24, "ways",    "Cache associativity"},
	{23, 20, "wsize",   "Way size"},
	{19, 19, "lr",      "Local ram"},
	{18, 16, "lsize",   "Line size"},
	{15, 12, "lrsize",  "Local ram size"},
	{11, 4,  "lrstart", "Local ram start address"},
	{3,  3,  "m",       "MMU present"},
	{2,  2,  "so",      "Supervisor only access"},
};

static const struct info_reg_field info_reg_dsu_ctrl_fields[] = {
	{11, 11, "pw", "Power down"},
	{10, 10, "hl", "Processor halt"},
	{9,  9,  "pe", "Processor error mode"},
	{8,  8,  "eb", "External break"},
	{7,  7,  "ee", "External enable"},
	{6,  6,  "dm", "Debug mode"},
	{5,  5,  "bz", "Break on error traps"},
	{4,  4,  "bx", "Break on trap"},
	{3,  3,  "bs", "Break on S/W breakpoint"},
	{2,  2,  "bw", "Break on IU watchpoint"},
	{1,  1,  "be", "Break on error"},
	{0,  0,  "te", "Trace enable"}
};

static const struct info_reg_field info_reg_dsu_psr_fields[] = {
	{31, 28, "impl", "Implementation"},
	{27, 24, "ver",  "Version"},
	{23, 20, "icc",  "Integer condition codes"},
	{15, 15, "aw",   "Alternative window select"},
	{14, 14, "paw",  "Prev. alternative window select"},
	{13, 13, "ec",   "Enable coprocessor"},
	{12, 12, "ef",   "Enable FPU"},
	{11, 8,  "pil",  "Processor interrupt level"},
	{7,  7,  "s",    "Supervisor mode"},
	{6,  6,  "ps",   "Previous supervisor"},
	{5,  5,  "et",   "Enable traps"},
	{4,  0,  "cwp",  "Current window pointer"}
};

static const struct info_reg_field info_reg_dsu_fsr_fields[] = {
	{31, 30, "rd",   "Rounding direction"},
	{27, 23, "tem",  "Trap enable mask"},
	{22, 22, "ns",   "Nonstandard FP"},
	{21, 20, "res",  "Reserved"},
	{19, 17, "ver",  "Version"},
	{16, 14, "ftt",  "Floating-point trap type"},
	{13, 13, "qne",  "Deferred-trap queue not empty"},
	{11, 10, "fcc",  "Condition codes"},
	{9,  5,  "aexc", "Accrued exceptions"},
	{4,  0,  "cexc", "Current exceptions"}
};

static const struct info_reg_field info_reg_dsu_asr17_712_fields[] = {
	{31, 28, "index", "Processor index"},
	{27, 27, "dbp",   "Disable branch prediction"},
	{26, 26, "tag",   "Tagged arithmetic available"},
	{25, 25, "dbpm",  "Disable predicted instruction fetch"},
	{24, 23, "rexv",  "LEON-REX support available"},
	{22, 22, "rexd",  "LEON-REX support disabled"},
	{21, 21, "rexii", "LEON-REX instructions illegal"},
	{17, 17, "cs",    "Clock switching enabled"},
	{16, 15, "cf",    "CPU clock frequency"},
	{14, 14, "dwt",   "Disable write error trap"},
	{13, 13, "svt",   "Single-vector trapping enable"},
	{12, 12, "ld",    "Load delay"},
	{11, 10, "fpu",   "FPU option"},
	{9,  9,  "m",     "MAC instruction available"},
	{8,  8,  "v8",    "MUL/DIV instructions available"},
	{7,  5,  "nwp",   "Implemented watchpoints"},
	{4,  0,  "nwin",  "Implemented register windows - 1"}
};

static const struct info_reg_field info_reg_dsu_asr17_740_fields[] = {
	{31, 28, "index", "Processor index"},
	{27, 27, "dbp",   "Disable branch prediction"},
	{25, 25, "dbpm",  "Disable predicted instruction fetch"},
	{24, 23, "rexv",  "LEON-REX support available"},
	{22, 22, "rexd",  "LEON-REX support disabled"},
	{21, 21, "rexii", "LEON-REX instructions illegal"},
	{17, 17, "cs",    "Clock switching enabled"},
	{16, 15, "cf",    "CPU clock frequency"},
	{14, 14, "dwt",   "Disable write error trap"},
	{13, 13, "svt",   "Single-vector trapping enable"},
	{12, 12, "ld",    "Load delay"},
	{11, 10, "fpu",   "FPU option"},
	{9,  9,  "m",     "MAC instruction available"},
	{8,  8,  "v8",    "MUL/DIV instructions available"},
	{7,  5,  "nwp",   "Implemented watchpoints"},
	{4,  0,  "nwin",  "Implemented register windows - 1"}
};

static const struct info_reg_field info_reg_dsu_asr20_fields[] = {
	{25, 21, "stwin",  "Starting window"},
	{20, 16, "cwpmax", "Max value of CWP"},
	{7,  5,  "wcwp",   "Write CWP"},
	{4,  0,  "awp",    "Alternative Window Pointer"}
};

static const struct info_reg_field info_reg_dsu_trap_fields[] = {
	{12, 12, "em", "Error mode"},
	{11, 4,  "tt", "Trap type"}
};

static const struct info_reg_field info_reg_ahbram_cfg_fields[] = {
	{27, 24, "edacen",  "EDAC scheme"},
	{23, 21, "msbsize", "MSB Log2 of the current memory size"},
	{20, 13, "sec",     "Single error counter"},
	{12, 10, "memsize", "LSB Log2 of the current memory size"},
	{9,  9,  "wb",      "Write Bypass"},
	{8,  8,  "rb",      "Read Bypass"},
	{7,  7,  "en",      "EDAC Enable"},
	{6,  0,  "tcb",     "Test Check Bits"}
};

static const struct info_reg_field info_reg_uart_status_fields[] = {
	{31, 26, "rcnt", "Rx FIFO count"},
	{25, 20, "tcnt", "Tx FIFO count"},
	{10, 10, "rf",   "Rx FIFO full"},
	{9,  9,  "tf",   "Tx FIFO full"},
	{8,  8,  "rh",   "Rx FIFO half-full"},
	{7,  7,  "th",   "Tx FIFO half-full"},
	{6,  6,  "fe",   "Framing error"},
	{5,  5,  "pe",   "Parity error"},
	{4,  4,  "ov",   "Overrun"},
	{3,  3,  "br",   "Break received"},
	{2,  2,  "te",   "Tx FIFO empty"},
	{1,  1,  "ts",   "Tx shift register empty"},
	{0,  0,  "dr",   "Data ready"}
};

static const struct info_reg_field info_reg_uart_ctrl_712_fields[] = {
	{31, 31, "fa", "FIFOs available"},
	{11, 11, "db", "FIFO debug mode enable"},
	{10, 10, "rf", "Rx FIFO interrupt enable"},
	{9,  9,  "tf", "Tx FIFO interrupt enable"},
	{8,  8,  "ec", "External Clock"},
	{7,  7,  "lb", "Loop back"},
	{6,  6,  "fl", "Flow control"},
	{5,  5,  "pe", "Parity enable"},
	{4,  4,  "ps", "Parity select"},
	{3,  3,  "ti", "Tx interrupt enable"},
	{2,  2,  "ri", "Rx interrupt enable"},
	{1,  1,  "te", "Tx enable"},
	{0,  0,  "re", "Rx enable"}
};

static const struct info_reg_field info_reg_uart_ctrl_740_fields[] = {
	{31, 31, "fa", "FIFOs available"},
	{14, 14, "si", "Tx shift register interrupt enable"},
	{13, 13, "di", "Delayed interrupt enable"},
	{12, 12, "bi", "Break interrupt enable"},
	{11, 11, "db", "FIFO debug mode enable"},
	{10, 10, "rf", "Rx FIFO interrupt enable"},
	{9,  9,  "tf", "Tx FIFO interrupt enable"},
	{8,  8,  "ec", "External Clock"},
	{7,  7,  "lb", "Loop back"},
	{6,  6,  "fl", "Flow control"},
	{5,  5,  "pe", "Parity enable"},
	{4,  4,  "ps", "Parity select"},
	{3,  3,  "ti", "Tx interrupt enable"},
	{2,  2,  "ri", "Rx interrupt enable"},
	{1,  1,  "te", "Tx enable"},
	{0,  0,  "re", "Rx enable"}
};

static const struct info_reg_field info_reg_irqmp_ack_fields[] = {
	{4, 0, "eid", "Extended interrupt ID"}
};

static const struct info_reg_field info_reg_gptimer_cfg_v0_fields[] = {
	{9, 9, "df",     "Disable timer freeze"},
	{8, 8, "si",     "Separate interrupts"},
	{7, 3, "irq",    "APB Interrupt"},
	{2, 0, "timers", "Number of implemented timers"}
};

static const struct info_reg_field info_reg_gptimer_cfg_v1_fields[] = {
	{13, 13, "ev",     "External Events"},
	{12, 12, "es",     "Enable set"},
	{11, 11, "el",     "Enable latching"},
	{9,  9,  "df",     "Disable timer freeze"},
	{8,  8,  "si",     "Separate interrupts"},
	{7,  3,  "irq",    "APB Interrupt"},
	{2,  0,  "timers", "Number of implemented timers"}
};

static const struct info_reg_field info_reg_grtimer_cfg_fields[] = {
	{11, 11, "el",     "Enable latching"},
	{9,  9,  "df",     "Disable timer freeze"},
	{8,  8,  "si",     "Separate interrupts"},
	{7,  3,  "irq",    "APB Interrupt"},
	{2,  0,  "timers", "Number of implemented timers"}
};

static const struct info_reg_field info_reg_timer_ctrl_fields[] = {
	{6, 6, "dh", "Debug Halt"},
	{5, 5, "ch", "Chain"},
	{4, 4, "ip", "Interrupt Pending"},
	{3, 3, "ie", "Interrupt Enable"},
	{2, 2, "ld", "Load"},
	{1, 1, "rs", "Restart"},
	{0, 0, "en", "Enable"}
};

static const struct info_reg_field info_reg_spi_cap_fields[] = {
	{31, 24, "sssz",    "Slave select register size"},
	{23, 20, "maxwlen", "Maximum word length"},
	{19, 19, "twlen",   "Three-wire mode enable"},
	{18, 18, "amode",   "Auto mode"},
	{17, 17, "asela",   "Automatic slave select available"},
	{16, 16, "ssen",    "Slave select enable"},
	{15, 8,  "fdepth",  "FIFO depth"},
	{7,  7,  "sr",      "SYNCRAM"},
	{6,  5,  "ft",      "Fault-tolerance"},
	{4,  0,  "rev",     "Core revision"}
};

static const struct info_reg_field info_reg_spi_mode_fields[] = {
	{31, 31, "amen",    "Auto mode enable"},
	{30, 30, "loop",    "Loop mode"},
	{29, 29, "cpol",    "Clock polarity"},
	{28, 28, "cpha",    "Clock phase"},
	{27, 27, "div16",   "Divide by 16"},
	{26, 26, "rev",     "Reverse data"},
	{25, 25, "ms",      "Master/Slave"},
	{24, 24, "en",      "Enable core"},
	{23, 20, "len",     "Word length"},
	{19, 16, "pm",      "Prescale modulus"},
	{15, 15, "twen",    "Three-wire mode"},
	{14, 14, "asel",    "Automatic slave select"},
	{13, 13, "fact",    "PM factor"},
	{12, 12, "od",      "Open drain mode"},
	{11, 7,  "cg",      "Clock gap"},
	{6,  5,  "aseldel", "Automatic Slave Select Delay"},
	{4,  4,  "tac",     "Toggle aslv sel. during clock gap"},
	{3,  3,  "tto",     "Three-wire transfer order"},
	{2,  2,  "igsel",   "Ignore SPISEL input"},
	{1,  1,  "cite",    "Require clock idle for transfer end"}
};

static const struct info_reg_field info_reg_spi_event_fields[] = {
	{31, 31, "tip", "Transfer in progress"},
	{15, 15, "at",  "Automated transfers"},
	{14, 14, "lt",  "Last character"},
	{12, 12, "ov",  "Overrun"},
	{11, 11, "un",  "Underrun"},
	{10, 10, "mme", "Multiple-master error"},
	{9,  9,  "ne",  "Not empty"},
	{8,  8,  "nf",  "Not full"}
};

static const struct info_reg_field info_reg_spi_mask_fields[] = {
	{31, 31, "tipe", "Transfer in progress enable"},
	{15, 15, "at",   "Automated transfers enable"},
	{14, 14, "lte",  "Last character enable"},
	{12, 12, "ove",  "Overrun enable"},
	{11, 11, "une",  "Underrun enable"},
	{10, 10, "mmee", "Multiple-master error enable"},
	{9,  9,  "nee",  "Not empty enable"},
	{8,  8,  "nfe",  "Not full enable"}
};

static const struct info_reg_field info_reg_spi_cmd_fields[] = {
	{22, 22, "lst", "Last"}
};

static const struct info_reg_field info_reg_grcg_740_fields[] = {
	{10, 10, "mctrl",   "PROM/IO"},
	{9,  9,  "spi",     "SPI Controller"},
	{8,  8,  "uart1",   "UART 1"},
	{7,  7,  "uart0",   "UART 0"},
	{6,  6,  "l4stat",  "LEON4 Statistics"},
	{5,  5,  "grcan",   "CAN core 0 & 1"},
	{4,  4,  "gr1553b", "MIL-STD-1553B"},
	{3,  3,  "pci",     "PCI (GRPCI, PCIDMA)"},
	{2,  2,  "spwrtr",  "SpaceWire router"},
	{1,  1,  "greth1",  "Ethernet MAC 1"},
	{0,  0,  "greth0",  "Ethernet MAC 0"}
};

static const struct info_reg_field info_reg_ahbstat_status_fields[] = {
	{9, 9, "ce", "Correctable error"},
	{8, 8, "ne", "New error"},
	{7, 7, "hw", "HWRITE on error"},
	{6, 3, "hm", "HMASTER on error"},
	{2, 0, "hs", "HSIZE on error"}
};

static const struct info_reg_field info_reg_ahbstat_v1_status_fields[] = {
	{13, 13, "me", "Multiple Error detection"},
	{12, 12, "fw", "Filter Write"},
	{11, 11, "cf", "Correctable Error Filter"},
	{10, 10, "af", "AMBA ERROR Filter"},
	{9,  9,  "ce", "Correctable error"},
	{8,  8,  "ne", "New error"},
	{7,  7,  "hw", "HWRITE on error"},
	{6,  3,  "hm", "HMASTER on error"},
	{2,  0,  "hs", "HSIZE on error"}
};

static const struct info_reg_row info_reg_iommu[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "cap0", "GRIOMMU Capability register 0", NULL, 0,
	 info_reg_iommu_cap0_fields, NROWS(info_reg_iommu_cap0_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "cap1", "GRIOMMU Capability register 1", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cap2", "GRIOMMU Capability register 2", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "GRIOMMU Control register", NULL, 0,
	 info_reg_iommu_ctrl_fields, NROWS(info_reg_iommu_ctrl_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "flush", "GRIOMMU TLB/cache flush register", NULL, 0,
	 info_reg_iommu_flush_fields, NROWS(info_reg_iommu_flush_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "status", "GRIOMMU Status register", NULL, 0,
	 info_reg_iommu_status_fields, NROWS(info_reg_iommu_status_fields)},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "imask", "GRIOMMU Interrupt mask register", NULL, 0,
	 info_reg_iommu_imask_fields, NROWS(info_reg_iommu_imask_fields)},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "fail",
	 "GRIOMMU AHB failing access register", NULL, 0, info_reg_iommu_fail_fields,
	 NROWS(info_reg_iommu_fail_fields)},
	{0x40, 4, INFO_REG_CNT_IOMSTS, 0, true, "mcfg%v",
	 "GRIOMMU Master config register %v", NULL, 0},
	{0x80, 4, INFO_REG_CNT_IOGRPS, 0, true, "gctrl%v",
	 "GRIOMMU Group control register %v", NULL, 0},
	{0xc0, 0, INFO_REG_CNT_ONE, 0, false, "diaga", "GRIOMMU Diagnostic cache access", NULL, 0,
	 info_reg_iommu_diaga_fields, NROWS(info_reg_iommu_diaga_fields)},
	{0xc4, 4, INFO_REG_CNT_8, 0, true, "diagd%v",
	 "GRIOMMU Diagnostic cache access data %v", NULL, 0},
	{0xe4, 0, INFO_REG_CNT_ONE, 0, true, "diagt",
	 "GRIOMMU Diagnostic cache access tag", NULL, 0},
	{0x100, 4, INFO_REG_CNT_4, 0, true, "asmp%v", "GRIOMMU ASMP access control %v", NULL, 0}
};

static const struct info_reg_row info_reg_l2c[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "L2C Control", NULL, 0,
	 info_reg_l2c_ctrl_fields, NROWS(info_reg_l2c_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status", "L2C Status", NULL, 0,
	 info_reg_l2c_status_fields, NROWS(info_reg_l2c_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, true, "flushmem", "L2C Flush (memory) register", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, true, "flushsi", "L2C Flush (set, index) register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, true, "access", "L2C Access counter register", NULL, 0},
	{0x14, 0, INFO_REG_CNT_ONE, 0, true, "hit", "L2C Hit counter register", NULL, 0},
	{0x18, 0, INFO_REG_CNT_ONE, 0, true, "fsbcnt", "L2C FSB cycle counter register", NULL, 0},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, true, "fsbusage", "L2C FSB usage counter register", NULL, 0},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "error", "L2C Error status/control", NULL, 0,
	 info_reg_l2c_error_fields, NROWS(info_reg_l2c_error_fields)},
	{0x24, 0, INFO_REG_CNT_ONE, 0, true, "eaddr", "L2C Error address register", NULL, 0},
	{0x28, 0, INFO_REG_CNT_ONE, 0, true, "tcb", "L2C Tag-check-bit register", NULL, 0},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, true, "dcb", "L2C Data-check-bit register", NULL, 0},
	{0x30, 0, INFO_REG_CNT_ONE, 0, true, "scrubctrl",
	 "L2C Scrub control/status register", NULL, 0},
	{0x34, 0, INFO_REG_CNT_ONE, 0, true, "scrubdel", "L2C Scrub delay register", NULL, 0},
	{0x38, 0, INFO_REG_CNT_ONE, 0, true, "einj", "L2C Error injection register", NULL, 0},
	{0x3c, 0, INFO_REG_CNT_ONE, 0, true, "acc", "L2C Access control", NULL, 0},
	{0x40, 0, INFO_REG_CNT_ONE, 0, true, "pstart0", "L2C Priming start 0", NULL, 0},
	{0x44, 0, INFO_REG_CNT_ONE, 0, true, "pstop0", "L2C Priming stop 0", NULL, 0},
	{0x48, 0, INFO_REG_CNT_ONE, 0, true, "pstart1", "L2C Priming start 1", NULL, 0},
	{0x4c, 0, INFO_REG_CNT_ONE, 0, true, "pstop1", "L2C Priming stop 1", NULL, 0},
	{0x50, 0, INFO_REG_CNT_ONE, 0, true, "einjcfg",
	 "L2C Error injection configuration", NULL, 0},
	{0x80, 4, INFO_REG_CNT_L2MTRR, 0, true, "mtrr%v",
	 "L2C Memory type range register %v", NULL, 0}
};

static const struct info_reg_row info_reg_memscrub[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ahbstat", "AHB Status register", NULL, 0,
	 info_reg_memscrub_ahbstat_fields, NROWS(info_reg_memscrub_ahbstat_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "ahbaddr", "AHB Failing address register", NULL, 0,
	 info_reg_memscrub_ahbaddr_fields, NROWS(info_reg_memscrub_ahbaddr_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "ahberrconf",
	 "AHB Error configuration register", NULL, 0, info_reg_memscrub_ahberrconf_fields,
	 NROWS(info_reg_memscrub_ahberrconf_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "scrubstat", "Scrubber status register", NULL, 0,
	 info_reg_memscrub_scrubstat_fields, NROWS(info_reg_memscrub_scrubstat_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "scrubconf",
	 "Scrubber configuration register", NULL, 0, info_reg_memscrub_scrubconf_fields,
	 NROWS(info_reg_memscrub_scrubconf_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "scrublowaddr",
	 "Scrubber 1st low address register", NULL, 0},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "scrubhighaddr",
	 "Scrubber 1st high address register", NULL, 0},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "scrubpos", "Scrubber position register", NULL, 0},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "scruberrthr",
	 "Scrubber error threshold register", NULL, 0, info_reg_memscrub_scruberrthr_fields,
	 NROWS(info_reg_memscrub_scruberrthr_fields)},
	{0x28, 0, INFO_REG_CNT_ONE, 0, false, "scrubinit",
	 "Scrubber initialization data register", NULL, 0},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, false, "scrublowaddr2",
	 "Scrubber 2nd low address register", NULL, 0},
	{0x30, 0, INFO_REG_CNT_ONE, 0, false, "scrubhighaddr2",
	 "Scrubber 2nd high address register", NULL, 0}
};

static const struct info_reg_row info_reg_dsu_cpu_712[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::ctrl", "CPU %u Control register", NULL, 0,
	 info_reg_dsu_ctrl_fields, NROWS(info_reg_dsu_ctrl_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::timetag", "CPU %u Timetag register", NULL, 0,
	 info_reg_dsu_timetag_fields, NROWS(info_reg_dsu_timetag_fields)},
	{0x70, 0, INFO_REG_CNT_ONE, 0, true, "cpu%u::icount",
	 "CPU %u Instruction count register", NULL, 0},
	{0x400004, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::psr",
	 "CPU %u Processor status register", NULL, 0,
	 info_reg_dsu_psr_fields, NROWS(info_reg_dsu_psr_fields)},
	{0x400018, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::fsr",
	 "CPU %u Floating-Point State Register", NULL, 0,
	 info_reg_dsu_fsr_fields, NROWS(info_reg_dsu_fsr_fields)},
	{0x400044, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::asr17",
	 "CPU %u LEON3/4 configuration register", NULL, 0, info_reg_dsu_asr17_712_fields,
	 NROWS(info_reg_dsu_asr17_712_fields)},
	{0x400050, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::asr20",
	 "CPU %u Alternative window register", NULL, 0,
	 info_reg_dsu_asr20_fields, NROWS(info_reg_dsu_asr20_fields)},
	{0x400020, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::trap", "CPU %u Trap register", NULL, 0,
	 info_reg_dsu_trap_fields, NROWS(info_reg_dsu_trap_fields)}
};

static const struct info_reg_row info_reg_dsu_712[] = {
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "bss", "Break and single-step register", NULL, 0,
	 info_reg_dsu_bss_fields, NROWS(info_reg_dsu_bss_fields)},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "dmm", "Debug mode mask register", NULL, 0,
	 info_reg_dsu_dmm_fields, NROWS(info_reg_dsu_dmm_fields)},
	{0x00, 0x1000000, INFO_REG_CNT_CPUS, 0, false, NULL, NULL,
	 info_reg_dsu_cpu_712, NROWS(info_reg_dsu_cpu_712)}
};

static const struct info_reg_row info_reg_dsu_cpu_740[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::ctrl", "CPU %u Control register", NULL, 0,
	 info_reg_dsu_ctrl_fields, NROWS(info_reg_dsu_ctrl_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::timetag", "CPU %u Timetag register", NULL, 0,
	 info_reg_dsu_timetag_fields, NROWS(info_reg_dsu_timetag_fields)},
	{0x70, 0, INFO_REG_CNT_ONE, 0, true, "cpu%u::icount",
	 "CPU %u Instruction count register", NULL, 0},
	{0x400004, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::psr",
	 "CPU %u Processor status register", NULL, 0,
	 info_reg_dsu_psr_fields, NROWS(info_reg_dsu_psr_fields)},
	{0x400018, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::fsr",
	 "CPU %u Floating-Point State Register", NULL, 0,
	 info_reg_dsu_fsr_fields, NROWS(info_reg_dsu_fsr_fields)},
	{0x400044, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::asr17",
	 "CPU %u LEON3/4 configuration register", NULL, 0, info_reg_dsu_asr17_740_fields,
	 NROWS(info_reg_dsu_asr17_740_fields)},
	{0x400050, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::asr20",
	 "CPU %u Alternative window register", NULL, 0,
	 info_reg_dsu_asr20_fields, NROWS(info_reg_dsu_asr20_fields)},
	{0x400020, 0, INFO_REG_CNT_ONE, 0, false, "cpu%u::trap", "CPU %u Trap register", NULL, 0,
	 info_reg_dsu_trap_fields, NROWS(info_reg_dsu_trap_fields)}
};

static const struct info_reg_row info_reg_dsu_740[] = {
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "bss", "Break and single-step register", NULL, 0,
	 info_reg_dsu_bss_fields, NROWS(info_reg_dsu_bss_fields)},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "dmm", "Debug mode mask register", NULL, 0,
	 info_reg_dsu_dmm_fields, NROWS(info_reg_dsu_dmm_fields)},
	{0x00, 0x1000000, INFO_REG_CNT_CPUS, 0, false, NULL, NULL,
	 info_reg_dsu_cpu_740, NROWS(info_reg_dsu_cpu_740)}
};

static const struct info_reg_row info_reg_cpu_712[] = {
	{0x400004, 0, INFO_REG_CNT_ONE, 0, false, "psr", "Processor status register", NULL, 0,
	 info_reg_dsu_psr_fields, NROWS(info_reg_dsu_psr_fields), true},
	{0x400018, 0, INFO_REG_CNT_ONE, 0, false, "fsr", "Floating-Point State Register", NULL, 0,
	 info_reg_dsu_fsr_fields, NROWS(info_reg_dsu_fsr_fields), true},
	{0x400044, 0, INFO_REG_CNT_ONE, 0, false, "asr17",
	 "LEON3/4 configuration register", NULL, 0, info_reg_dsu_asr17_712_fields,
	 NROWS(info_reg_dsu_asr17_712_fields), true},
	{0x700000, 0, INFO_REG_CNT_ONE, 0, false, "ccr", "Cache control register", NULL, 0,
	 info_reg_cpu_ccr_fields, NROWS(info_reg_cpu_ccr_fields), true},
	{0x700008, 0, INFO_REG_CNT_ONE, 0, false, "icfg", "Inst. cache config register", NULL, 0,
	 info_reg_cpu_cache_cfg_fields, NROWS(info_reg_cpu_cache_cfg_fields), true},
	{0x70000c, 0, INFO_REG_CNT_ONE, 0, false, "dcfg", "Data cache config register", NULL, 0,
	 info_reg_cpu_cache_cfg_fields, NROWS(info_reg_cpu_cache_cfg_fields), true}
};

static const struct info_reg_row info_reg_cpu_740[] = {
	{0x400004, 0, INFO_REG_CNT_ONE, 0, false, "psr", "Processor status register", NULL, 0,
	 info_reg_dsu_psr_fields, NROWS(info_reg_dsu_psr_fields), true},
	{0x400018, 0, INFO_REG_CNT_ONE, 0, false, "fsr", "Floating-Point State Register", NULL, 0,
	 info_reg_dsu_fsr_fields, NROWS(info_reg_dsu_fsr_fields), true},
	{0x400044, 0, INFO_REG_CNT_ONE, 0, false, "asr17",
	 "LEON3/4 configuration register", NULL, 0, info_reg_dsu_asr17_740_fields,
	 NROWS(info_reg_dsu_asr17_740_fields), true},
	{0x700000, 0, INFO_REG_CNT_ONE, 0, false, "ccr", "Cache control register", NULL, 0,
	 info_reg_cpu_ccr_fields, NROWS(info_reg_cpu_ccr_fields), true},
	{0x700008, 0, INFO_REG_CNT_ONE, 0, false, "icfg", "Inst. cache config register", NULL, 0,
	 info_reg_cpu_cache_cfg_fields, NROWS(info_reg_cpu_cache_cfg_fields), true},
	{0x70000c, 0, INFO_REG_CNT_ONE, 0, false, "dcfg", "Data cache config register", NULL, 0,
	 info_reg_cpu_cache_cfg_fields, NROWS(info_reg_cpu_cache_cfg_fields), true}
};

static const struct info_reg_row info_reg_ahbtrace[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Trace buffer control register", NULL, 0,
	 info_reg_ahbtrace_ctrl_fields, NROWS(info_reg_ahbtrace_ctrl_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "index", "Trace buffer index register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "time", "Trace buffer time tag counter", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "fltmask",
	 "Trace buffer mst/slv filter register", NULL, 0, info_reg_ahbtrace_fltmask_fields,
	 NROWS(info_reg_ahbtrace_fltmask_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "bp1addr", "Trace buffer bp 1 address", NULL, 0},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "bp1mask", "Trace buffer bp 1 mask", NULL, 0,
	 info_reg_ahbtrace_bp1mask_fields, NROWS(info_reg_ahbtrace_bp1mask_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "bp2addr", "Trace buffer bp 2 address", NULL, 0},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "bp2mask", "Trace buffer bp 2 mask", NULL, 0,
	 info_reg_ahbtrace_bp2mask_fields, NROWS(info_reg_ahbtrace_bp2mask_fields)}
};

static const struct info_reg_row info_reg_ddrsdmux[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "mcfg", "SDRAM config register", NULL, 0,
	 info_reg_mcfg_fields, NROWS(info_reg_mcfg_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "sdcfg2", "SDRAM configuration register 2", NULL, 0,
	 info_reg_sdcfg2_fields, NROWS(info_reg_sdcfg2_fields)}
};

static const struct info_reg_row info_reg_ddrspa[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "mcfg", "SDRAM config register", NULL, 0,
	 info_reg_mcfg_fields, NROWS(info_reg_mcfg_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "sdcfg2", "SDRAM configuration register 2", NULL, 0,
	 info_reg_sdcfg2_fields, NROWS(info_reg_sdcfg2_fields)}
};

static const struct info_reg_row info_reg_ftmctrl_v1[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "mcfg1", "Memory config register 1", NULL, 0,
	 info_reg_mcfg1_fields, NROWS(info_reg_mcfg1_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "mcfg2", "Memory config register 2", NULL, 0,
	 info_reg_mcfg2_fields, NROWS(info_reg_mcfg2_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "mcfg3", "Memory config register 3", NULL, 0,
	 info_reg_mcfg3_fields, NROWS(info_reg_mcfg3_fields)}
};

static const struct info_reg_row info_reg_ftmctrl_v2[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "mcfg1", "Memory config register 1", NULL, 0,
	 info_reg_mcfg1_fields, NROWS(info_reg_mcfg1_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "mcfg2", "Memory config register 2", NULL, 0,
	 info_reg_mcfg2_fields, NROWS(info_reg_mcfg2_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "mcfg3", "Memory config register 3", NULL, 0,
	 info_reg_mcfg3_fields, NROWS(info_reg_mcfg3_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "mcfg5", "Memory config register 5", NULL, 0,
	 info_reg_mcfg5_fields, NROWS(info_reg_mcfg5_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "mcfg6", "Memory config register 6", NULL, 0,
	 info_reg_mcfg6_fields, NROWS(info_reg_mcfg6_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "mcfg7", "Memory config register 7", NULL, 0,
	 info_reg_mcfg7_fields, NROWS(info_reg_mcfg7_fields)}
};

static const struct info_reg_row info_reg_router[] = {
	{0x004, 4, INFO_REG_CNT_PORTS, 1, true, "rtpmap_%v", "Port %2v routing table map", NULL, 0},
	{0x080, 4, INFO_REG_CNT_224, 32, true, "rtpmap_%v",
	 "Logical addr. %3v routing table map", NULL, 0},
	{0x480, 4, INFO_REG_CNT_224, 32, true, "rtactrl_%v",
	 "Logical addr. %3v routing table entry", NULL, 0},
	{0x800, 0, INFO_REG_CNT_ONE, 0, true, "pctrl_0",
	 "Port  0 control (configuration)", NULL, 0},
	{0x804, 4, INFO_REG_CNT_PORTS, 1, true, "pctrl_%v", "Port %2v control", NULL, 0},
	{0x880, 0, INFO_REG_CNT_ONE, 0, true, "psts_0", "Port  0 status (configuration)", NULL, 0},
	{0x884, 4, INFO_REG_CNT_PORTS, 1, true, "psts_%v", "Port %2v status", NULL, 0},
	{0x980, 0, INFO_REG_CNT_ONE, 0, true, "pctrl2_0",
	 "Port  0 control 2 (configuration)", NULL, 0},
	{0x984, 4, INFO_REG_CNT_PORTS, 1, true, "pctrl2_%v", "Port %2v control 2", NULL, 0},
	{0xa00, 0, INFO_REG_CNT_ONE, 0, false, "rtrcfg", "Router configuration/status", NULL, 0,
	 info_reg_router_rtrcfg_fields, NROWS(info_reg_router_rtrcfg_fields)},
	{0xa04, 0, INFO_REG_CNT_ONE, 0, false, "tc", "Time-code",
	 NULL, 0, info_reg_router_tc_fields, NROWS(info_reg_router_tc_fields)},
	{0xa08, 0, INFO_REG_CNT_ONE, 0, false, "ver", "Version/Instance ID", NULL, 0,
	 info_reg_router_ver_fields, NROWS(info_reg_router_ver_fields)},
	{0xa0c, 0, INFO_REG_CNT_ONE, 0, false, "idiv", "Initialization divisor", NULL, 0,
	 info_reg_router_idiv_fields, NROWS(info_reg_router_idiv_fields)},
	{0xa10, 0, INFO_REG_CNT_ONE, 0, false, "cfgwe", "Configuration write enable", NULL, 0,
	 info_reg_router_cfgwe_fields, NROWS(info_reg_router_cfgwe_fields)},
	{0xa14, 0, INFO_REG_CNT_ONE, 0, false, "prescaler", "Timer prescaler", NULL, 0,
	 info_reg_router_prescaler_fields, NROWS(info_reg_router_prescaler_fields)},
	{0xa18, 0, INFO_REG_CNT_ONE, 0, false, "imask", "Interrupt mask", NULL, 0,
	 info_reg_router_imask_fields, NROWS(info_reg_router_imask_fields)},
	{0xa1c, 0, INFO_REG_CNT_ONE, 0, false, "ipmask", "Interrupt port mask", NULL, 0},
	{0xa20, 0, INFO_REG_CNT_ONE, 0, false, "pip", "Interrupt port pending", NULL, 0},
	{0xa24, 0, INFO_REG_CNT_ONE, 0, false, "icodegen", "Int-code generation", NULL, 0,
	 info_reg_router_icodegen_fields, NROWS(info_reg_router_icodegen_fields)},
	{0xa28, 0, INFO_REG_CNT_ONE, 0, false, "isr0", "Int-code dist. ISR 0", NULL, 0},
	{0xa2c, 0, INFO_REG_CNT_ONE, 0, false, "isr1", "Int-code dist. ISR 1", NULL, 0},
	{0xa30, 0, INFO_REG_CNT_ONE, 0, false, "isrtimer",
	 "Int-code dist. ISR timer reload", NULL, 0},
	{0xa34, 0, INFO_REG_CNT_ONE, 0, false, "aitimer",
	 "Int-code dist. ACK-to-INT timer reload", NULL, 0},
	{0xa38, 0, INFO_REG_CNT_ONE, 0, false, "isrctimer",
	 "Int-code dist. ISR change timer reload", NULL, 0},
	{0xa40, 0, INFO_REG_CNT_ONE, 0, false, "lrunstat", "Link running status", NULL, 0},
	{0xa44, 0, INFO_REG_CNT_ONE, 0, false, "cap", "Capability",
	 NULL, 0, info_reg_router_cap_fields, NROWS(info_reg_router_cap_fields)},
	{0xa50, 0, INFO_REG_CNT_ONE, 0, false, "pnpvend",
	 "Spw PnP device vendor/product id", NULL, 0, info_reg_router_pnpvend_fields,
	 NROWS(info_reg_router_pnpvend_fields)},
	{0xa54, 0, INFO_REG_CNT_ONE, 0, false, "pnpuvend",
	 "Spw PnP unit device/product id", NULL, 0, info_reg_router_pnpuvend_fields,
	 NROWS(info_reg_router_pnpuvend_fields)},
	{0xa58, 0, INFO_REG_CNT_ONE, 0, false, "pnpusn", "Spw PnP unit serial number", NULL, 0},
	{0xe04, 4, INFO_REG_CNT_PORTS, 1, true, "maxplen%v",
	 "Port %2v Maximum packet length", NULL, 0},
	{0xe84, 4, INFO_REG_CNT_7, 1, true, "credcnt%v", "Port %2v Credit counter", NULL, 0}
};

static const struct info_reg_row info_reg_uart_712[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, true, "data", "UART Data register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status", "UART Status register", NULL, 0,
	 info_reg_uart_status_fields, NROWS(info_reg_uart_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "UART Control register", NULL, 0,
	 info_reg_uart_ctrl_712_fields, NROWS(info_reg_uart_ctrl_712_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "scaler", "UART Scaler register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, true, "fifo", "UART FIFO debug register", NULL, 0}
};

static const struct info_reg_row info_reg_uart_740[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, true, "data", "UART Data register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status", "UART Status register", NULL, 0,
	 info_reg_uart_status_fields, NROWS(info_reg_uart_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "UART Control register", NULL, 0,
	 info_reg_uart_ctrl_740_fields, NROWS(info_reg_uart_ctrl_740_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "scaler", "UART Scaler register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, true, "fifo", "UART FIFO debug register", NULL, 0}
};

static const struct info_reg_row info_reg_gpio_v0[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "iodata", "I/O port data register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "iooutput", "I/O port output register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "iodir", "I/O port direction register", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "irqmask", "I/O interrupt mask register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "irqpol", "I/O interrupt polarity register", NULL, 0},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "irqedge", "I/O interrupt edge register", NULL, 0}
};

static const struct info_reg_row info_reg_gpio_v3[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "iodata", "I/O port data register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "iooutput", "I/O port output register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "iodir", "I/O port direction register", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "irqmask", "I/O interrupt mask register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "irqpol", "I/O interrupt polarity register", NULL, 0},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "irqedge", "I/O interrupt edge register", NULL, 0},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "capability", "Capability register", NULL, 0,
	 info_reg_gpio_cap_fields, NROWS(info_reg_gpio_cap_fields)},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "irqmap0", "I/O interrupt map register 0", NULL, 0,
	 info_reg_gpio_irqmap0_fields, NROWS(info_reg_gpio_irqmap0_fields)},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "irqmap1", "I/O interrupt map register 1", NULL, 0,
	 info_reg_gpio_irqmap1_fields, NROWS(info_reg_gpio_irqmap1_fields)},
	{0x28, 0, INFO_REG_CNT_ONE, 0, false, "irqmap2", "I/O interrupt map register 2", NULL, 0,
	 info_reg_gpio_irqmap2_fields, NROWS(info_reg_gpio_irqmap2_fields)},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, false, "irqmap3", "I/O interrupt map register 3", NULL, 0,
	 info_reg_gpio_irqmap3_fields, NROWS(info_reg_gpio_irqmap3_fields)},
	{0x40, 0, INFO_REG_CNT_ONE, 0, false, "irqavail",
	 "I/O interrupt available register", NULL, 0},
	{0x44, 0, INFO_REG_CNT_ONE, 0, false, "irqflag", "I/O interrupt flag register", NULL, 0},
	{0x4c, 0, INFO_REG_CNT_PULSE, 0, false, "pulse", "Pulse Register", NULL, 0},
	{0x54, 0, INFO_REG_CNT_ONE, 0, false, "or_iooutput",
	 "OR I/O port output register", NULL, 0, NULL, 0, false, true},
	{0x58, 0, INFO_REG_CNT_ONE, 0, false, "or_iodir",
	 "OR I/O port direction register", NULL, 0, NULL, 0, false, true},
	{0x5c, 0, INFO_REG_CNT_ONE, 0, false, "or_irqmask",
	 "OR I/O interrupt mask register", NULL, 0, NULL, 0, false, true},
	{0x64, 0, INFO_REG_CNT_ONE, 0, false, "and_iooutput",
	 "AND I/O port output register", NULL, 0, NULL, 0, false, true},
	{0x68, 0, INFO_REG_CNT_ONE, 0, false, "and_iodir",
	 "AND I/O port direction register", NULL, 0, NULL, 0, false, true},
	{0x6c, 0, INFO_REG_CNT_ONE, 0, false, "and_irqmask",
	 "AND I/O interrupt mask register", NULL, 0, NULL, 0, false, true},
	{0x74, 0, INFO_REG_CNT_ONE, 0, false, "xor_iooutput",
	 "XOR I/O port output register", NULL, 0, NULL, 0, false, true},
	{0x78, 0, INFO_REG_CNT_ONE, 0, false, "xor_iodir",
	 "XOR I/O port direction register", NULL, 0, NULL, 0, false, true},
	{0x7c, 0, INFO_REG_CNT_ONE, 0, false, "xor_irqmask",
	 "XOR I/O interrupt mask register", NULL, 0, NULL, 0, false, true}
};

static const struct info_reg_row info_reg_irqmp_v3[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "level", "Interrupt level register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "pending", "Interrupt pending register", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "clear", "Interrupt clear register", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "status", "Interrupt status register", NULL, 0,
	 info_reg_irqmp_status_fields, NROWS(info_reg_irqmp_status_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, true, "bcast", "Interrupt broadcast register", NULL, 0},
	{0x40, 4, INFO_REG_CNT_IRQCPU, 0, false, "cpumask%v",
	 "Interrupt mask register  %v", NULL, 0},
	{0x80, 4, INFO_REG_CNT_IRQCPU, 0, false, "cpuforce%v",
	 "Interrupt force register  %v", NULL, 0},
	{0xc0, 4, INFO_REG_CNT_IRQCPU, 0, false, "cpuack%v",
	 "Interrupt extended ack. register  %v", NULL, 0,
	 info_reg_irqmp_ack_fields, NROWS(info_reg_irqmp_ack_fields)}
};

static const struct info_reg_row info_reg_irqmp_ts[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, true, "%u::tscnt%v",
	 "Ctrl %02u timestamp count register  %v", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, true, "%u::tsctrl%v",
	 "Ctrl %02u timestamp ctrl register  %v", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, true, "%u::tsasrt%v",
	 "Ctrl %02u timestamp assert register  %v", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, true, "%u::tsack%v",
	 "Ctrl %02u timestamp ack. register  %v", NULL, 0}
};

static const struct info_reg_row info_reg_irqmp_ctrl[] = {
	{0x000, 0, INFO_REG_CNT_ONE, 0, false, "%u::level", "Ctrl %02u level register", NULL, 0},
	{0x004, 0, INFO_REG_CNT_ONE, 0, false, "%u::pending",
	 "Ctrl %02u pending register", NULL, 0},
	{0x00c, 0, INFO_REG_CNT_ONE, 0, false, "%u::clear", "Ctrl %02u clear register", NULL, 0},
	{0x010, 0, INFO_REG_CNT_ONE, 0, false, "%u::status", "Ctrl %02u status register", NULL, 0,
	 info_reg_irqmp_status4_fields, NROWS(info_reg_irqmp_status4_fields)},
	{0x014, 0, INFO_REG_CNT_ONE, 0, true, "%u::bcast", "Ctrl %02u broadcast register", NULL, 0},
	{0x018, 0, INFO_REG_CNT_ONE, 0, false, "%u::errstat",
	 "Ctrl %02u error mode status register", NULL, 0, info_reg_irqmp_errstat_fields,
	 NROWS(info_reg_irqmp_errstat_fields)},
	{0x01c, 0, INFO_REG_CNT_ONE, 0, true, "%u::wdog",
	 "Ctrl %02u watchdog control register", NULL, 0},
	{0x020, 0, INFO_REG_CNT_ONE, 0, false, "%u::actrl",
	 "Ctrl %02u ASMP control register", NULL, 0, info_reg_irqmp_actrl_fields,
	 NROWS(info_reg_irqmp_actrl_fields)},
	{0x024, 0, INFO_REG_CNT_ONE, 0, false, "%u::select1",
	 "Ctrl %02u IRQCSEL 0-7 register", NULL, 0, info_reg_irqmp_select1_fields,
	 NROWS(info_reg_irqmp_select1_fields)},
	{0x028, 0, INFO_REG_CNT_ONE, 0, false, "%u::select2",
	 "Ctrl %02u IRQCSEL 8-15 register", NULL, 0, info_reg_irqmp_select2_fields,
	 NROWS(info_reg_irqmp_select2_fields)},
	{0x040, 4, INFO_REG_CNT_IRQCPU, 0, false, "%u::cpumask%v",
	 "Ctrl %02u mask register  %v", NULL, 0},
	{0x080, 4, INFO_REG_CNT_IRQCPU, 0, false, "%u::cpuforce%v",
	 "Ctrl %02u force register  %v", NULL, 0},
	{0x0c0, 4, INFO_REG_CNT_IRQCPU, 0, false, "%u::cpuack%v",
	 "Ctrl %02u extended ack. register  %v", NULL, 0, info_reg_irqmp_cpuack4_fields,
	 NROWS(info_reg_irqmp_cpuack4_fields)},
	{0x100, 0x10, INFO_REG_CNT_2, 0, false, NULL, NULL,
	 info_reg_irqmp_ts, NROWS(info_reg_irqmp_ts)},
	{0x200, 4, INFO_REG_CNT_IRQCPU, 0, false, "%u::baddr%v",
	 "Ctrl %02u boot addr. register  %v", NULL, 0, info_reg_irqmp_baddr_fields,
	 NROWS(info_reg_irqmp_baddr_fields)},
	{0x300, 0, INFO_REG_CNT_ONE, 0, false, "%u::map0",
	 "Ctrl %02u interrupt map register 0", NULL, 0,
	 info_reg_irqmp_map0_fields, NROWS(info_reg_irqmp_map0_fields)},
	{0x304, 0, INFO_REG_CNT_ONE, 0, false, "%u::map1",
	 "Ctrl %02u interrupt map register 1", NULL, 0,
	 info_reg_irqmp_map1_fields, NROWS(info_reg_irqmp_map1_fields)},
	{0x308, 0, INFO_REG_CNT_ONE, 0, false, "%u::map2",
	 "Ctrl %02u interrupt map register 2", NULL, 0,
	 info_reg_irqmp_map2_fields, NROWS(info_reg_irqmp_map2_fields)},
	{0x30c, 0, INFO_REG_CNT_ONE, 0, false, "%u::map3",
	 "Ctrl %02u interrupt map register 3", NULL, 0,
	 info_reg_irqmp_map3_fields, NROWS(info_reg_irqmp_map3_fields)},
	{0x310, 0, INFO_REG_CNT_ONE, 0, false, "%u::map4",
	 "Ctrl %02u interrupt map register 4", NULL, 0,
	 info_reg_irqmp_map4_fields, NROWS(info_reg_irqmp_map4_fields)},
	{0x314, 0, INFO_REG_CNT_ONE, 0, false, "%u::map5",
	 "Ctrl %02u interrupt map register 5", NULL, 0,
	 info_reg_irqmp_map5_fields, NROWS(info_reg_irqmp_map5_fields)},
	{0x318, 0, INFO_REG_CNT_ONE, 0, false, "%u::map6",
	 "Ctrl %02u interrupt map register 6", NULL, 0,
	 info_reg_irqmp_map6_fields, NROWS(info_reg_irqmp_map6_fields)},
	{0x31c, 0, INFO_REG_CNT_ONE, 0, false, "%u::map7",
	 "Ctrl %02u interrupt map register 7", NULL, 0,
	 info_reg_irqmp_map7_fields, NROWS(info_reg_irqmp_map7_fields)}
};

static const struct info_reg_row info_reg_irqmp_v4[] = {
	{0x000, 0x1000, INFO_REG_CNT_IRQCTRL, 0, true, NULL, NULL,
	 info_reg_irqmp_ctrl, NROWS(info_reg_irqmp_ctrl)}
};

static const struct info_reg_row info_reg_timer[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::count", "Timer %u Value register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::reload",
	 "Timer %u Reload value register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::ctrl", "Timer %u Control register", NULL, 0,
	 info_reg_timer_ctrl_fields, NROWS(info_reg_timer_ctrl_fields)}
};

static const struct info_reg_row info_reg_timer_latch[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::count", "Timer %u Value register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::reload",
	 "Timer %u Reload value register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::ctrl", "Timer %u Control register", NULL, 0,
	 info_reg_timer_ctrl_fields, NROWS(info_reg_timer_ctrl_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "tmr%u::latch", "Timer %u Latch register", NULL, 0}
};

static const struct info_reg_row info_reg_gptimer_v0[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "scaler", "Scaler value register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "reload", "Scaler reload value register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cfg", "Configuration register", NULL, 0,
	 info_reg_gptimer_cfg_v0_fields, NROWS(info_reg_gptimer_cfg_v0_fields)},
	{0x10, 0x10, INFO_REG_CNT_TIMERS, 0, false, NULL, NULL,
	 info_reg_timer, NROWS(info_reg_timer)}
};

static const struct info_reg_row info_reg_gptimer_v1[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "scaler", "Scaler value register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "reload", "Scaler reload value register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cfg", "Configuration register", NULL, 0,
	 info_reg_gptimer_cfg_v1_fields, NROWS(info_reg_gptimer_cfg_v1_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "latch", "Latch configuration register", NULL, 0},
	{0x10, 0x10, INFO_REG_CNT_TIMERS, 0, false, NULL, NULL,
	 info_reg_timer_latch, NROWS(info_reg_timer_latch)}
};

static const struct info_reg_row info_reg_grtimer[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "scaler", "Scaler value register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "reload", "Scaler reload value register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "cfg", "Configuration register", NULL, 0,
	 info_reg_grtimer_cfg_fields, NROWS(info_reg_grtimer_cfg_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "latch", "Latch configuration register", NULL, 0},
	{0x10, 0x10, INFO_REG_CNT_TIMERS, 0, false, NULL, NULL,
	 info_reg_timer_latch, NROWS(info_reg_timer_latch)}
};

static const struct info_reg_row info_reg_spi[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "cap0", "Capability register 0", NULL, 0,
	 info_reg_spi_cap_fields, NROWS(info_reg_spi_cap_fields)},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "mode", "Mode register",
	 NULL, 0, info_reg_spi_mode_fields, NROWS(info_reg_spi_mode_fields)},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "event", "Event register",
	 NULL, 0, info_reg_spi_event_fields, NROWS(info_reg_spi_event_fields)},
	{0x28, 0, INFO_REG_CNT_ONE, 0, false, "mask", "Mask register",
	 NULL, 0, info_reg_spi_mask_fields, NROWS(info_reg_spi_mask_fields)},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, false, "cmd", "Command register",
	 NULL, 0, info_reg_spi_cmd_fields, NROWS(info_reg_spi_cmd_fields)},
	{0x30, 0, INFO_REG_CNT_ONE, 0, false, "td", "Transmit register", NULL, 0},
	{0x34, 0, INFO_REG_CNT_ONE, 0, true, "rd", "Receive register", NULL, 0}
};

static const struct info_reg_field info_reg_i2c_ctrl_fields[] = {
	{7, 7, "en",  "Enable"},
	{6, 6, "ien", "Interrupt enable"}
};

static const struct info_reg_field info_reg_i2c_status_fields[] = {
	{7, 7, "rxack", "Receive acknowledge"},
	{6, 6, "busy",  "I2C-bus busy"},
	{5, 5, "al",    "Arbitration lost"},
	{1, 1, "tip",   "Transfer in progress"},
	{0, 0, "if",    "Interrupt flag"}
};

static const struct info_reg_row info_reg_i2c[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "prescale", "Clock Prescale Register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Control Register",
	 NULL, 0, info_reg_i2c_ctrl_fields, NROWS(info_reg_i2c_ctrl_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "rx", "Receive Register", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "status", "Status Register", NULL, 0,
	 info_reg_i2c_status_fields, NROWS(info_reg_i2c_status_fields)}
};

static const struct info_reg_row info_reg_grcg_712[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "unlock", "Unlock register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "enable", "Clock enable register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "reset", "Reset register", NULL, 0}
};

static const struct info_reg_row info_reg_grcg_740[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "unlock", "Unlock register",
	 NULL, 0, info_reg_grcg_740_fields, NROWS(info_reg_grcg_740_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "enable", "Clock enable register", NULL, 0,
	 info_reg_grcg_740_fields, NROWS(info_reg_grcg_740_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "reset", "Reset register",
	 NULL, 0, info_reg_grcg_740_fields, NROWS(info_reg_grcg_740_fields)}
};

static const struct info_reg_row info_reg_ahbstat[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "status", "Status register",
	 NULL, 0, info_reg_ahbstat_status_fields, NROWS(info_reg_ahbstat_status_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "failing", "Failing address register", NULL, 0}
};

static const struct info_reg_row info_reg_ahbstat_v1[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "status", "Status register",
	 NULL, 0, info_reg_ahbstat_v1_status_fields, NROWS(info_reg_ahbstat_v1_status_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "failing", "Failing address register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "status2",
	 "Status register 2", NULL, 0, info_reg_ahbstat_v1_status_fields,
	 NROWS(info_reg_ahbstat_v1_status_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "failing2", "Failing address register 2", NULL, 0}
};

static const struct info_reg_row info_reg_gpreg_712[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "gpr0", "General purpose register 0", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "gpr1", "General purpose register 1", NULL, 0}
};

static const struct info_reg_row info_reg_gpreg_740[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "boot1", "Bootstrap register", NULL, 0,
	 info_reg_gpreg_740_fields, NROWS(info_reg_gpreg_740_fields)}
};

static const struct info_reg_row info_reg_gpregbank[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ftmfunc",
	 "FTMCTRL function enable register", NULL, 0},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "altfunc",
	 "Alternative function enable register", NULL, 0},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "lvdsmclk",
	 "LVDS/memory clock pad enable register", NULL, 0, info_reg_gpregbank_lvdsmclk_fields,
	 NROWS(info_reg_gpregbank_lvdsmclk_fields)},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "pllnewcfg",
	 "PLL new configuration register", NULL, 0, info_reg_gpregbank_pllnewcfg_fields,
	 NROWS(info_reg_gpregbank_pllnewcfg_fields)},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "pllrecfg",
	 "PLL reconfigure command register", NULL, 0},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "pllcurcfg",
	 "PLL current configuration register", NULL, 0, info_reg_gpregbank_pllcurcfg_fields,
	 NROWS(info_reg_gpregbank_pllcurcfg_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "drvstr1", "Drive strength cfg register 1", NULL, 0,
	 info_reg_gpregbank_drvstr1_fields, NROWS(info_reg_gpregbank_drvstr1_fields)},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "drvstr2", "Drive strength cfg register 2", NULL, 0,
	 info_reg_gpregbank_drvstr2_fields, NROWS(info_reg_gpregbank_drvstr2_fields)},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "lockdown",
	 "Configuration lockdown register", NULL, 0, info_reg_gpregbank_lockdown_fields,
	 NROWS(info_reg_gpregbank_lockdown_fields)}
};

static const struct info_reg_row info_reg_spwtdp[] = {
	{0x000, 0, INFO_REG_CNT_ONE, 0, false, "conf0", "Configuration 0", NULL, 0,
	 info_reg_spwtdp_conf0_fields, NROWS(info_reg_spwtdp_conf0_fields)},
	{0x004, 0, INFO_REG_CNT_ONE, 0, false, "conf1", "Configuration 1", NULL, 0,
	 info_reg_spwtdp_conf1_fields, NROWS(info_reg_spwtdp_conf1_fields)},
	{0x008, 0, INFO_REG_CNT_ONE, 0, false, "conf2", "Configuration 2", NULL, 0,
	 info_reg_spwtdp_conf2_fields, NROWS(info_reg_spwtdp_conf2_fields)},
	{0x00c, 0, INFO_REG_CNT_ONE, 0, false, "conf3", "Configuration 3", NULL, 0,
	 info_reg_spwtdp_conf3_fields, NROWS(info_reg_spwtdp_conf3_fields)},
	{0x010, 0, INFO_REG_CNT_ONE, 0, false, "stat0", "Status 0", NULL, 0,
	 info_reg_spwtdp_stat0_fields, NROWS(info_reg_spwtdp_stat0_fields)},
	{0x014, 0, INFO_REG_CNT_ONE, 0, false, "stat1", "Status 1", NULL, 0,
	 info_reg_spwtdp_stat1_fields, NROWS(info_reg_spwtdp_stat1_fields)},
	{0x020, 0, INFO_REG_CNT_ONE, 0, false, "cpfctrl", "Command control", NULL, 0,
	 info_reg_spwtdp_ctrl_fields, NROWS(info_reg_spwtdp_ctrl_fields)},
	{0x024, 0, INFO_REG_CNT_ONE, 0, false, "cet0", "Command elapsed time 0", NULL, 0,
	 info_reg_spwtdp_cet0_fields, NROWS(info_reg_spwtdp_cet0_fields)},
	{0x028, 0, INFO_REG_CNT_ONE, 0, false, "cet1", "Command elapsed time 1", NULL, 0,
	 info_reg_spwtdp_cet1_fields, NROWS(info_reg_spwtdp_cet1_fields)},
	{0x02c, 0, INFO_REG_CNT_ONE, 0, false, "cet2", "Command elapsed time 2", NULL, 0,
	 info_reg_spwtdp_cet2_fields, NROWS(info_reg_spwtdp_cet2_fields)},
	{0x030, 0, INFO_REG_CNT_ONE, 0, false, "cet3", "Command elapsed time 3", NULL, 0,
	 info_reg_spwtdp_cet3_fields, NROWS(info_reg_spwtdp_cet3_fields)},
	{0x034, 0, INFO_REG_CNT_ONE, 0, false, "cet4", "Command elapsed time 4", NULL, 0,
	 info_reg_spwtdp_cet4_fields, NROWS(info_reg_spwtdp_cet4_fields)},
	{0x040, 0, INFO_REG_CNT_ONE, 0, false, "dpf", "Datation preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x044, 0, INFO_REG_CNT_ONE, 0, false, "det0", "Datation elapsed time 0", NULL, 0,
	 info_reg_spwtdp_det0_fields, NROWS(info_reg_spwtdp_det0_fields)},
	{0x048, 0, INFO_REG_CNT_ONE, 0, false, "det1", "Datation elapsed time 1", NULL, 0,
	 info_reg_spwtdp_det1_fields, NROWS(info_reg_spwtdp_det1_fields)},
	{0x060, 0, INFO_REG_CNT_ONE, 0, false, "trpfrx", "Timestamp Rx preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x064, 0, INFO_REG_CNT_ONE, 0, false, "tr0", "Timestamp Rx elapsed time 0", NULL, 0,
	 info_reg_spwtdp_tr0_fields, NROWS(info_reg_spwtdp_tr0_fields)},
	{0x068, 0, INFO_REG_CNT_ONE, 0, false, "tr1", "Timestamp Rx elapsed time 1", NULL, 0,
	 info_reg_spwtdp_tr1_fields, NROWS(info_reg_spwtdp_tr1_fields)},
	{0x080, 0, INFO_REG_CNT_ONE, 0, false, "ttpftxtstx", "Timestamp Tx preamble field", NULL, 0,
	 info_reg_spwtdp_ttpf_fields, NROWS(info_reg_spwtdp_ttpf_fields)},
	{0x084, 0, INFO_REG_CNT_ONE, 0, false, "tt0", "Timestamp Tx elapsed time 0", NULL, 0,
	 info_reg_spwtdp_tt0_fields, NROWS(info_reg_spwtdp_tt0_fields)},
	{0x088, 0, INFO_REG_CNT_ONE, 0, false, "tt1", "Timestamp Tx elapsed time 1", NULL, 0,
	 info_reg_spwtdp_tt1_fields, NROWS(info_reg_spwtdp_tt1_fields)},
	{0x0a0, 0, INFO_REG_CNT_ONE, 0, false, "lpf", "Latency preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x0a4, 0, INFO_REG_CNT_ONE, 0, false, "le0", "Latency elapsed time 0", NULL, 0,
	 info_reg_spwtdp_le0_fields, NROWS(info_reg_spwtdp_le0_fields)},
	{0x0a8, 0, INFO_REG_CNT_ONE, 0, false, "le1", "Latency elapsed time 1", NULL, 0,
	 info_reg_spwtdp_le1_fields, NROWS(info_reg_spwtdp_le1_fields)},
	{0x0c0, 0, INFO_REG_CNT_ONE, 0, false, "ie", "Interrupt enable", NULL, 0,
	 info_reg_spwtdp_ie_fields, NROWS(info_reg_spwtdp_ie_fields)},
	{0x0c4, 0, INFO_REG_CNT_ONE, 0, false, "is", "Interrupts status", NULL, 0,
	 info_reg_spwtdp_is_fields, NROWS(info_reg_spwtdp_is_fields)},
	{0x0c8, 0, INFO_REG_CNT_ONE, 0, false, "dc", "Delay count",
	 NULL, 0, info_reg_spwtdp_dc_fields, NROWS(info_reg_spwtdp_dc_fields)},
	{0x0cc, 0, INFO_REG_CNT_ONE, 0, false, "ds", "Disable sync",
	 NULL, 0, info_reg_spwtdp_ds_fields, NROWS(info_reg_spwtdp_ds_fields)},
	{0x100, 4, INFO_REG_CNT_4, 0, false, "edm%v", "Ext. datation %v mask", NULL, 0},
	{0x110, 0, INFO_REG_CNT_ONE, 0, false, "edpf0", "Ext. datation 0 preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x114, 0, INFO_REG_CNT_ONE, 0, false, "ed0et0", "Ext. datation 0 elapsed time 0", NULL, 0,
	 info_reg_spwtdp_ed0et0_fields, NROWS(info_reg_spwtdp_ed0et0_fields)},
	{0x118, 0, INFO_REG_CNT_ONE, 0, false, "ed0et1", "Ext. datation 0 elapsed time 1", NULL, 0,
	 info_reg_spwtdp_ed0et1_fields, NROWS(info_reg_spwtdp_ed0et1_fields)},
	{0x130, 0, INFO_REG_CNT_ONE, 0, false, "edpf1", "Ext. datation 1 preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x134, 0, INFO_REG_CNT_ONE, 0, false, "ed1et0", "Ext. datation 1 elapsed time 0", NULL, 0,
	 info_reg_spwtdp_ed1et0_fields, NROWS(info_reg_spwtdp_ed1et0_fields)},
	{0x138, 0, INFO_REG_CNT_ONE, 0, false, "ed1et1", "Ext. datation 1 elapsed time 1", NULL, 0,
	 info_reg_spwtdp_ed1et1_fields, NROWS(info_reg_spwtdp_ed1et1_fields)},
	{0x150, 0, INFO_REG_CNT_ONE, 0, false, "edpf2", "Ext. datation 2 preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x154, 0, INFO_REG_CNT_ONE, 0, false, "ed2et0", "Ext. datation 2 elapsed time 0", NULL, 0,
	 info_reg_spwtdp_ed2et0_fields, NROWS(info_reg_spwtdp_ed2et0_fields)},
	{0x158, 0, INFO_REG_CNT_ONE, 0, false, "ed2et1", "Ext. datation 2 elapsed time 1", NULL, 0,
	 info_reg_spwtdp_ed2et1_fields, NROWS(info_reg_spwtdp_ed2et1_fields)},
	{0x170, 0, INFO_REG_CNT_ONE, 0, false, "edpf3", "Ext. datation 3 preamble field", NULL, 0,
	 info_reg_spwtdp_pf_fields, NROWS(info_reg_spwtdp_pf_fields)},
	{0x174, 0, INFO_REG_CNT_ONE, 0, false, "ed3et0", "Ext. datation 3 elapsed time 0", NULL, 0,
	 info_reg_spwtdp_ed3et0_fields, NROWS(info_reg_spwtdp_ed3et0_fields)},
	{0x178, 0, INFO_REG_CNT_ONE, 0, false, "ed3et1", "Ext. datation 3 elapsed time 1", NULL, 0,
	 info_reg_spwtdp_ed3et1_fields, NROWS(info_reg_spwtdp_ed3et1_fields)}
};

static const struct info_reg_row info_reg_ahbram[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "cfg", "Configuration Register", NULL, 0,
	 info_reg_ahbram_cfg_fields, NROWS(info_reg_ahbram_cfg_fields)}
};

static const struct info_reg_row info_reg_greth_712[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Control register",
	 NULL, 0, info_reg_greth_ctrl_712_fields, NROWS(info_reg_greth_ctrl_712_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status", "Status register", NULL, 0,
	 info_reg_greth_status_fields, NROWS(info_reg_greth_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "macmsb", "MAC address MSB", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "maclsb", "MAC address LSB", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "mdio", "MDIO register", NULL, 0,
	 info_reg_greth_mdio_fields, NROWS(info_reg_greth_mdio_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "txptr", "Tx descriptor register", NULL, 0,
	 info_reg_greth_txptr_fields, NROWS(info_reg_greth_txptr_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "rxptr", "Rx descriptor register", NULL, 0,
	 info_reg_greth_rxptr_fields, NROWS(info_reg_greth_rxptr_fields)},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "edcl", "EDCL IP register", NULL, 0},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "hashmsb", "Hash table MSB register", NULL, 0},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "hashlsb", "Hash table LSB register", NULL, 0},
	{0x28, 0, INFO_REG_CNT_ONE, 0, false, "edclmacmsb", "ECDL MAC address MSB", NULL, 0},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, false, "edclmaclsb", "ECDL MAC address LSB", NULL, 0}
};

static const struct info_reg_row info_reg_greth_740[] = {
	{0x00, 0, INFO_REG_CNT_ONE, 0, false, "ctrl", "Control register",
	 NULL, 0, info_reg_greth_ctrl_740_fields, NROWS(info_reg_greth_ctrl_740_fields)},
	{0x04, 0, INFO_REG_CNT_ONE, 0, false, "status", "Status register", NULL, 0,
	 info_reg_greth_status_fields, NROWS(info_reg_greth_status_fields)},
	{0x08, 0, INFO_REG_CNT_ONE, 0, false, "macmsb", "MAC address MSB", NULL, 0},
	{0x0c, 0, INFO_REG_CNT_ONE, 0, false, "maclsb", "MAC address LSB", NULL, 0},
	{0x10, 0, INFO_REG_CNT_ONE, 0, false, "mdio", "MDIO register", NULL, 0,
	 info_reg_greth_mdio_fields, NROWS(info_reg_greth_mdio_fields)},
	{0x14, 0, INFO_REG_CNT_ONE, 0, false, "txptr", "Tx descriptor register", NULL, 0,
	 info_reg_greth_txptr_fields, NROWS(info_reg_greth_txptr_fields)},
	{0x18, 0, INFO_REG_CNT_ONE, 0, false, "rxptr", "Rx descriptor register", NULL, 0,
	 info_reg_greth_rxptr_fields, NROWS(info_reg_greth_rxptr_fields)},
	{0x1c, 0, INFO_REG_CNT_ONE, 0, false, "edcl", "EDCL IP register", NULL, 0},
	{0x20, 0, INFO_REG_CNT_ONE, 0, false, "hashmsb", "Hash table MSB register", NULL, 0},
	{0x24, 0, INFO_REG_CNT_ONE, 0, false, "hashlsb", "Hash table LSB register", NULL, 0},
	{0x28, 0, INFO_REG_CNT_ONE, 0, false, "edclmacmsb", "ECDL MAC address MSB", NULL, 0},
	{0x2c, 0, INFO_REG_CNT_ONE, 0, false, "edclmaclsb", "ECDL MAC address LSB", NULL, 0}
};


static void info_reg_ctx_init(struct info_reg_ctx *ctx)
{
	memset(ctx, 0, sizeof(*ctx));

	ctx->count[INFO_REG_CNT_ONE] = 1;
	ctx->count[INFO_REG_CNT_4]   = 4;
	ctx->count[INFO_REG_CNT_7]   = 7;
	ctx->count[INFO_REG_CNT_8]   = 8;
	ctx->count[INFO_REG_CNT_224] = 224;
}


static bool info_reg_is_cpu(const struct ambapp_dev *dev)
{
	if (dev->vendor != AMBAPP_VENDOR_GAISLER)
		return false;

	return dev->device == AMBAPP_GAISLER_LEON3 || dev->device == AMBAPP_GAISLER_LEON3FT ||
	       dev->device == AMBAPP_GAISLER_LEON4;
}


static uint32_t info_reg_cpus(const struct ambapp_dev *devs, uint32_t n)
{
	uint32_t i;
	uint32_t cpus;


	cpus = 0;

	for (i = 0; i < n; i++) {
		if (info_reg_is_cpu(&devs[i]))
			cpus++;
	}

	return cpus;
}


static const struct info_reg_row *info_reg_rows(const struct ambapp_dev *devs, uint32_t n,
						const struct ambapp_dev *dev, uint32_t base,
						struct info_reg_ctx *ctx, uint32_t *nrows)
{
	uint32_t val;


	info_reg_ctx_init(ctx);
	(*nrows) = 0;

	if (dev->vendor != AMBAPP_VENDOR_GAISLER)
		return NULL;

	switch (dev->device) {
	case AMBAPP_GAISLER_LEON3:
	case AMBAPP_GAISLER_LEON3FT:
	case AMBAPP_GAISLER_LEON4: if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_cpu_740);
			return info_reg_cpu_740;
		}

		(*nrows) = NROWS(info_reg_cpu_712);
		return info_reg_cpu_712;

	case AMBAPP_GAISLER_SPW2: val = ioread32(base);
		ctx->count[INFO_REG_CNT_DMA] = ((val >> 27) & 3) + 1;
		(*nrows) = NROWS(info_reg_spw2);
		return info_reg_spw2;

	case AMBAPP_GAISLER_SPW2_DMA: val = ioread32(base);
		ctx->count[INFO_REG_CNT_DMA] = ((val >> 27) & 3) + 1;
		(*nrows) = NROWS(info_reg_spw_dma);
		return info_reg_spw_dma;

	case AMBAPP_GAISLER_GRIOMMU: val = ioread32(base);
		ctx->count[INFO_REG_CNT_IOMSTS] = (val & 0xf) + 1;
		ctx->count[INFO_REG_CNT_IOGRPS] = ((val >> 4) & 7) + 1;
		(*nrows) = NROWS(info_reg_iommu);
		return info_reg_iommu;

	case AMBAPP_GAISLER_L2CACHE: val = ioread32(base + 0x04);
		ctx->count[INFO_REG_CNT_L2MTRR] = (val >> 16) & 0x3f;
		(*nrows) = NROWS(info_reg_l2c);
		return info_reg_l2c;

	case AMBAPP_GAISLER_MEMSCRUB: (*nrows) = NROWS(info_reg_memscrub);
		return info_reg_memscrub;

	case AMBAPP_GAISLER_LEON3DSU:
	case AMBAPP_GAISLER_DSUCTRL:
	case AMBAPP_GAISLER_LEON4DSU: ctx->count[INFO_REG_CNT_CPUS] = info_reg_cpus(devs, n);

		if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_dsu_740);
			return info_reg_dsu_740;
		}

		(*nrows) = NROWS(info_reg_dsu_712);
		return info_reg_dsu_712;

	case AMBAPP_GAISLER_AHBTRACE: (*nrows) = NROWS(info_reg_ahbtrace);
		return info_reg_ahbtrace;

	case AMBAPP_GAISLER_DDRSDMUX: (*nrows) = NROWS(info_reg_ddrsdmux);
		return info_reg_ddrsdmux;

	case AMBAPP_GAISLER_DDRSP:
	case AMBAPP_GAISLER_SDCTRL64: (*nrows) = NROWS(info_reg_ddrspa);
		return info_reg_ddrspa;

	case AMBAPP_GAISLER_FTMCTRL: if (dev->ver >= 2) {
			(*nrows) = NROWS(info_reg_ftmctrl_v2);
			return info_reg_ftmctrl_v2;
		}

		(*nrows) = NROWS(info_reg_ftmctrl_v1);
		return info_reg_ftmctrl_v1;

	case AMBAPP_GAISLER_SPWROUTER: val = ioread32(base + 0xa00);
		ctx->count[INFO_REG_CNT_PORTS] = ((val >> 27) & 0x1f) + ((val >> 22) & 0x1f);
		(*nrows) = NROWS(info_reg_router);
		return info_reg_router;

	case AMBAPP_GAISLER_APBUART: if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_uart_740);
			return info_reg_uart_740;
		}

		(*nrows) = NROWS(info_reg_uart_712);
		return info_reg_uart_712;

	case AMBAPP_GAISLER_GPIO: if (dev->ver < 3) {
			(*nrows) = NROWS(info_reg_gpio_v0);
			return info_reg_gpio_v0;
		}

		val = ioread32(base + 0x1c);
		ctx->count[INFO_REG_CNT_PULSE] = !!(val & (1U << 18));

		(*nrows) = NROWS(info_reg_gpio_v3);
		return info_reg_gpio_v3;

	case AMBAPP_GAISLER_IRQMP: val = ioread32(base + 0x10);
		ctx->count[INFO_REG_CNT_IRQCPU] = ((val >> 28) & 0xf) + 1;

		if (dev->ver >= 4) {
			ctx->count[INFO_REG_CNT_IRQCTRL] = ctx->count[INFO_REG_CNT_IRQCPU];
			(*nrows) = NROWS(info_reg_irqmp_v4);
			return info_reg_irqmp_v4;
		}

		(*nrows) = NROWS(info_reg_irqmp_v3);
		return info_reg_irqmp_v3;

	case AMBAPP_GAISLER_GPTIMER: val = ioread32(base + 0x08);
		ctx->count[INFO_REG_CNT_TIMERS] = val & 7;

		if (dev->ver >= 1) {
			(*nrows) = NROWS(info_reg_gptimer_v1);
			return info_reg_gptimer_v1;
		}

		(*nrows) = NROWS(info_reg_gptimer_v0);
		return info_reg_gptimer_v0;

	case AMBAPP_GAISLER_GRTIMER: val = ioread32(base + 0x08);
		ctx->count[INFO_REG_CNT_TIMERS] = val & 7;
		(*nrows) = NROWS(info_reg_grtimer);
		return info_reg_grtimer;

	case AMBAPP_GAISLER_SPICTRL: (*nrows) = NROWS(info_reg_spi);
		return info_reg_spi;

	case AMBAPP_GAISLER_I2CMST: (*nrows) = NROWS(info_reg_i2c);
		return info_reg_i2c;

	case AMBAPP_GAISLER_CLKGATE: if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_grcg_740);
			return info_reg_grcg_740;
		}

		(*nrows) = NROWS(info_reg_grcg_712);
		return info_reg_grcg_712;

	case AMBAPP_GAISLER_AHBSTAT: if (dev->ver >= 1) {
			(*nrows) = NROWS(info_reg_ahbstat_v1);
			return info_reg_ahbstat_v1;
		}

		(*nrows) = NROWS(info_reg_ahbstat);
		return info_reg_ahbstat;

	case AMBAPP_GAISLER_GPREG: if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_gpreg_740);
			return info_reg_gpreg_740;
		}

		(*nrows) = NROWS(info_reg_gpreg_712);
		return info_reg_gpreg_712;

	case AMBAPP_GAISLER_GPREGBANK: (*nrows) = NROWS(info_reg_gpregbank);
		return info_reg_gpregbank;

	case AMBAPP_GAISLER_SPWTDP: (*nrows) = NROWS(info_reg_spwtdp);
		return info_reg_spwtdp;

	case AMBAPP_GAISLER_FTAHBRAM: (*nrows) = NROWS(info_reg_ahbram);
		return info_reg_ahbram;

	case AMBAPP_GAISLER_ETHMAC: if (target_get_connected_cpu_type() == GR740) {
			(*nrows) = NROWS(info_reg_greth_740);
			return info_reg_greth_740;
		}

		(*nrows) = NROWS(info_reg_greth_712);
		return info_reg_greth_712;
	}

	return NULL;
}


static void info_reg_name(const char *fmt, const uint32_t *stack, uint32_t depth, char *out, size_t size)
{
	uint32_t i;
	uint32_t n;
	uint32_t o;
	uint32_t val;
	uint32_t width;

	bool sub;
	bool zero;

	const char *pad;

	char spec[16];


	i = 0;
	o = 0;

	while (fmt[i] && o + 1 < size) {
		if (fmt[i] != '%') {
			out[o++] = fmt[i++];
			continue;
		}

		i++;
		width = 0;
		zero = false;

		if (fmt[i] == '0') {
			zero = true;
			i++;
		}

		while (fmt[i] >= '0' && fmt[i] <= '9') {
			width = width * 10 + (uint32_t)(fmt[i] - '0');
			i++;
		}

		sub = fmt[i] == 'v';
		if (fmt[i] != 'u' && !sub) {
			out[o++] = '%';
			continue;
		}

		if (!depth)
			val = 0;
		else if (sub)
			val = stack[depth - 1];
		else
			val = stack[0];

		i++;

		if (!width)
			width = 1;

		if (zero)
			pad = "0";
		else
			pad = "";

		snprintf(spec, sizeof(spec), "%%%s%u" "u", pad, width);
		n = (uint32_t)snprintf(out + o, size - o, spec, val);
		if (n >= size - o)
			o = (uint32_t)size - 1;
		else
			o += n;
	}

	out[o] = '\0';
}


static void info_reg_print_fields(uint32_t val, const struct info_reg_field *fields,
				  uint32_t nfields, bool list)
{
	uint32_t i;
	uint32_t mask;
	uint32_t width;

	char bits[16];
	char range[16];


	for (i = 0; i < nfields; i++) {
		width = (uint32_t)fields[i].msb - fields[i].lsb + 1;
		if (width >= 32)
			mask = 0xffffffff;
		else
			mask = (1U << width) - 1;

		if (fields[i].msb == fields[i].lsb) {
			snprintf(bits, sizeof(bits), "%2u", fields[i].msb);
		} else {
			snprintf(range, sizeof(range), "%u:%u", fields[i].msb, fields[i].lsb);
			snprintf(bits, sizeof(bits), "%4s", range);
		}

		if (list) {
			printf("      %-12s%-22s%-39s\n", bits, fields[i].name, fields[i].desc);
		} else {
			printf("      %-7s%-22s0x%-18x%-39s\n", bits,
			       fields[i].name, (val >> fields[i].lsb) & mask, fields[i].desc);
		}
	}
}


static void info_reg_header(struct info_reg_out *out)
{
	if (out->entry == out->last)
		return;

	printf("  %-11s%s  %s\n", out->instance, out->vendor, out->header);
	out->last    = out->entry;
	out->pending = false;
}


static void info_reg_emit(struct info_reg_out *out, uint32_t off,
			  const char *name, const char *short_name,
			  const struct info_reg_field *fields,
			  uint32_t nfields, bool no_addr, bool verbose)
{
	uint32_t val;


	info_reg_header(out);

	if (out->pending) {
		printf("\n");
		out->pending = false;
	}

	if (out->list) {
		if (no_addr)
			printf("                  %-22s%-39s\n", short_name, name);
		else
			printf("      0x%08x  %-22s%-39s\n", off, short_name, name);

		if (!verbose || !fields)
			return;

		info_reg_print_fields(0, fields, nfields, true);
		out->pending = true;
		return;
	}

	if (out->constant) {
		val = (uint32_t)out->value;
	} else if (out->asi) {
		if (off >= DSU_ASI_ACCESS)
			val = dsu_asi_read(out->cpu, off - DSU_ASI_ACCESS);
		else
			val = ioread32(dsu_get_base(out->cpu) + off);
	} else {
		val = ioread32(off);
	}

	if (no_addr) {
		if (out->constant) {
			printf("                  %-40s0x%08llx\n", name,
			       (unsigned long long)out->value);
		} else {
			printf("                  %-40s0x%08x\n", name, val);
		}
	} else {
		if (out->constant) {
			printf("      0x%08x  %-40s0x%08llx\n", off, name,
			       (unsigned long long)out->value);
		} else {
			printf("      0x%08x  %-40s0x%08x\n", off, name, val);
		}
	}

	if (!verbose || !fields)
		return;

	info_reg_print_fields(val, fields, nfields, false);
	out->pending = true;
}


static bool info_reg_match(const char *short_name, const char *sel, bool *exact)
{
	size_t len;


	(*exact) = false;

	if (!sel)
		return true;

	if (!strcmp(short_name, sel)) {
		(*exact) = true;
		return true;
	}

	len = strlen(sel);

	return !strncmp(short_name, sel, len) && short_name[len] == ':' &&
	       short_name[len + 1] == ':';
}


static void info_reg_walk(const struct info_reg_row *rows, uint32_t nrows,
			  const struct info_reg_ctx *ctx, uint32_t base,
			  bool all, bool verbose, uint32_t *stack,
			  uint32_t depth, struct info_reg_out *out)
{
	uint32_t d;
	uint32_t i;
	uint32_t j;
	uint32_t n;
	uint32_t off;

	bool exact;
	bool match;

	char name[80];
	char short_name[80];


	for (i = 0; i < nrows; i++) {
		const struct info_reg_row *row;


		row = &rows[i];

		n = ctx->count[row->count];
		if (!n)
			continue;

		if (row->hidden && !all && !out->sel) {
			if (!row->sub)
				continue;

			n = 1;
		}

		for (j = 0; j < n; j++) {
			if (row->sub) {
				stack[depth] = row->first + j;
				info_reg_walk(row->sub, row->nsub, ctx, base + row->off +
					      row->stride * j, all, verbose, stack, depth + 1, out);
				continue;
			}

			off = base + row->off + row->stride * j;
			d = depth;

			if (row->count != INFO_REG_CNT_ONE) {
				stack[depth] = row->first + j;
				d++;
			}

			short_name[0] = '\0';

			if (row->short_name) {
				info_reg_name(row->short_name, stack, d,
					      short_name, sizeof(short_name));
			}

			if (out->sel) {
				if (!row->short_name)
					continue;

				match = info_reg_match(short_name, out->sel, &exact);
				if (!match)
					continue;

				if (row->list_only && !out->list) {
					info_reg_header(out);
					continue;
				}

				if (row->hidden && !all && !exact)
					continue;
			} else if (row->list_only && !out->list) {
				continue;
			}

			info_reg_name(row->name, stack, d, name, sizeof(name));
			info_reg_emit(out, off, name, short_name, row->fields,
				      row->nfields, row->no_addr, verbose);
		}
	}
}


static uint32_t info_reg_base(const struct ambapp_dev *devs, uint32_t n, const struct info_sys_entry *entry)
{
	const struct ambapp_dev *dev;


	if (entry->apb < n)
		return info_sys_apb_base(devs, n, entry);

	dev = &devs[entry->i];
	if (dev->type == AMBAPP_VISIT_AHBSLAVE) {
		if (dev->base)
			return dev->base;

		return dev->bar[0].start;
	}

	if (entry->slv < n)
		return devs[entry->slv].base;

	return dev->base;
}


static void info_reg_selector(const char *selector, char *dev, size_t dev_size, char *reg, size_t reg_size)
{
	size_t end;
	size_t len;

	const char *colon;


	colon = strchr(selector, ':');
	if (colon)
		len = (size_t)(colon - selector);
	else
		len = strlen(selector);

	if (len >= dev_size)
		len = dev_size - 1;

	memcpy(dev, selector, len);
	dev[len] = '\0';

	reg[0] = '\0';

	if (!colon)
		return;

	colon++;
	if ((*colon) == ':')
		colon++;

	end = strlen(colon);
	while (end && colon[end - 1] == ':')
		end--;

	if (end >= reg_size)
		end = reg_size - 1;

	memcpy(reg, colon, end);
	reg[end] = '\0';
}


static void info_reg_device(const struct ambapp_dev *devs, uint32_t n,
			    const struct info_sys_entry *entry,
			    bool all, bool verbose, bool selected, struct info_reg_out *out)
{
	uint32_t base;
	uint32_t nrows;

	struct info_reg_ctx ctx;

	const struct ambapp_dev *dev;

	const struct info_reg_row *rows;

	uint32_t stack[4];


	memset(stack, 0, sizeof(stack));

	dev = &devs[entry->i];
	base = info_reg_base(devs, n, entry);

	out->instance = entry->name;
	out->vendor   = info_sys_vendor(dev->vendor);
	out->asi      = false;
	out->cpu      = 0;

	if (info_reg_is_cpu(dev)) {
		out->asi = true;
		out->cpu = info_reg_cpus(devs, entry->i);
		base = 0;
		dsu_set_asi_reg(out->cpu, 0x02);
	}

	if (info_sys_entry_disabled(devs, n, entry)) {
		if (!selected)
			return;

		printf("  %s\n", info_sys_device_name(dev->vendor, dev->device));
		printf("      Device is clockgated\n");
		return;
	}

	rows = info_reg_rows(devs, n, dev, base, &ctx, &nrows);
	if (!rows) {
		if (selected)
			printf("  Device not found!\n");

		return;
	}

	out->entry  = entry;
	out->header = info_sys_device_name(dev->vendor, dev->device);

	info_reg_walk(rows, nrows, &ctx, base, all, verbose, stack, 0, out);
}


static const struct info_sys_entry *info_reg_find(const struct info_sys_entry *entries, uint32_t n,
						  const char *name)
{
	uint32_t i;


	for (i = 0; i < n; i++) {
		if (!strcmp(entries[i].name, name))
			return &entries[i];
	}

	return NULL;
}


/**
 * @brief print the registers of the connected target devices
 * @param selectors device selectors, or NULL for every device
 * @param count number of device selectors
 * @param first_required report a first selector that does not resolve
 * @param all also print the registers hidden from the default set
 * @param verbose also print the decoded fields of every register
 * @param list print the register short names and read no value
 *
 * A device selector is the instance name printed by 'info sys', optionally
 * followed by one or two colons and a register short name. The register
 * short name selects a single register, or a group when it is a '::'
 * separated prefix of the register name. The full listing skips the devices
 * without a register driver and the devices whose clock gate is closed; an
 * explicitly selected device is reported even when it is disabled.
 */

void info_reg(const char *const *selectors, uint32_t count,
	      bool first_required, bool all, bool verbose, bool list)
{
	uint32_t e;
	uint32_t i;
	uint32_t n;

	struct info_reg_out out;

	const struct info_sys_entry *entry;

	char reg[80];
	char name[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];
	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);

	memset(&out, 0, sizeof(out));
	out.list = list;

	if (!selectors || !count) {
		for (i = 0; i < e; i++)
			info_reg_device(devs, n, &entries[i], all, verbose, false, &out);

		return;
	}

	for (i = 0; i < count; i++) {
		info_reg_selector(selectors[i], name, sizeof(name), reg, sizeof(reg));

		entry = info_reg_find(entries, e, name);
		if (!entry) {
			if (!i && first_required) {
				printf("  Device not found!\n");
				return;
			}

			continue;
		}

		if (reg[0])
			out.sel = reg;
		else
			out.sel = NULL;

		info_reg_device(devs, n, entry, all, verbose, true, &out);
	}
}


/**
 * @brief print the registers of the connected target devices from constants
 * @param selectors device selectors, one per pair
 * @param values constant values, one per pair
 * @param count number of pairs
 * @param all also print the registers hidden from the default set
 * @param verbose also print the decoded fields of every register
 * @param list print the register short names and read no value
 *
 * Every pair prints the selected registers with the given constant in place
 * of a target read. A device or register that does not resolve is silent,
 * the devices whose clock gate is closed are printed, and the block header
 * is repeated only when the device of a printed register changes.
 */

void info_reg_x(const char *const *selectors, const uint64_t *values,
		uint32_t count, bool all, bool verbose, bool list)
{
	uint32_t e;
	uint32_t i;
	uint32_t n;

	struct info_reg_out out;

	const struct info_sys_entry *entry;

	char reg[80];
	char name[32];

	struct ambapp_dev devs[AMBAPP_IDENT_MAX];
	struct info_sys_entry entries[AMBAPP_IDENT_MAX];


	n = info_sys_collect(devs, AMBAPP_IDENT_MAX);
	e = info_sys_build(devs, n, entries);

	memset(&out, 0, sizeof(out));
	out.list     = list;
	out.constant = true;

	for (i = 0; i < count; i++) {
		info_reg_selector(selectors[i], name, sizeof(name), reg, sizeof(reg));

		entry = info_reg_find(entries, e, name);
		if (!entry) {
			if (!i) {
				printf("  Device not found!\n");
				return;
			}

			continue;
		}

		if (reg[0])
			out.sel = reg;
		else
			out.sel = NULL;

		out.value = values[i];
		info_reg_device(devs, n, entry, all, verbose, false, &out);
	}
}
