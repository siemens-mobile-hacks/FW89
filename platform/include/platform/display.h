/* SPDX-License-Identifier: MIT */
/*
 * The display (doc/architecture.md section 6, "Display"): the panel in its upright orientation
 * as RGB565 pixels, drawn by DMA one rectangle at a time, and its backlight.
 *
 * This is the interface LVGL's port uses directly: its flush callback passes the area and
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
	const char *panel;       /* "jbt6k71", "ssd1286", "l2f50333t" */
	const char *detected;    /* what the panel strap selects (S75, EL71, E71); else NULL */
	bool panel_id_read;      /* the controller's id was read (not on the S75, as in stock) */
	uint32_t panel_id;       /* what the probe read back */
	bool panel_id_matches;   /* the probe found the expected id */
	int panel_strap;         /* hal_dif_panel_strap()'s bits (S75, EL71, E71), else -1 */
	unsigned int recoveries; /* DMA timeouts recovered by display_recover() */
	/* EL71, E71: the stock's VSYNC loopback, bit 0 GPIO 108 with VD high, bit 1 with VD low; -1
	   not read. DISPLAY_VSYNC_PRESENT is what the stock takes as frame sync (fact 73). */
	int vd_loopback;
};

#define DISPLAY_VSYNC_PRESENT 0x1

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
/* As display_flush, also copying the contiguous RGB565 rectangle into a
   separate buffer of the same size while the panel reads px. On error
   discard the copy. */
int display_flush_copy(int x1, int y1, int x2, int y2, const uint16_t *px, uint16_t *copy);
/*
 * The same from ARGB8888 words (0xAARRGGBB, alpha ignored): the DIF's bit map makes the RGB565
 * (hal_dif_write_argb_async; EL71 hardware and all three emulators, doc/display-path.md).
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

/*
 * After a flush whose done callback didn't come in time (FW89's policy; the stock firmware waits
 * forever, doc/hw/display.md fact 74): stops the transfer and sets the DIF up again. True if a
 * transfer was stopped: its done callback won't run and the caller redraws the whole screen.
 * False if it had finished (its callback has run or is running). Thread context only.
 */
bool display_recover(void);

/* Panel sleep (display off, panel in deep standby) and wake-up (doc/hw/display.md fact 72). */
int display_sleep(bool sleep);
/* SGOLD, a dark screen that stays (powerd): the stocks' reduced mode, which keeps the picture and
   takes frames. -ENOTSUP: this panel has none. SGOLD2 does it in display_backlight_set(). */
int display_reduced(bool on);
/* How long the light is off before that, by this phone's stock. */
unsigned int display_reduced_after_ms(void);
/* SGOLD: the registers the stock sends this phone's panel again and again (powerd), between two
   frames. -ENOTSUP: none for this panel; -EAGAIN: none in its present mode. */
int display_refresh(void);
/* Their period by this phone's stock. */
unsigned int display_refresh_ms(void);
/* Display off for switching off: the stock off sequence, panel left in reset (fact 71). Final:
   sleep, wake-up and drawing refuse afterwards. */
int display_off(void);

/* Backlight brightness: 0 is off, DISPLAY_BACKLIGHT_LEVELS the brightest. */
#define DISPLAY_BACKLIGHT_LEVELS 5
#define DISPLAY_DIM_PWM 8u
#ifdef FW89_RAMBOOT
/* RAM-boot images start at the lowest level (D38). */
#define DISPLAY_BACKLIGHT_DEFAULT 1
#else
#define DISPLAY_BACKLIGHT_DEFAULT 5
#endif
/* -EAGAIN: lit, but the panel is still in its reduced mode as the bus was busy; set it again. */
int display_backlight_set(unsigned int level);
/* Fade within level 1. The logical level stays at 1 until screen off. */
int display_backlight_dim(unsigned int pwm);
unsigned int display_backlight_get(void);
/* Percent of its level the display's and the keypad's light get, from the next set or dim on.
 * True when it differs from before. */
bool display_backlight_scale(unsigned int display, unsigned int keypad);
/* Whether the keypad is lit with the display (from the start), or dark: under a closed slider. */
int display_keypad_light(bool lit);

/* Final step before reset. EL71 rejects further light-on requests and checks that
 * EXTBOOST_EN reads clear. On failure switch off instead of resetting the GPIOs. */
int display_backlight_prepare_reset(void);

/* The UI has changes that aren't on the panel yet; it says so from its thread. Who then keeps the
 * bus for long lets the screen be drawn first, or it stays cut where the last band ended. */
void display_set_drawing(bool drawing);
bool display_drawing(void);

/* Reserve the panel bus until display_bus_release(), after the last asynchronous transfer. */
int display_bus_acquire(void);
void display_bus_release(void);

/* Shared boost and, on S75, shared display pins. */
bool display_torch_available(void);
bool display_torch_on(void);
int display_torch_set(bool enable);
