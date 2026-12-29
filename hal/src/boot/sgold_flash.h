/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD stocks' NOR chip select set-up per die, clock mode 2 (doc/hw/sgold-startup.md fact
 * 10): each die type's geometry and timing records as the stocks' ops functions fill them, the
 * die pairs their ebu_init_final maps on CS2, and the register values their
 * ebu_configure_burst_flash and asynchronous driver compose from them. tools/re/sgold_ebu.py
 * --check compares sgold_dies[] with every SGOLD stock; test/host/hal/test_sgold_flash.c the
 * composition with the stocks' emulator traces.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The ID probe's slowest asynchronous timing, write-protected (ebu-sdram.md fact 11). */
#define SLOW_BUSCON 0x80520637u
#define SLOW_BUSAP  0xFFFFFFFFu

enum sgold_kind {
	SGOLD_NONE,  /* no driver in the stocks: the stock stops, FW89 stays on the slow alias */
	SGOLD_BURST, /* driver kind 1 */
	SGOLD_ASYNC, /* driver kind 2 */
};

/* The ID table layouts (doc/hw/flash-chips.md fact 3). */
#define SGOLD_LAYOUT_A 1u
#define SGOLD_LAYOUT_B 2u

/* Kind 1: geometry +0, +4, +8, +0x10 and the mode 2 timing record +0..+0x14. Kind 2: geometry +0
 * in g_async, timing +0 and +4 in t_buscon and t_busap, the rest 0. */
struct sgold_die {
	uint16_t vendor, device, device2;
	uint8_t type, kind, layouts, fetch;
	uint32_t g_burst, g_async, config;
	uint32_t t_buscon, t_busap, t_bfcon, t_async_buscon, t_async_busap, t_bfcon2;
};

/* tools/re/sgold_ebu.py reads these initializers: the fields in order. */
static const struct sgold_die sgold_dies[] = {
	{0x0089, 0x8864, 0x0000, 0x10, SGOLD_BURST, 1, 0, 0x00400E00,
	 0x00400600, 0x000021C7, 0x02100000, 0x89321220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0089, 0x880C, 0x0000, 0x12, SGOLD_BURST, 3, 3, 0x00400E00,
	 0x00400600, 0x000020CF, 0x02100000, 0x89321220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0089, 0x880F, 0x0000, 0x14, SGOLD_BURST, 3, 3, 0x00400E00,
	 0x00400600, 0x000020CF, 0x02100000, 0x89321220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0089, 0x880D, 0x0000, 0x13, SGOLD_BURST, 3, 3, 0x00400E00,
	 0x00400600, 0x000020CF, 0x02100000, 0x89321220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0089, 0x881C, 0x0000, 0x15, SGOLD_ASYNC, 3, 0, 0x00000000,
	 0x00400600, 0x00000000, 0x0010206F, 0x42D84911, 0x0000, 0x00000000, 0x00000000, 0x000},
	{0x0001, 0x227E, 0x2204, 0x30, SGOLD_BURST, 1, 3, 0x00400E00,
	 0x00400600, 0x00032000, 0x01100000, 0x80928911, 0x4000, 0x00000000, 0x00000000, 0x940},
	{0x0001, 0x227E, 0x2218, 0x31, SGOLD_BURST, 3, 3, 0x00400E00,
	 0x00400600, 0x00063000, 0x02100000, 0x89321220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0001, 0x227E, 0x2230, 0x32, SGOLD_BURST, 1, 3, 0x00400E00,
	 0x00400600, 0x000017C0, 0x02100000, 0x81B21220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x0001, 0x227E, 0x2230, 0x32, SGOLD_BURST, 2, 3, 0x00400E00,
	 0x00400600, 0x00001FC0, 0x02100000, 0x81B21220, 0x4200, 0x00100000, 0x89725220, 0x940},
	{0x00EC, 0x22FC, 0x0400, 0x40, SGOLD_BURST, 2, 3, 0x00400E00,
	 0x00400600, 0x00061000, 0x02100000, 0xC7221222, 0x4200, 0x00100000, 0x89795222, 0x940},
};

