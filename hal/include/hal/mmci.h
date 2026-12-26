/* SPDX-License-Identifier: MIT */
/*
 * The MMCI (an ARM PL180) with the card's power and detect pins (doc/hw/mmci.md). Commands are
 * polled; data moves by DMA (channel 0) and its end comes by interrupt. Not thread-safe: the
 * caller (platform/sd) serialises all calls. hal_mmci_init must run first.
 *
 * Errors are negative errno values: -ETIMEDOUT (no response, or data timeout), -EILSEQ (CRC),
 * -EIO (anything else), -EINVAL.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HAL_MMCI_BLOCK 512u
/* Blocks per data transfer: one DMA descriptor (4095 words at most) and a 16-bit DATALENGTH. */
#define HAL_MMCI_MAX_BLOCKS 31u

/* Maximum MCLK. USB halves phase 4 while it owns CLK48M (doc/hw/usb.md). */
#define HAL_MMCI_MCLK_HZ 24000000u

enum hal_mmci_resp {
	HAL_MMCI_RESP_NONE,
	HAL_MMCI_RESP_SHORT,       /* R1, R1b, R6, R7 */
	HAL_MMCI_RESP_SHORT_NOCRC, /* R3: the PL180 reports CMDCRCFAIL, which is expected */
	HAL_MMCI_RESP_LONG,        /* R2 */
};

/* Parks the pins and sets up the detect interrupt input and DMA routing. Idempotent. */
int hal_mmci_init(void);

/*
 * Powers the card in the stock order (doc/hw/mmci.md fact 10): MMCI clock on, pins to the
 * controller, MMC_VCC_EN high, POWER_UP for 10 ms, POWER_ON, 5 ms of clocks at 100 kHz. The bus
 * is then at 100 kHz.
 */
void hal_mmci_power_on(void);
/*
 * Powers the card down (fact 11) and stops the MMCI clock. keep_vcc leaves MMC_VCC_EN on, for
 * boards whose card detect works only while the card is powered.
 */
void hal_mmci_power_off(bool keep_vcc);
bool hal_mmci_powered(void);
/*
 * Stops the bus clock and the MMCI's own between card operations, and starts them again; PLL phase
 * 4 stops too unless the camera or USB uses it. The card keeps its state. Any context; nothing
 * without power. hal_mmci_power_on starts them; every other call needs them running.
 */
void hal_mmci_run(bool on);

/* Switch the shared phase between USB and normal operation, between card
 * commands. Return the actual card clock after restoring the requested rate. */
uint32_t hal_mmci_usb_clock(bool on, uint32_t hz);

/* Sets the bus clock to the highest rate not above hz; returns the rate set. */
uint32_t hal_mmci_set_clock(uint32_t hz);

/*
 * Sends a command and waits for its response. resp gets the response words (resp[0] for a
 * short one, resp[0..3] most significant first for a long one); it may be NULL.
 */
int hal_mmci_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t resp[4]);

/*
 * A data command (CMD17/18 or CMD24/25) with its blocks. buf is HAL_DCACHE_LINE aligned;
 * blocks is 1..HAL_MMCI_MAX_BLOCKS. *r1 gets the command's response. Returns once the data has
 * moved (reads) or has been sent to the card (writes); the caller stops multi-block commands
 * and waits for the card's programming.
 */
int hal_mmci_read(unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1);
int hal_mmci_write(
        unsigned int index, uint32_t arg, const void *buf, unsigned int blocks, uint32_t *r1);

/* MMC_CD's level, true = high. Only valid while the card is powered on some boards. */
bool hal_mmci_cd_level(void);

/*
 * While on, commands go out even when the detect says the slot is empty (S65/S66: forced
 * probes, doc/hw/sgold-s66-card.md). No effect where the driver doesn't check the detect.
 */
void hal_mmci_ignore_cd(bool on);

/*
 * The controller's raw pin and status registers for the debug log: up to max addresses and
 * values, the count returned. 0 where there are none to show or the controller isn't up.
 */
unsigned int hal_mmci_pins(uint16_t *regs, uint16_t *values, unsigned int max);

typedef void (*hal_mmci_cd_handler_t)(void *arg);

/*
 * Calls handler, in interrupt context, on every MMC_CD edge (CAPCOM0 CC1, both edges; fact 14).
 * The interrupt starts disabled.
 */
int hal_mmci_cd_attach(hal_mmci_cd_handler_t handler, void *arg);
/* Enabling clears an edge that arrived while disabled. */
void hal_mmci_cd_enable(bool on);

/* Counters for diagnostics. */
struct hal_mmci_stats {
	uint32_t cmd_timeouts;
	uint32_t cmd_crc_errors;
	uint32_t data_errors;
	uint32_t data_timeouts;
	uint32_t cd_edges;
	uint32_t failed_status, failed_left; /* the last data error's MCI_STATUS and MCI_DATACNT */
};

void hal_mmci_get_stats(struct hal_mmci_stats *stats);
