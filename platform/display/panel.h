/* SPDX-License-Identifier: MIT */
/*
 * The panel interface (doc/architecture.md section 6, "Display"), modelled on the bsp's
 * lcd_controller. Coordinates are the panel's GRAM coordinates after the address mode: a driver
 * maps the upright screen onto its GRAM through its mounting and the requested mirrors.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/dif.h>

struct panel_mode {
	bool mirror_x;
	bool mirror_y;
};

struct panel {
	const char *name;
	uint16_t width, height;
	uint32_t id;
	/* Reads the controller's id; 0 on success even if it differs. NULL: not read. */
	int (*probe)(uint32_t *id);
	/* Reset release to display on, in the address mode set before. */
	int (*init)(void);
	int (*set_mode)(const struct panel_mode *mode);
	/* Window x1..x2, y1..y2 on the upright screen, then the GRAM write command. */
	int (*set_window)(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2);
	/* Pixels into the window set last. */
	int (*write)(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg);
	int (*sleep)(bool in);
	/* The stock's reduced power mode for a dark screen: the picture memory stays and can be
	   written. NULL: the panel stays as it is. */
	int (*idle)(bool in);
	/* Display off before the phone switches off; NULL: sleep(true). */
	int (*off)(void);
};

extern const struct panel panel_jbt6k71;
extern const struct panel panel_ssd1286;
extern const struct panel panel_pcf8882;
extern const struct panel panel_lr38826a;
extern const struct panel panel_l2f50333t;
/* EL71, E71: chosen at run time by the strap (type 3), not by the board. */
extern const struct panel panel_pd161971a;

/*
 * One axis of a window: start and end register values and the first address, for a counter
 * that runs up (not mirrored) or down (mirrored).
 */
static inline void panel_axis(unsigned int a1, unsigned int a2, unsigned int size, bool mirror,
        unsigned int *start, unsigned int *end, unsigned int *first) {
	if (mirror) {
		*start = size - 1 - a2;
		*end = size - 1 - a1;
		*first = size - 1 - a1;
	} else {
		*start = a1;
		*end = a2;
		*first = a1;
	}
}

/* The S75's panels, as the stock firmware tells them apart by the strap (hal_dif_panel_strap). */
enum panel_kind {
	PANEL_KIND_UNKNOWN,
	PANEL_KIND_SSD1286,
	PANEL_KIND_LR38826A,
	PANEL_KIND_PCF8882,
};

enum panel_kind panel_from_strap(unsigned int bits);
const char *panel_kind_name(enum panel_kind kind);

/* The EL71's and E71's panels: the stock driver types of doc/hw/display.md fact 69. */
enum el71_panel_type {
	EL71_PANEL_L2F50333T = 0, /* hardware ID 0x24 only, never from the strap */
	EL71_PANEL_L5F30007T = 1,
	EL71_PANEL_JBT6K71 = 2,
	EL71_PANEL_PD161971A = 3,
};

struct el71_panel {
	enum el71_panel_type type;
	unsigned int sub; /* the stock's sub-variant 0-3 (A8EA9224); only type 1 uses it */
};

/* hal_dif_panel_strap()'s six bits; hwid_28: the EL71 (0x28), else the E71's table (0x2D). */
struct el71_panel el71_panel_from_strap(unsigned int bits, bool hwid_28);
const char *el71_panel_name(enum el71_panel_type type);

/* Panel reset: low for 10 ms, then settle_ms after release (bsp lcd_transport). */
void panel_reset(unsigned int settle_ms);
int panel_write_pixels(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg);
