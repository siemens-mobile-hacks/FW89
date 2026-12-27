/* SPDX-License-Identifier: MIT */
/* The pure parts of s1d13716_mmc.c, for the host tests (doc/hw/sgold-s66-card.md). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <hal/mmci.h>

/* Card controller registers in the bridge. */
enum {
	S1D_IRQ_ENABLE = 0x0A02,
	S1D_IRQ_CLEAR = 0x0A04,
	S1D_CARD_CTRL = 0x6000,
	S1D_CARD_POWER = 0x6002,
	S1D_CARD_PINS = 0x6004,
	S1D_CARD_IRQ_STATUS = 0x6008,
	S1D_CARD_IRQ_ENABLE = 0x600A,
	S1D_CARD_IRQ_ACK = 0x600C,
	S1D_CLOCK = 0x6100,
	S1D_MODE = 0x6102,
	S1D_START = 0x6104,
	S1D_STATUS = 0x6106,
	S1D_LEN_HI = 0x6108,
	S1D_LEN_LO = 0x610A,
	S1D_INDEX = 0x610C,
	S1D_ARG = 0x6110, /* four registers, most significant byte first */
	S1D_FIFO = 0x6118,
	S1D_RESP = 0x6120, /* sixteen registers; a short response is the last six */
};

/* STATUS & 3F of an idle controller without an error (fact 18). */
#define S1D_IDLE 0x20u

/* CARD_IRQ events (facts 14, 41). */
enum {
	S1D_EVENT_SENT = 0x04,
	S1D_EVENT_READ = 0x08,
	S1D_EVENT_BUSY = 0x10,
	S1D_EVENT_RESPONSE = 0x20,
};

/* START bits (facts 21-22). */
enum {
	S1D_START_RESET = 0x01,
	S1D_START_INIT = 0x02,
	S1D_START_WRITE = 0x04,
	S1D_START_READ = 0x08,
	S1D_START_BUSY = 0x10,
	S1D_START_RESPONSE = 0x20,
	S1D_START_COMMAND = 0x40,
	S1D_START_CLOCK = 0x80,
};

/* The stock's start code for a command (fact 21). */
uint16_t s1d_start_code(unsigned int index);
/* MODE bits 2-1 for a command: long response, multiple blocks (fact 22). */
uint16_t s1d_mode_bits(unsigned int index);
/* CLOCK bits 7-4 for a bus clock from the bridge's system clock, both in kHz (fact 30). */
uint16_t s1d_clock_field(uint32_t system_khz, uint32_t khz);
/* Response registers' low bytes to hal/mmci.h words (fact 25). */
void s1d_unpack(const uint8_t *bytes, bool long_response, uint32_t resp[4]);
/* Whether the bytes can be the answer to this command: 3F first for an R3, the index for another
 * short response (fact 25). The stock's checks of the response catch a missing one the same way
 * (fact 23). */
bool s1d_response_matches(unsigned int index, enum hal_mmci_resp type, const uint8_t *bytes);
