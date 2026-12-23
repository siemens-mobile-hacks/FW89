/* SPDX-License-Identifier: MIT */
/*
 * ui/cjk_font.h. The store calls changed() on its own thread (a job) or the UI's (the console's
 * install runs elsewhere, the boot's relink on the UI thread): before it writes, the fonts drop
 * the package's glyphs, then it waits for the UI to leave the frame it may be drawing with them,
 * at most CLOSE_WAIT_MS (the UI may itself wait for the store then). Nothing is copied to RAM.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include <fw89/system/store.h>

#include "ui/cjk_font.h"
#include "ui/core.h"
#include "ui/port.h"

#define CLOSE_WAIT_MS 1000

static pthread_t ui_thread;
static atomic_bool busy, relayout;
static const char *names[8];
static void *addrs[8];
static unsigned count;

static bool on_ui(void) {
	return pthread_equal(ui_thread, pthread_self());
}

void ui_cjk_changed(bool open) {
	if (!open && !on_ui()) {
		struct timespec t0, t;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		do {
			if (!atomic_load(&busy))
				break;
			usleep(2000);
			clock_gettime(CLOCK_MONOTONIC, &t);
		} while ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000 < CLOSE_WAIT_MS);
	}
	atomic_store(&relayout, true);
	ui_port_wake();
}

static void changed(bool open) {
	for (unsigned i = 0; i < count; i++)
		atomic_store(&ui_cjk_fonts[i]->real, open ? (const lv_font_t *)addrs[i] : NULL);
	ui_cjk_changed(open);
	printf("ui: CJK font %s\n", open ? "open" : "closed");
}

static struct fw89_store_pin pin = {.library = "cjkfont", .names = names, .addrs = addrs,
        .changed = changed};

void ui_cjk_start(void) {
	ui_thread = pthread_self();
	for (count = 0; ui_cjk_fonts[count] && count < sizeof(names) / sizeof(names[0]); count++)
		names[count] = ui_cjk_fonts[count]->name;
	pin.count = count;
	fw89_store_pin(&pin);
}

void ui_cjk_busy(bool on) {
	atomic_store(&busy, on);
	if (on && atomic_exchange(&relayout, false)) {
		/* The glyphs' widths changed: every label measures its text again. */
		lv_obj_report_style_change(NULL);
		lv_obj_invalidate(lv_screen_active());
		lv_obj_invalidate(lv_layer_top());
	}
}

const char *ui_cjk_state(void) {
	return atomic_load(&ui_cjk_fonts[0]->real) ? "font" : "boxes";
}

/* A glyph of the arrows' font: its index gets this bit, which no font's index has. */
#define FROM_BASE 0x80000000u

bool ui_cjk_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
        uint32_t next) {
	const struct ui_cjk_font *c = font->user_data;
	const lv_font_t *real = atomic_load(&c->real);
	if (real && real->get_glyph_dsc(real, dsc, letter, next))
		return true;
	if (!c->base->get_glyph_dsc(c->base, dsc, letter, next))
		return false;
	dsc->gid.index |= FROM_BASE;
	return true;
}

/* LVGL resolved the glyph to the image's font: it is drawn from the font that gave it, or not
   at all when that was the package's and the store has closed it since (the next frame
   measures again, and shows a box). */
const void *ui_cjk_glyph_bitmap(lv_font_glyph_dsc_t *dsc, lv_draw_buf_t *buf) {
	const lv_font_t *font = dsc->resolved_font;
	const struct ui_cjk_font *c = font->user_data;
	uint32_t gid = dsc->gid.index;
	const lv_font_t *from = gid & FROM_BASE ? c->base : atomic_load(&c->real);
	if (!from)
		return NULL;
	dsc->resolved_font = from;
	dsc->gid.index = gid & ~FROM_BASE;
	const void *bitmap = from->get_glyph_bitmap(dsc, buf);
	dsc->resolved_font = font;
	dsc->gid.index = gid;
	return bitmap;
}
