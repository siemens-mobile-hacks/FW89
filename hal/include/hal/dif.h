/* SPDX-License-Identifier: MIT */
/*
 * The DIF v2 parallel display interface with PL080 DMA (doc/hw/display.md): an 8-bit bus to the
 * panel on DIF_CS1, command bytes with CD active, data bytes and RGB565 pixels without it.
 *
 * One user at a time: the display platform code. While a pixel transfer runs only the completion
 * callback, hal_dif_busy() and hal_dif_cancel() may run.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Called from interrupt context when a pixel transfer has left memory (status 0 or -EIO). */
typedef void (*hal_dif_done_fn)(int status, void *arg);

/*
 * Pins, controller, the board's bus timing and the DMA channel. On the S75 it first sets up the
 * W2182 so that it holds the flash LED off (hal_w2182_hold_flash_off(), D46); if that fails the
 * chip is powered down and RAM boot returns -ENODEV (doc/hw/board-s75.md facts 45-47). Returns 0
 * or a negative errno.
 */
int hal_dif_init(void);

/*
 * S75: the panel module's strap (doc/hw/display.md, "S75 panel detection"), read as the stock
 * firmware does after hal_dif_init(): DIF_CS1 as input, DIF_CD and DIF_D0 driven; bit 0 is CS1
 * with both low, bit 1 with CD high, bit 2 with D0 high. The pins are back on the DIF afterwards.
 * Takes about 60 ms. With the W2182 in the pin bypass these pins reach the chip, so the chip-side
 * strap's result (doc/hw/w2182.md fact 38) is returned in the same bits instead. -ENOTSUP on
 * other boards.
 */
int hal_dif_panel_strap(void);

/* The panel's reset line (DIF_RESET1): true holds the panel in reset. */
void hal_dif_panel_reset(bool active);

/* Bytes with CD active (command) or not (data), one bus cycle each. */
int hal_dif_write_cmd(const uint8_t *bytes, size_t n);
int hal_dif_write_data(const uint8_t *bytes, size_t n);

/* Data bytes read from the panel with the slow read timing. */
int hal_dif_read_data(uint8_t *bytes, size_t n);

/*
 * The JBT6K71's interface sync: four zero data bytes with CD held at command level and RD high
 * (bsp unit/dif-v2/lcd-transport.c).
 */
int hal_dif_sync(void);

/*
 * RGB565 pixels as data, each sent high byte first. px must be 4-byte aligned and stay valid
 * until done is called; its D-cache lines are cleaned here. Returns 0 when the transfer started
 * (done is called once unless cancelled, possibly before this returns) or a negative errno
 * without calling done.
 */
int hal_dif_write_pixels_async(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg);
/* The same, waiting for the end. Not from interrupt context. */
int hal_dif_write_pixels(const uint16_t *px, size_t n);
/*
 * n ARGB8888 pixels (0xAARRGGBB words, alpha ignored), sent as RGB565 data: the DIF's bit map
 * picks each pixel's top 5-6-5 bits of a 32-bit lane in 2x8 mode, so the CPU converts nothing
 * (doc/hw/display.md facts 50-52; spike prototype, emulator-verified only). px 4-byte aligned,
 * valid until done.
 */
int hal_dif_write_argb_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg);
/*
 * n pixels as words 0x00YYUUVV (BT.601 video levels; the top byte is ignored), converted to
 * RGB565 data by the DIF's colour matrix with the stock EL71's values, then the same bit map as
 * hal_dif_write_argb_async (doc/hw/display.md facts 53, 59-67; prototype, emulator-verified
 * only). px 4-byte aligned, valid until done.
 */
int hal_dif_write_vuy_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg);
bool hal_dif_busy(void);
/* On timeout, stop a pending DMA transfer and suppress its callback. False means
 * the transfer already completed and its callback has run. Thread context only. */
bool hal_dif_cancel(void);

/* Words per DMA packet on this board, for tests. */
size_t hal_dif_packet_words(void);
