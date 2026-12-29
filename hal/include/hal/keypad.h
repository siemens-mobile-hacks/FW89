/* SPDX-License-Identifier: MIT */
/*
 * The keypad controller (doc/hw/keypad.md): the matrix from boardgen's tables, scanned and
 * debounced by the hardware, reported through its press (INT0) and release (INT3) interrupts.
 * END reaches the matrix as a key from KP_IN0 to ground, through the PMIC.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <board.h>

/* KEYPAD_PORT0..2: four scan columns of eight active-low inputs each, column 8 in PORT2. */
#define HAL_KEYPAD_PORTS 3

struct hal_keypad_scan {
	uint32_t port[HAL_KEYPAD_PORTS];
	uint8_t ground; /* rows whose matrix keys don't count: hal_keypad_ground_rows() */
};

/* A set of keys, bit n = enum fw89_key n. */
typedef uint64_t hal_keypad_keys_t;

_Static_assert(FW89_KEY_COUNT <= 64, "hal_keypad_keys_t holds every key code");

#define HAL_KEYPAD_KEY(k) ((hal_keypad_keys_t)1 << (k))

/* Called in interrupt context after each change the controller reports. */
typedef void (*hal_keypad_handler_t)(const struct hal_keypad_scan *scan, void *arg);

/*
 * Configures the matrix pins from the board tables, the debounce and repeat delays and the two
 * interrupts as the stock firmware does. Returns 0, or a negative value if the board's tables
 * name a line the controller can't scan or the interrupts can't be attached.
 */
int hal_keypad_init(hal_keypad_handler_t handler, void *arg);
#ifdef FW89_S66_RAM_104
/* Restore the scanner once the cable boot has changed the DSP/MS clock. */
void hal_s66_keypad_after_clock(void);
void hal_s66_keypad_trace(const char *stage);
#endif
/* Masks the interrupts and returns the pins to pulled-up inputs. */
void hal_keypad_shutdown(void);
/* The ports as the controller last scanned them. */
void hal_keypad_read(struct hal_keypad_scan *scan);
/*
 * The rows on which a scan shows only a key to ground: those column 8 shows low, and those of BEFORE
 * (the last scan's) that haven't read idle in every column since. A scan during the release can have
 * column 8 idle and others still low, which would be keys nobody pressed (doc/hw/keypad.md fact 28).
 */
uint8_t hal_keypad_ground_rows(const struct hal_keypad_scan *scan, uint8_t before);
/* The board's keys a scan shows pressed (END included). */
hal_keypad_keys_t hal_keypad_decode(const struct hal_keypad_scan *scan);
/*
 * Whether END is held now, read from KP_IN0's level as the stock firmware reads it at start
 * (doc/hw/keypad.md fact 9). Works before and after hal_keypad_init().
 */
bool hal_keypad_end_held(void);
