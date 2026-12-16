/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    backend_config.h
 *
 * @brief configuration of the USB transport backends
 *
 * The transport tuning shared by the D2XX and libftdi1 backends: the
 * transfer chunk, the read latency timer, the timeout and the MPSSE
 * mode settle delay of the FT2232H cable.
 */

#ifndef BACKEND_CONFIG_H
#define BACKEND_CONFIG_H

/* USB transfer chunk size in bytes for the read and write directions.
 *
 * 16 KiB is four times the 4 KiB dual-port TX and RX buffer of each
 * FT2232H channel (DS_FT2232H), so libusb bulk transfers always drain a
 * full FIFO cycle per call and the MPSSE bursts the JTAG layer submits
 * (up to 1 KiB per 256-DWORD DSU chunk) are serviced without stalling on
 * a FIFO refill boundary.
 */
#define FTDI_USB_TRANSFER_CHUNK_SIZE 16384

/* MPSSE receive latency timer in ms.
 *
 * The serialiser only flushes its receive FIFO to the host when this
 * timer expires or the FIFO fills up. The 16 ms chip default would
 * make every reply of a read batch wait that long; 1 ms keeps the
 * latency low while staying far below a full FIFO round of 4 KiB.
 */
#define FTDI_LATENCY_TIMER_MS 1

/* USB read and write timeout in ms.
 *
 * 10 ms keeps the single-attempt backend reads responsive when the
 * target does not answer, while staying far below the MPSSE mode
 * settle delay so the chip configuration never races an in-flight
 * bulk transfer.
 */
#define FTDI_USB_TIMEOUT_MS 10

/* Delay in seconds after switching the chip into MPSSE mode.
 *
 * The FT2232H has to drain the USB state change of the bit mode
 * transition before the first MPSSE command can be clocked out.
 * Shortening this delay corrupts the first response stream and makes
 * JTAG runs fail unexpectedly.
 */
#define FTDI_MODE_SETTLE_DELAY_S 1

#endif /* BACKEND_CONFIG_H */
