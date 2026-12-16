/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    backend_ftdi.c
 *
 * @brief libftdi1 transport backend
 *
 * The USB cable operations for MPSSE-capable FTDI serialisers through
 * the open-source libftdi1 driver.
 */

#include <libftdi1/ftdi.h>
#include <libusb-1.0/libusb.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <backend.h>
#include <backend_config.h>
#include <mpsse.h>


static struct ftdi_context *ftdi;

static uint32_t device_index;


static jtag_status allocate_context(void)
{
	ftdi = ftdi_new();
	if (ftdi == NULL) {
		fprintf(stderr, "Failed to allocate the FTDI context\n");

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status select_interface(uint8_t interface)
{
	int res;


	if (interface > INTERFACE_D - INTERFACE_A) {
		fprintf(stderr, "Device %u has no interface %c\n",
			(uint32_t)device_index, 'A' + interface);

		return JTAG_STATUS_INVALID_PARAMETER;
	}

	res = ftdi_set_interface(ftdi, (enum ftdi_interface)(INTERFACE_A + interface));
	if (res < 0) {
		fprintf(stderr, "Failed to set interface on device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static int device_interface_count(libusb_device *dev)
{
	int res;
	int interfaces;

	struct libusb_config_descriptor *config;


	res = libusb_get_config_descriptor(dev, 0, &config);
	if (res != LIBUSB_SUCCESS)
		return 1;

	interfaces = config->bNumInterfaces;
	libusb_free_config_descriptor(config);

	if (interfaces < 1)
		return 1;

	return interfaces;
}


static jtag_status open_device(uint32_t index)
{
	int res;

	uint8_t interface;

	uint32_t idx;
	uint32_t interfaces;

	jtag_status status;

	struct ftdi_device_list *cur;
	struct ftdi_device_list *devlist;

	libusb_device *dev;


	dev = NULL;
	interface = 0;
	devlist = NULL;

	res = ftdi_usb_find_all(ftdi, &devlist, 0, 0);
	if (res < 0) {
		fprintf(stderr, "Failed to enumerate attached devices: %s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	idx = index;
	for (cur = devlist; cur != NULL; cur = cur->next) {
		interfaces = (uint32_t)device_interface_count(cur->dev);
		if (idx < interfaces) {
			dev = cur->dev;
			interface = (uint8_t)idx;
			break;
		}

		idx -= interfaces;
	}

	if (dev == NULL) {
		fprintf(stderr, "Cannot open the device number %u\n", (uint32_t)device_index);
		ftdi_list_free(&devlist);

		return JTAG_STATUS_IO_ERROR;
	}

	status = select_interface(interface);
	if (status != JTAG_STATUS_OK) {
		ftdi_list_free(&devlist);

		return status;
	}

	res = ftdi_usb_open_dev(ftdi, dev);
	ftdi_list_free(&devlist);

	if (res < 0) {
		fprintf(stderr, "Cannot open the device number %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status reset_device(void)
{
	int res;


	res = ftdi_usb_reset(ftdi);
	if (res < 0) {
		fprintf(stderr, "Failed to reset device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status set_transfer_sizes(void)
{
	int res;


	res = ftdi_write_data_set_chunksize(ftdi, FTDI_USB_TRANSFER_CHUNK_SIZE);
	if (res == 0)
		res = ftdi_read_data_set_chunksize(ftdi, FTDI_USB_TRANSFER_CHUNK_SIZE);

	if (res < 0) {
		fprintf(stderr,
			"Failed to set USB parameters on device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status set_usb_timeouts(void)
{
	ftdi->usb_read_timeout  = FTDI_USB_TIMEOUT_MS;
	ftdi->usb_write_timeout = FTDI_USB_TIMEOUT_MS;

	return JTAG_STATUS_OK;
}


static jtag_status set_latency_timer(void)
{
	int res;


	res = ftdi_set_latency_timer(ftdi, FTDI_LATENCY_TIMER_MS);
	if (res < 0) {
		fprintf(stderr,
			"Failed to set the latency timer on device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status enable_mpsse_mode(void)
{
	int res;


	res = ftdi_set_bitmode(ftdi, 0x00, BITMODE_RESET);
	if (res < 0) {
		fprintf(stderr,
			"Failed to set bit mode reset on device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	res = ftdi_set_bitmode(ftdi, 0x00, BITMODE_MPSSE);
	if (res < 0) {
		fprintf(stderr,
			"Failed to set bit mode MPSSE on device %u: %s\n",
			(uint32_t)device_index, ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	sleep(FTDI_MODE_SETTLE_DELAY_S);

	return JTAG_STATUS_OK;
}


static jtag_status ftdi_open(uint32_t index)
{
	jtag_status status;


	device_index = index;

	status = allocate_context();
	if (status != JTAG_STATUS_OK)
		return status;

	status = open_device(index);
	if (status != JTAG_STATUS_OK) {
		ftdi_free(ftdi);

		return status;
	}

	printf("Configuring port... ");

	status = reset_device();
	if (status == JTAG_STATUS_OK)
		status = set_transfer_sizes();

	if (status == JTAG_STATUS_OK)
		status = set_usb_timeouts();

	if (status == JTAG_STATUS_OK)
		status = set_latency_timer();

	if (status == JTAG_STATUS_OK)
		status = enable_mpsse_mode();

	if (status != JTAG_STATUS_OK) {
		ftdi_usb_close(ftdi);
		ftdi_free(ftdi);

		return status;
	}

	printf("done.\n");

	return JTAG_STATUS_OK;
}


static void ftdi_close(void)
{
	/* reset device before closing handle, good practice */
	ftdi_set_bitmode(ftdi, 0x00, BITMODE_RESET);
	ftdi_usb_reset(ftdi);

	/* close device */
	ftdi_usb_close(ftdi);
	ftdi_free(ftdi);
}


static jtag_status ftdi_sync(void)
{
	int res;

	size_t i;

	bool command_echoed;

	uint8_t in_buf[8];
	uint8_t out_buf[8];


	memset(in_buf,  0, sizeof(in_buf));
	memset(out_buf, 0, sizeof(out_buf));
	out_buf[0] = MPSSE_LOOPBACK_ON;

	/* enable internal loop-back */
	res = ftdi_write_data(ftdi, out_buf, 1);
	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	/* check receive buffer - it should be empty */
	res = ftdi_read_data(ftdi, in_buf, sizeof(in_buf));
	if (res == LIBUSB_ERROR_TIMEOUT || res == LIBUSB_ERROR_INTERRUPTED)
		res = 0;

	if (res != 0) {
		if (res < 0) {
			fprintf(stderr, "Error - MPSSE receive buffer "
				"should be empty: %s\n",
				libusb_strerror(res));
		} else {
			fprintf(stderr, "Error - MPSSE receive buffer "
				"should be empty: %d\n", res);
		}

		return JTAG_STATUS_IO_ERROR;
	}

	/* synchronize the MPSSE by sending a bogus opcode (0xAB),
	 * the MPSSE will respond with "Bad Command" (0xFA) followed by
	 * the bogus opcode itself.
	 */
	out_buf[0] = MPSSE_BAD_OPCODE;

	/* send the bad command */
	res = ftdi_write_data(ftdi, out_buf, 1);
	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	do {
		res = ftdi_read_data(ftdi, in_buf, sizeof(in_buf));
		if (res == LIBUSB_ERROR_TIMEOUT || res == LIBUSB_ERROR_INTERRUPTED)
			res = 0;

	} while (res == 0);

	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	command_echoed = false;
	for (i = 0; i + 1 < (size_t)res; i++) {
		if (in_buf[i] == MPSSE_BAD_OPCODE_ECHO && in_buf[i + 1] == MPSSE_BAD_OPCODE) {
			command_echoed = true;
			break;
		}
	}

	if (!command_echoed) {
		fprintf(stderr, "Error while synchronizing the MPSSE\n");

		return JTAG_STATUS_IO_ERROR;
	}

	/* disable internal loop-back */
	out_buf[0] = MPSSE_LOOPBACK_OFF;
	res = ftdi_write_data(ftdi, out_buf, 1);
	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	res = ftdi_read_data(ftdi, in_buf, sizeof(in_buf));
	if (res == LIBUSB_ERROR_TIMEOUT || res == LIBUSB_ERROR_INTERRUPTED)
		res = 0;

	if (res != 0) {
		if (res < 0) {
			fprintf(stderr, "Error - MPSSE receive buffer should be empty: %s\n",
				libusb_strerror(res));
		} else {
			fprintf(stderr, "Error - MPSSE receive buffer should be empty: %d\n", res);
		}

		return JTAG_STATUS_IO_ERROR;
	}

	return JTAG_STATUS_OK;
}


static jtag_status ftdi_write(const uint8_t *buf, uint32_t len, uint32_t *sent)
{
	int res;


	res = ftdi_write_data(ftdi, (uint8_t *)buf, len);
	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));
		(*sent) = 0;

		return JTAG_STATUS_IO_ERROR;
	}

	(*sent) = (uint32_t)res;

	return JTAG_STATUS_OK;
}


static jtag_status read_data(uint8_t *buf, uint32_t size, uint32_t *bytes_read)
{
	int res;


	res = ftdi_read_data(ftdi, buf, size);
	if (res == LIBUSB_ERROR_TIMEOUT || res == LIBUSB_ERROR_INTERRUPTED)
		res = 0;

	if (res < 0) {
		fprintf(stderr, "%s\n", ftdi_get_error_string(ftdi));

		return JTAG_STATUS_IO_ERROR;
	}

	(*bytes_read) = (uint32_t)res;

	return JTAG_STATUS_OK;
}


static uint32_t devices_count(void)
{
	int res;

	uint32_t count;

	struct ftdi_context *ctx;

	struct ftdi_device_list *cur;
	struct ftdi_device_list *devlist;


	ctx = ftdi_new();
	if (ctx == NULL) {
		fprintf(stderr, "Failed to grab number of attached devices\n");

		return 0;
	}

	devlist = NULL;

	res = ftdi_usb_find_all(ctx, &devlist, 0, 0);
	if (res < 0) {
		fprintf(stderr,
			"Failed to grab number of attached devices: %s\n",
			ftdi_get_error_string(ctx));
		ftdi_list_free(&devlist);
		ftdi_free(ctx);

		return 0;
	}

	count = 0;
	for (cur = devlist; cur != NULL; cur = cur->next)
		count += (uint32_t)device_interface_count(cur->dev);

	ftdi_list_free(&devlist);
	ftdi_free(ctx);

	return count;
}


static void list_devices(void)
{
	int res;

	uint8_t i;

	uint32_t idx;
	uint32_t count;
	uint32_t interfaces;

	struct ftdi_context *ctx;

	struct ftdi_device_list *cur;
	struct ftdi_device_list *devlist;

	char serial[256];
	char description[256];
	char manufacturer[256];


	ctx = ftdi_new();
	if (ctx == NULL) {
		fprintf(stderr, "Failed to grab number of attached devices\n");

		return;
	}

	devlist = NULL;

	res = ftdi_usb_find_all(ctx, &devlist, 0, 0);
	if (res < 0) {
		fprintf(stderr,
			"Failed to grab number of attached devices: %s\n",
			ftdi_get_error_string(ctx));
		ftdi_list_free(&devlist);
		ftdi_free(ctx);

		return;
	}

	count = 0;
	for (cur = devlist; cur != NULL; cur = cur->next)
		count += (uint32_t)device_interface_count(cur->dev);

	printf("Number of devices: %u\n\n", (uint32_t)count);

	idx = 0;
	for (cur = devlist; cur != NULL; cur = cur->next) {
		memset(manufacturer, 0, sizeof(manufacturer));
		memset(description,  0, sizeof(description));
		memset(serial,       0, sizeof(serial));

		res = ftdi_usb_get_strings(ctx, cur->dev, manufacturer,
					   sizeof(manufacturer),
					   description, sizeof(description),
					   serial, sizeof(serial));

		interfaces = (uint32_t)device_interface_count(cur->dev);
		for (i = 0; i < interfaces; i++) {
			if (strlen(description) != 0) {
				printf("%u) %s %c (S/N: %s)\n", (uint32_t)idx,
				       description, 'A' + i, serial);
			} else if (res == 0) {
				printf("%u) -- unable to claim device --\n", (uint32_t)idx);
			} else {
				fprintf(stderr,
					"Failed to get device info for device %u: %s\n",
					(uint32_t)idx, ftdi_get_error_string(ctx));
			}

			idx++;
		}
	}

	ftdi_list_free(&devlist);
	ftdi_free(ctx);

	printf("\nUse --jtag-cable <num> to select a device\n");
}


static void show_info(void)
{
	struct ftdi_version_info version_info;


	version_info = ftdi_get_library_version();

	printf("FTDI library version: %d.%d.%d\n", version_info.major,
	       version_info.minor, version_info.micro);
}


struct ftdi_backend ftdi_backend_ftdi = {
	"ftdi", ftdi_open, ftdi_close, ftdi_sync, ftdi_write, read_data,
	devices_count, list_devices, show_info
};