/* ebu_init_final's second die: the CS2 window for a CS2 type after a CS0 type (S66 A0831DB0);
 * any other second die the stock leaves unmapped. */
struct sgold_pair {
	uint8_t cs0, cs2, bits;
	uint32_t base;
};

static const struct sgold_pair sgold_pairs[] = {
	{0x14, 0x12, 24, 0xA1000000u}, {0x31, 0x31, 24, 0xA1000000u}, {0x13, 0x12, 24, 0xA2000000u},
	{0x13, 0x31, 24, 0xA2000000u}, {0x13, 0x15, 25, 0xA2000000u},
};

/* The register fields the stock's EBU helpers write (S66 SRAM routine sources A0094910 with the
 * mask at A009494C; A082D690 with A082D778, A082D77C; A009498C; A00951D4; A082D6CC). */
#define SGOLD_TIMING_MASK  0x0330E07Fu
#define SGOLD_GEOMETRY_MASK 0x00C90E00u
#define SGOLD_DLOAD        0x00020000u
#define SGOLD_WP           0x80000000u
#define SGOLD_AGEN_BURST   0x20000000u
#define SGOLD_FETCH_MASK   0x0000043Fu
#define SGOLD_BFCON_A_MASK 0x0000F200u
#define SGOLD_BFCON_B_MASK 0x000009C0u

enum sgold_config {
	SGOLD_CONFIG_NONE,
	SGOLD_CONFIG_INTEL, /* 0x60, 0x03 at the address carrying the value (S66 A009500C) */
	SGOLD_CONFIG_AMD_D0, /* 0001:227E:2230: AA 55 D0, the value, F0 (A0094B9C) */
	SGOLD_CONFIG_AMD_C0, /* other AMD dies: AA 55, C0 at the value | 0x555 (A0094B9C) */
};

/* One chip select. kind SGOLD_NONE: not set up. Stock async_buscon without WP, the burst
 * steps with it, in the stock's order; bfcon_* the whole register after each write. */
struct sgold_cs {
	uint8_t kind, config_cmd;
	uint32_t window; /* ADDRSEL, disabled */
	uint32_t async_buscon, async_busap;
	uint32_t step1, step2, burst_buscon, burst_busap;
	uint32_t bfcon_init, bfcon_step, bfcon;
	uint32_t config;
};

struct sgold_flash {
	struct sgold_cs cs[2]; /* CS0 (alias CS4), CS2 (alias CS6) */
};

/* The facts the composition needs from the ID probe (hal_boot_flash_id). */
struct sgold_found {
	uint16_t vendor, device, device2, cmdset;
	uint8_t size_log2;
};

static inline unsigned sgold_layout(const char *model) {
	static const char *const b[] = {"C75", "ME75", "CX75", "M75", "CF75", "C72"};

	for (size_t i = 0; i < sizeof(b) / sizeof(b[0]); i++)
		if (strcmp(model, b[i]) == 0)
			return SGOLD_LAYOUT_B;
	return SGOLD_LAYOUT_A;
}

static inline const struct sgold_die *sgold_die_of(const struct sgold_found *f, unsigned layout) {
	if (!f->size_log2)
		return NULL;
	for (size_t i = 0; i < sizeof(sgold_dies) / sizeof(sgold_dies[0]); i++) {
		const struct sgold_die *d = &sgold_dies[i];

		if (d->vendor == f->vendor && d->device == f->device && d->device2 == f->device2 &&
		    (d->layouts & layout))
			return d;
	}
	return NULL;
}

static inline uint32_t sgold_window(uint32_t base, unsigned bits) {
	return base | ((27u - bits) << 4);
}

/* The stock's configuration write picks the command set from the die's CFI query (A0094AA8):
 * 1 or 3 Intel, 2 AMD; any other stops the stock. */
static inline uint8_t sgold_config_cmd(const struct sgold_found *f) {
	if (f->cmdset == 0x0001u || f->cmdset == 0x0003u)
		return SGOLD_CONFIG_INTEL;
	if (f->cmdset != 0x0002u)
		return SGOLD_CONFIG_NONE;
	return f->vendor == 0x0001u && f->device == 0x227Eu && f->device2 == 0x2230u
	               ? SGOLD_CONFIG_AMD_D0
	               : SGOLD_CONFIG_AMD_C0;
}

