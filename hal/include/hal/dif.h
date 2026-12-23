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
#ifdef FW89_UPDATER
/* Instead of hal_dif_init(): the interface FW89 set up, with its pins, its write timing and the
 * panel left as they are. */
int hal_dif_adopt(void);
#endif

/*
 * S75: the panel module's strap (doc/hw/display.md, "S75 panel detection"), read as the stock
 * firmware does after hal_dif_init(): DIF_CS1 as input, DIF_CD and DIF_D0 driven; bit 0 is CS1
 * with both low, bit 1 with CD high, bit 2 with D0 high. The pins are back on the DIF afterwards.
 * Takes about 60 ms. With the W2182 in the pin bypass these pins reach the chip, so the chip-side
 * strap's result (doc/hw/w2182.md fact 38) is returned in the same bits instead.
 * EL71 and E71 (doc/hw/display.md fact 68): CS1 read with DIF_CD, DIF_D0 and DIF_D1 each driven
 * low, then high: bits 0-1 (CD low, high), 2-3 (D0), 4-5 (D1). Takes about 120 ms.
 * -ENOTSUP on other boards.
 */
int hal_dif_panel_strap(void);

/*
 * EL71, E71: the stock's VSYNC loopback check (doc/hw/display.md fact 73): DIF_VD (100) driven
 * high, then low, GPIO 108 (USIF_RXD_MRST) read as an input after each (about 20 ms). Bit 0: the
 * read with VD high, bit 1: with VD low; the stock takes 0b01 (1 then 0) as frame sync present.
 * Both pins are restored to their exact previous configuration. Nothing is switched on.
 * -ENOTSUP on other boards.
 */
int hal_dif_vd_loopback(void);

/* The panel's reset line (DIF_RESET1): true holds the panel in reset. */
void hal_dif_panel_reset(bool active);
/* LR38826A uses CD high for pixels. Set only at panel initialization with the bus idle. */
void hal_dif_pixel_cd_high(bool high);

/*
 * A panel's own write timing (LCDTIM1, LCDTIM2) instead of the board's, from now on and after
 * every later set-up of the DIF (hal_dif_cancel); 0, 0 returns to the board's. -EBUSY while a
 * transfer runs.
 */
int hal_dif_set_write_timing(uint32_t tim1, uint32_t tim2);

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
/* On timeout: log the stuck state, stop a pending DMA transfer, suppress its callback and set
 * the DIF up again from scratch (doc/hw/display.md fact 74). False means the transfer already
 * completed and its callback has run. Thread context only. */
bool hal_dif_cancel(void);

/* Words per DMA packet on this board, for tests. */
size_t hal_dif_packet_words(void);
