/* SPDX-License-Identifier: MIT */
/*
 * The display (doc/architecture.md section 6, "Display"): the panel in its upright orientation
 * as RGB565 pixels, drawn by DMA one rectangle at a time, and its backlight.
 *
 * This is the interface LVGL's port (T4.2) uses directly: its flush callback passes the area and
 * the buffer to display_flush_async() and calls lv_display_flush_ready() from the done callback.
 * There is no full framebuffer; the panel's own memory keeps the picture.
 *
 * Functions return 0 or a negative errno. One caller at a time; not from interrupt context
 * except where noted.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct display_info {
	uint16_t width;
	uint16_t height;
	const char *panel;     /* "jbt6k71", "ssd1286", "l2f50333t" */
	const char *detected;  /* S75: what the panel strap says ("ssd1286", "unknown"); else NULL */
	bool panel_id_read;    /* the controller's id was read (not on the S75, as in stock) */
	uint32_t panel_id;     /* what the probe read back */
	bool panel_id_matches; /* the probe found the expected id */
};

/* Called from interrupt context when the pixels have been sent; the buffer is free again. */
typedef void (*display_done_fn)(int status, void *arg);

/*
 * Brings up the interface and the panel, clears it to black and switches the display on, with
 * the backlight off. Safe to call again (then it does nothing).
 */
int display_init(void);
void display_get_info(struct display_info *info);

/*
 * Draws the rectangle x1..x2, y1..y2 (inclusive, upright screen coordinates) from px, row by
 * row, (x2 - x1 + 1) * (y2 - y1 + 1) pixels. px must be 4-byte aligned and stay untouched until
 * done is called.
 */
int display_flush_async(
        int x1, int y1, int x2, int y2, const uint16_t *px, display_done_fn done, void *arg);
/* The same, returning when the pixels have been sent. */
int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px);
/*
 * The same from ARGB8888 words (0xAARRGGBB, alpha ignored): the DIF's bit map makes the RGB565
 * (hal_dif_write_argb_async; EL71 hardware and all three emulators, doc/spikes/S-display-path.md).
 */
int display_flush_argb_async(
        int x1, int y1, int x2, int y2, const uint32_t *px, display_done_fn done, void *arg);
int display_flush_argb(int x1, int y1, int x2, int y2, const uint32_t *px);
/*
 * The same from words 0x00YYUUVV (BT.601 video levels): the DIF's colour matrix makes the RGB565
 * (hal_dif_write_vuy_async; prototype "yuv", emulator-verified only).
 */
int display_flush_vuy_async(
        int x1, int y1, int x2, int y2, const uint32_t *px, display_done_fn done, void *arg);
int display_flush_vuy(int x1, int y1, int x2, int y2, const uint32_t *px);
/* Microseconds from the start of the last completed flush to its end. */
uint32_t display_last_flush_us(void);

/* Panel sleep (display off, panel in standby) and wake-up. */
int display_sleep(bool sleep);

/* Backlight brightness: 0 is off, DISPLAY_BACKLIGHT_LEVELS the brightest. */
#define DISPLAY_BACKLIGHT_LEVELS 5
#ifdef FW89_RAMBOOT
/* RAM-boot images start at the lowest level (D38). */
#define DISPLAY_BACKLIGHT_DEFAULT 1
#else
#define DISPLAY_BACKLIGHT_DEFAULT 5
#endif
int display_backlight_set(unsigned int level);
unsigned int display_backlight_get(void);

/* Final step before reset. EL71 rejects further light-on requests and checks that
 * EXTBOOST_EN reads clear. On failure switch off instead of resetting the GPIOs. */
int display_backlight_prepare_reset(void);