/* bfcon: the register before, CS0's result for CS2. */
static inline struct sgold_cs sgold_cs_of(const struct sgold_die *d, const struct sgold_found *f,
                                          uint32_t window, uint32_t bfcon) {
	struct sgold_cs c = {0};

	c.window = window;
	if (d->kind == SGOLD_ASYNC) {
		c.kind = SGOLD_ASYNC;
		c.async_buscon = d->g_async | SGOLD_DLOAD | (d->t_buscon & SGOLD_TIMING_MASK);
		c.async_busap = d->t_busap;
		c.bfcon = bfcon;
		return c;
	}
	c.config_cmd = sgold_config_cmd(f);
	if (d->kind != SGOLD_BURST || c.config_cmd == SGOLD_CONFIG_NONE)
		return (struct sgold_cs){0};
	c.kind = SGOLD_BURST;
	c.async_buscon = d->g_async | SGOLD_DLOAD | (d->t_async_buscon & SGOLD_TIMING_MASK);
	c.async_busap = d->t_async_busap;
	c.step1 = SGOLD_WP | SGOLD_AGEN_BURST | c.async_buscon;
	c.step2 = (c.step1 & ~SGOLD_GEOMETRY_MASK) | (d->g_burst & SGOLD_GEOMETRY_MASK);
	c.burst_buscon = (c.step2 & ~SGOLD_TIMING_MASK) | (d->t_buscon & SGOLD_TIMING_MASK);
	c.burst_busap = d->t_busap;
	c.bfcon_init = (bfcon & ~SGOLD_FETCH_MASK) | d->fetch;
	c.bfcon_step = (c.bfcon_init & ~SGOLD_BFCON_A_MASK) | (d->t_bfcon & SGOLD_BFCON_A_MASK);
	c.bfcon = (c.bfcon_step & ~SGOLD_BFCON_B_MASK) | (d->t_bfcon2 & SGOLD_BFCON_B_MASK);
	c.config = d->config;
	return c;
}

/*
 * CS0 takes a burst die (a kind 2 die there stops every SGOLD stock, flash-chips.md fact 9)
 * in a window of the die's size. CS2 uses the stock's timing for a known pair, otherwise
 * the probe's timing for a 32 + 32 MiB replacement pair (D84). Returns whether CS0 is set up.
 */
static inline bool sgold_flash_of(const struct sgold_found *cs0, const struct sgold_found *cs2,
                                  unsigned layout, struct sgold_flash *out) {
	const struct sgold_die *a = sgold_die_of(cs0, layout), *b = sgold_die_of(cs2, layout);

	*out = (struct sgold_flash){0};
	if (!a || a->kind != SGOLD_BURST || cs0->size_log2 < 23 || cs0->size_log2 > 26)
		return false;
	out->cs[0] = sgold_cs_of(a, cs0, sgold_window(0xA0000000u, cs0->size_log2), 0);
	if (out->cs[0].kind != SGOLD_BURST)
		return false;
	for (size_t i = 0; b && i < sizeof(sgold_pairs) / sizeof(sgold_pairs[0]); i++) {
		const struct sgold_pair *p = &sgold_pairs[i];

		if (p->cs0 == a->type && p->cs2 == b->type && cs2->size_log2 == p->bits) {
			uint32_t window = sgold_window(p->base, p->bits);

			out->cs[1] = sgold_cs_of(b, cs2, window, out->cs[0].bfcon);
			break;
		}
	}
	if (out->cs[1].kind == SGOLD_NONE && cs0->size_log2 == 25 && cs2->size_log2 == 25) {
		out->cs[1] = (struct sgold_cs){
		        .kind = SGOLD_ASYNC, .window = sgold_window(0xA2000000u, 25),
		        .async_buscon = SLOW_BUSCON, .async_busap = SLOW_BUSAP};
	}
	return true;
}
