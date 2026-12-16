/*
 * SPDX-License-Identifier: ESA-PL-2.5
 * Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>
 */

/**
 * @file    mpsse.h
 *
 * @brief MPSSE command opcodes
 *
 * The MPSSE command opcodes of the FTDI high-speed serialiser engine
 * used to drive the JTAG pins of the cable.
 */

#ifndef MPSSE_H
#define MPSSE_H

#define MPSSE_SEND_IMMEDIATE 0x87

#define MPSSE_CLK_BYTES_OUT 0x19

#define MPSSE_CLK_BITS_OUT 0x1B

#define MPSSE_CLK_BYTES_IN 0x28

#define MPSSE_CLK_BITS_IN 0x2A

#define MPSSE_CLK_BITS_INOUT 0x3B

#define MPSSE_CLK_TMS 0x4B

#define MPSSE_SET_DATA_LOW 0x80

#define MPSSE_SET_DATA_HIGH 0x82

#define MPSSE_LOOPBACK_ON 0x84

#define MPSSE_LOOPBACK_OFF 0x85

#define MPSSE_SET_CLK_DIVISOR 0x86

#define MPSSE_DISABLE_DIV5 0x8A

#define MPSSE_DISABLE_3PHASE 0x8D

#define MPSSE_CLK_IDLE 0x8E

#define MPSSE_DISABLE_ADAPTIVE 0x97

#define MPSSE_BAD_OPCODE 0xAB

#define MPSSE_BAD_OPCODE_ECHO 0xFA

#endif /* MPSSE_H */
