/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    info_sys.h
 *
 * @brief per-device system device report
 *
 * Console commands of the AMBA plug and play identification: prints the
 * installed components either as one-line kernel-style records (ambapp_list,
 * the 'ambapp' console command) or as the per-device report (info_sys, the
 * 'info sys' console command).
 */

#ifndef INFO_SYS_H
#define INFO_SYS_H

#include <stdbool.h>
#include <stdint.h>


struct ambapp_dev;

struct info_sys_entry {
	uint32_t i;
	uint32_t mst;
	uint32_t slv;
	uint32_t merge;
	uint32_t apb;
	uint32_t num;
	char name[32];
};

void ambapp_list(void);
void info_sys(const char *const *names, uint32_t count, bool list);
uint32_t info_sys_collect(struct ambapp_dev *devs, uint32_t max);
uint32_t info_sys_build(const struct ambapp_dev *devs, uint32_t n, struct info_sys_entry *entries);
uint32_t info_sys_apb_base(const struct ambapp_dev *devs, uint32_t n, const struct info_sys_entry *entry);
bool info_sys_entry_disabled(const struct ambapp_dev *devs, uint32_t n, const struct info_sys_entry *entry);
const char *info_sys_vendor(uint8_t vendor);
const char *info_sys_device_name(uint8_t vendor, uint16_t device);
uint32_t info_sys_scan_root(void);

#endif /* INFO_SYS_H */
