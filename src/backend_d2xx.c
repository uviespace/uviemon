/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    backend_d2xx.c
 *
 * @brief D2XX transport backend
 *
 * The USB cable operations for MPSSE-capable FTDI serialisers through
 * the proprietary D2XX driver.
 */

#include <ftd2xx.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <backend.h>
#include <backend_config.h>
#include <mpsse.h>


static FT_HANDLE ft_handle;

static uint32_t device_index;


static jtag_status status_from_ft(FT_STATUS ft_status)
{
	if (ft_status == FT_OK)
		return JTAG_STATUS_OK;

	if (ft_status == FT_INVALID_PARAMETER)
		return JTAG_STATUS_INVALID_PARAMETER;

	return JTAG_STATUS_IO_ERROR;
}


static jtag_status open_device(uint32_t index)
{
	FT_STATUS ft_status;


	ft_status = FT_Open(index, &ft_handle);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error opening device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status print_driver_version(void)
{
	unsigned long build_ver;
	unsigned long major_ver;
	unsigned long minor_ver;

	DWORD driver_version;

	FT_STATUS ft_status;


	ft_status = FT_GetDriverVersion(ft_handle, &driver_version);
	if (ft_status != FT_OK) {
		fprintf(stderr, "Error getting the driver version of device %u\n", (uint32_t)device_index);

		return status_from_ft(ft_status);
	}

	major_ver = (driver_version >> 16) & 0xFF;
	minor_ver = (driver_version >>  8) & 0xFF;
	build_ver = (driver_version >>  0) & 0xFF;

	printf("Device driver version: %lu.%lu.%lu\n", major_ver, minor_ver, build_ver);

	return JTAG_STATUS_OK;
}


static jtag_status reset_device(void)
{
	FT_STATUS ft_status;


	ft_status = FT_ResetDevice(ft_handle);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error resetting device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status set_transfer_sizes(void)
{
	FT_STATUS ft_status;


	ft_status = FT_SetUSBParameters(ft_handle, FTDI_USB_TRANSFER_CHUNK_SIZE,
					FTDI_USB_TRANSFER_CHUNK_SIZE);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error setting USB parameters on device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status purge_rx_tx_buffers(void)
{
	FT_STATUS ft_status;


	ft_status = FT_Purge(ft_handle, FT_PURGE_RX | FT_PURGE_TX);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error purging the USB buffers on device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status set_usb_timeouts(void)
{
	FT_STATUS ft_status;


	ft_status = FT_SetTimeouts(ft_handle, FTDI_USB_TIMEOUT_MS, FTDI_USB_TIMEOUT_MS);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error setting timeouts on device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status set_latency_timer(void)
{
	FT_STATUS ft_status;


	ft_status = FT_SetLatencyTimer(ft_handle, FTDI_LATENCY_TIMER_MS);
	if (ft_status != FT_OK)
		fprintf(stderr, "Error setting latency timer on device %u\n", (uint32_t)device_index);

	return status_from_ft(ft_status);
}


static jtag_status enable_mpsse_mode(void)
{
	FT_STATUS ft_status;

	jtag_status ret;


	ft_status = FT_SetBitMode(ft_handle, 0x0, FT_BITMODE_RESET);
	if (ft_status != FT_OK) {
		fprintf(stderr, "Error setting bit mode reset on device %u\n", (uint32_t)device_index);
		ret = status_from_ft(ft_status);
		goto error;
	}

	ft_status = FT_SetBitMode(ft_handle, 0x0, FT_BITMODE_MPSSE);
	if (ft_status != FT_OK) {
		fprintf(stderr, "Error setting MPSSE mode on device %u\n", (uint32_t)device_index);
		ret = status_from_ft(ft_status);
		goto error;
	}

	sleep(FTDI_MODE_SETTLE_DELAY_S);

	return JTAG_STATUS_OK;

error:
	return ret;
}


static jtag_status d2xx_open(uint32_t index)
{
	jtag_status ret;


	device_index = index;

	ret = open_device(device_index);
	if (ret)
		goto exit;

	ret = print_driver_version();
	if (ret)
		goto error;

	ret = reset_device();
	if (ret)
		goto error;

	ret = set_transfer_sizes();
	if (ret)
		goto error;

	ret = purge_rx_tx_buffers();
	if (ret)
		goto error;

	ret = set_usb_timeouts();
	if (ret)
		goto error;

	ret = set_latency_timer();
	if (ret)
		goto error;

	ret = enable_mpsse_mode();
	if (ret)
		goto error;

exit:
	return ret;

error:
	FT_Close(ft_handle);
	return ret;
}


static void d2xx_close(void)
{
	/* reset the device before closing the handle */
	FT_SetBitMode(ft_handle, 0x0, FT_BITMODE_RESET);
	FT_ResetDevice(ft_handle);

	FT_Close(ft_handle);
}


static jtag_status set_loopback(bool on)
{
	uint8_t cmd;

	DWORD n_sent;
	DWORD n_queued;

	FT_STATUS ft_status;

	jtag_status ret;


	if (on)
		cmd = MPSSE_LOOPBACK_ON;
	else
		cmd = MPSSE_LOOPBACK_OFF;

	ft_status = FT_Write(ft_handle, &cmd, 1, &n_sent);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	/* the receive queue shall be empty after the mode switch */
	ft_status = FT_GetQueueStatusEx(ft_handle, &n_queued);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	if (n_queued != 0) {
		fprintf(stderr, "Error - MPSSE receive buffer should be empty: %lu\n",
			(unsigned long)n_queued);
		ret = JTAG_STATUS_IO_ERROR;
		goto error;
	}

	return JTAG_STATUS_OK;

error:
	return ret;
}


static jtag_status d2xx_sync(void)
{
	size_t i;

	bool echoed;

	DWORD n_read;
	DWORD n_sent;
	DWORD n_queued;

	FT_STATUS ft_status;

	jtag_status ret;

	uint8_t in_buf[8];
	uint8_t out_buf[8];


	memset(in_buf,  0, sizeof(in_buf));
	memset(out_buf, 0, sizeof(out_buf));

	out_buf[0] = MPSSE_BAD_OPCODE;

	ret = set_loopback(true);
	if (ret)
		goto error;

	ft_status = FT_Write(ft_handle, out_buf, 1, &n_sent);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	/* wait until the answer arrives in the receive queue */
	do {
		ft_status = FT_GetQueueStatus(ft_handle, &n_queued);
	} while (n_queued == 0 && ft_status == FT_OK); /* or timeout */

	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	if (n_queued > sizeof(in_buf))
		n_queued = sizeof(in_buf);

	ft_status = FT_Read(ft_handle, in_buf, n_queued, &n_read);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	/* the sync answer is 0xFA 0xAB, maybe embedded in a longer reply */
	echoed = false;
	for (i = 0; i + 1 < n_read; i++) {
		if (in_buf[i] == MPSSE_BAD_OPCODE_ECHO && in_buf[i + 1] == MPSSE_BAD_OPCODE) {
			echoed = true;
			break;
		}
	}

	if (!echoed) {
		fprintf(stderr, "Error while synchronizing the MPSSE\n");
		ret = JTAG_STATUS_IO_ERROR;
		goto error;
	}

	return set_loopback(false);

error:
	set_loopback(false);
	return ret;
}


static jtag_status d2xx_write(const uint8_t *buf, uint32_t len, uint32_t *sent)
{
	DWORD n_sent;

	FT_STATUS ft_status;


	ft_status = FT_Write(ft_handle, (void *)buf, len, &n_sent);

	(*sent) = n_sent;

	return status_from_ft(ft_status);
}


static jtag_status read_data(uint8_t *buf, uint32_t size, uint32_t *bytes_read)
{
	DWORD n_queued;
	DWORD n_returned;

	FT_STATUS ft_status;

	jtag_status ret;


	/* get whatever the cable has delivered so far */
	ft_status = FT_GetQueueStatusEx(ft_handle, &n_queued);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	if (n_queued == 0) {
		(*bytes_read) = 0;
		return JTAG_STATUS_OK;
	}

	if (n_queued > size)
		n_queued = size;

	ft_status = FT_Read(ft_handle, buf, n_queued, &n_returned);
	if (ft_status != FT_OK) {
		ret = status_from_ft(ft_status);
		goto error;
	}

	(*bytes_read) = n_returned;

	return JTAG_STATUS_OK;

error:
	return ret;
}


static uint32_t devices_count(void)
{
	DWORD num_devs;

	FT_STATUS ft_status;


	ft_status = FT_CreateDeviceInfoList(&num_devs);
	if (ft_status != FT_OK) {
		fprintf(stderr, "Error counting the attached devices\n");

		return 0;
	}

	return num_devs;
}


static void list_devices(void)
{
	uint32_t i;
	uint32_t num_devs;

	DWORD id;
	DWORD type;
	DWORD flags;
	DWORD loc_id;

	FT_STATUS ft_status;

	char desc[64];
	char serial[16];


	num_devs = devices_count();

	printf("Number of devices: %u\n\n", (uint32_t)num_devs);

	for (i = 0; i < num_devs; i++) {
		memset(desc, 0, sizeof(desc));
		ft_status = FT_GetDeviceInfoDetail(i, &flags, &type, &id,
						  &loc_id, serial, desc,
						  NULL);
		if (ft_status == FT_OK) {
			if (strlen(desc) != 0) {
				printf("%u) %s (S/N: %s | ID: %#010lx)\n",
				       (uint32_t)i, desc, serial,
				       (unsigned long)id);
			} else {
				printf("%u) -- unable to claim device --\n",
				       (uint32_t)i);
			}
		} else {
			fprintf(stderr, "Error getting device info for device %u\n", (uint32_t)i);
		}
	}

	printf("\nUse --jtag-cable <num> to select a device\n");
}


static void show_info(void)
{
	DWORD version;

	FT_STATUS ft_status;


	ft_status = FT_GetLibraryVersion(&version);
	if (ft_status != FT_OK) {
		printf("Error getting the library version\n");

		return;
	}

	printf("FTDI library version: %x.%x.%x\n",
	       (uint32_t)((version >> 16) & 0xFF),
	       (uint32_t)((version >> 8) & 0xFF),
	       (uint32_t)(version & 0xFF));
}


struct ftdi_backend ftdi_backend_d2xx = {
	"d2xx", d2xx_open, d2xx_close, d2xx_sync, d2xx_write, read_data,
	devices_count, list_devices, show_info
};
