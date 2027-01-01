/* SPDX-License-Identifier: MIT */
/*
 * The updater (os/updater, doc/updates.md) has no fonts or languages: its screen is drawn here, once
 * for every message it can show, and goes along in its request as pictures.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <platform/updater.h>

#include "ui/core.h"
#include "ui/ui.h"
#include "upd89/upd89.h"
#include "update_page.h"

#define BAR_H (UI_SPACE_M)

struct page {
	lv_obj_t *screen, *status, *text, *bar;
	lv_obj_t *counts;                 /* the rows under the text while writing */
	lv_obj_t *digits;                 /* the updater's 0 to 9 and point, on a screen of their own */
	lv_obj_t *glyph[UPDATER_GLYPHS];
	int32_t digit_w, digit_h;
	lv_obj_t *after[UPDATER_NUMBERS]; /* what a number stands before */
	int32_t strip_y, strip_h;         /* the status part: what is over the bar */
	int32_t rest_y;                   /* all under the title, to the screen's end */
	enum ui_type type;                /* of the messages while it works */
	const char *message[UPDATER_PICTURES];
};

/* The status part as one picture has it. */
struct look {
	int32_t y, h;
	enum ui_type type;
	bool counts;
};

static void build_digits(struct page *p) {
	p->digits = ui_box(ui_box(NULL)); /* a screen always has the display's size */
	ui_set_bg(p->digits, UI_C_BG, LV_OPA_COVER);
	p->digit_w = 0;
	p->digit_h = ui_line(UI_T_CAPTION);
	for (int i = 0; i < UPDATER_GLYPHS; i++) {
		char c[2] = {(char)('0' + i), 0};
		p->glyph[i] = ui_label(p->digits, UI_T_CAPTION, UI_C_TEXT, i < 10 ? c : ui_tr("ui.decimal"));
		lv_obj_set_pos(p->glyph[i], 0, i * p->digit_h);
	}
	lv_obj_update_layout(p->digits);
	for (int i = 0; i < UPDATER_GLYPHS; i++)
		p->digit_w = LV_MAX(p->digit_w, lv_obj_get_width(p->glyph[i]));
	lv_obj_set_size(p->digits, p->digit_w, UPDATER_GLYPHS * p->digit_h);
}

/* Room for the number BYTES in MB. */
static int32_t number_width(const struct page *p, uint32_t bytes) {
	return (bytes >= 100u << 20 ? 4 : bytes >= 10u << 20 ? 3 : 2) * p->digit_w +
	       lv_obj_get_width(p->glyph[UPDATER_GLYPHS - 1]);
}

static void build_counts(struct page *p) {
	static const char *const labels[] = {
	        [UPDATER_NUMBER_WRITTEN] = "update.written", [UPDATER_NUMBER_SAME] = "update.same"};
	p->counts = ui_box(p->status);
	lv_obj_set_size(p->counts, UI_SCREEN_W - 4 * UI_PAD, 2 * p->digit_h);
	lv_obj_align(p->counts, LV_ALIGN_BOTTOM_MID, 0, 0);
	for (int i = UPDATER_NUMBER_WRITTEN; i <= UPDATER_NUMBER_SAME; i++) {
		int32_t y = (i - UPDATER_NUMBER_WRITTEN) * p->digit_h;
		char unit[16];
		lv_obj_align(ui_label(p->counts, UI_T_CAPTION, UI_C_TEXT2, ui_tr(labels[i])),
		        LV_ALIGN_TOP_LEFT, 0, y);
		snprintf(unit, sizeof(unit), " %s", ui_tr("ui.size_units.2"));
		p->after[i] = ui_label(p->counts, UI_T_CAPTION, UI_C_TEXT2, unit);
		lv_obj_align(p->after[i], LV_ALIGN_TOP_RIGHT, 0, y);
	}
}

static lv_obj_t *paragraph(lv_obj_t *o, enum ui_type t, enum ui_color c, const char *text) {
	lv_obj_t *l = ui_label(o, t, c, text);
	lv_obj_set_width(l, UI_SCREEN_W - 2 * UI_PAD);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	return l;
}

static bool fits(const struct page *p, enum updater_picture_id id, struct look l) {
	lv_point_t size;
	lv_text_get_size(&size, p->message[id], ui_font(l.type), 0, 0, UI_SCREEN_W - 2 * UI_PAD,
	        LV_TEXT_FLAG_NONE);
	return size.y <= l.h - (l.counts ? 2 * p->digit_h : 0);
}

static struct look look_of(const struct page *p, enum updater_picture_id id) {
	struct look l = {.y = p->strip_y, .h = p->strip_h, .type = p->type,
	        .counts = id == UPDATER_PICTURE_WRITING || id == UPDATER_PICTURE_DONE};
	if (id != UPDATER_PICTURE_DONE && id != UPDATER_PICTURE_REFUSED && id != UPDATER_PICTURE_FAILED)
		return l;
	l.type = UI_T_BODY;
	if (fits(p, id, l))
		return l;
	l.counts = false;
	if (fits(p, id, l))
		return l;
	/* The updater's last picture: nothing needs the name, the bar or the warning any more. */
	l.y = p->rest_y;
	l.h = UI_SCREEN_H - l.y;
	if (!fits(p, id, l))
		l.type = UI_T_CAPTION;
	return l;
}

/* The status part between Y and the bar has room for every message while the updater works. */
static bool place_strip(struct page *p, int32_t y, enum ui_type type) {
	p->strip_y = y + UI_SPACE_S;
	p->strip_h = lv_obj_get_y(p->bar) - UI_SPACE_S - p->strip_y;
	p->type = type;
	for (int id = UPDATER_PICTURE_READING; id <= UPDATER_PICTURE_CARD; id++)
		if (!fits(p, id, look_of(p, id)))
			return false;
	return true;
}

static void build_page(struct page *p, const struct upd89 *u, const char *done) {
	char name[100];
	*p = (struct page){.message = {
	        [UPDATER_PICTURE_SCREEN] = ui_tr("update.reading"),
	        [UPDATER_PICTURE_READING] = ui_tr("update.reading"),
	        [UPDATER_PICTURE_WRITING] = ui_tr("update.writing"),
	        [UPDATER_PICTURE_CARD] = ui_tr("update.card"),
	        [UPDATER_PICTURE_DONE] = ui_tr(done),
	        [UPDATER_PICTURE_REFUSED] = ui_tr("update.refused"),
	        [UPDATER_PICTURE_FAILED] = ui_tr("update.failed"),
	}};
	build_digits(p);
	p->screen = ui_box(NULL);
	lv_obj_set_size(p->screen, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(p->screen, UI_C_BG, LV_OPA_COVER);
	lv_obj_t *title = paragraph(p->screen, UI_T_TITLE, UI_C_TEXT, ui_tr("update.updating"));
	ui_label_wrap(title, 2);
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, UI_SPACE_L);
	snprintf(name, sizeof(name), "%s %s", u->name, u->version);
	lv_obj_t *what = paragraph(p->screen, UI_T_CAPTION, UI_C_TEXT2, name);
	ui_label_wrap(what, 2);
	lv_obj_align_to(what, title, LV_ALIGN_OUT_BOTTOM_MID, 0, UI_SPACE_XS);
	lv_obj_t *warning = paragraph(p->screen, UI_T_CAPTION, UI_C_TEXT2,
	        ui_tr(fw89_device_has_card_slot() ? "update.keep_on" : "update.keep_on_phone"));
	ui_label_wrap(warning, 3);
	lv_obj_align(warning, LV_ALIGN_BOTTOM_MID, 0, -UI_SPACE_M);
	/* In MB even when it is small, as the numbers are. */
	uint32_t tenths = (uint32_t)((u->total * 10ull + (1u << 19)) >> 20);
	snprintf(name, sizeof(name), " / %u%s%u %s", (unsigned)(tenths / 10), ui_tr("ui.decimal"),
	        (unsigned)(tenths % 10), ui_tr("ui.size_units.2"));
	lv_obj_t *size = ui_label(p->screen, UI_T_CAPTION, UI_C_TEXT2, name);
	p->after[UPDATER_NUMBER_CHECKED] = size;
	lv_obj_align_to(size, warning, LV_ALIGN_OUT_TOP_MID, number_width(p, u->total) / 2, -UI_SPACE_S);
	p->bar = ui_box(p->screen);
	lv_obj_set_size(p->bar, UI_SCREEN_W - 4 * UI_PAD, BAR_H);
	lv_obj_update_layout(p->screen);
	lv_obj_align(p->bar, LV_ALIGN_TOP_MID, 0, lv_obj_get_y(size) - UI_SPACE_XS - BAR_H);
	lv_obj_update_layout(p->screen);
	const int32_t under_title = lv_obj_get_y2(title);
	p->rest_y = under_title + UI_SPACE_S;
	if (!place_strip(p, lv_obj_get_y2(what), UI_T_BODY)) {
		lv_obj_set_hidden(what, true);
		if (!place_strip(p, under_title, UI_T_BODY))
			place_strip(p, under_title, UI_T_CAPTION);
	}
	p->status = ui_box(p->screen);
	ui_set_bg(p->status, UI_C_BG, LV_OPA_COVER);
	p->text = paragraph(p->status, UI_T_BODY, UI_C_TEXT, "");
	ui_label_wrap(p->text, 0);
	build_counts(p);
}

static void set_status(struct page *p, enum updater_picture_id id) {
	const struct look l = look_of(p, id);
	lv_obj_set_pos(p->status, 0, l.y);
	lv_obj_set_size(p->status, UI_SCREEN_W, l.h);
	lv_obj_set_style_text_font(p->text, ui_font(l.type), 0);
	lv_label_set_text(p->text, p->message[id]);
	lv_obj_set_hidden(p->counts, !l.counts);
	lv_obj_align(p->text, LV_ALIGN_CENTER, 0, l.counts ? -p->digit_h : 0);
	lv_obj_update_layout(p->screen);
}

static void place_numbers(const struct page *p, uint32_t total, struct updater_request *r) {
	for (int i = 0; i < UPDATER_NUMBERS; i++) {
		lv_area_t a;
		int32_t w = number_width(p, total);
		lv_obj_get_coords(p->after[i], &a);
		r->number[i] =
		        (struct updater_number){.x = (uint16_t)(a.x1 - w), .y = (uint16_t)a.y1, .w = (uint16_t)w};
	}
	r->number_bg = lv_color_to_u16(ui_color(UI_C_BG));
	r->digits.w = (uint16_t)p->digit_w;
	r->digits.h = (uint16_t)p->digit_h;
	for (int i = 0; i < UPDATER_GLYPHS; i++)
		r->digits.advance[i] = (uint8_t)lv_obj_get_width(p->glyph[i]);
}

static bool draw(lv_obj_t *o, uint8_t *px, uint32_t w, uint32_t h) {
	lv_draw_buf_t db;
	return lv_draw_buf_init(&db, w, h, LV_COLOR_FORMAT_RGB565, w * 2, px, w * h * 2) ==
	               LV_RESULT_OK &&
	       lv_snapshot_take_to_draw_buf(o, LV_COLOR_FORMAT_RGB565, &db) == LV_RESULT_OK;
}

static size_t aligned(size_t size) {
	return (size + LV_DRAW_BUF_ALIGN - 1) & ~(LV_DRAW_BUF_ALIGN - (size_t)1);
}

struct updater_request *ui_update_request(const struct upd89 *u, const char *done, uint32_t file_size,
        uint32_t runs, size_t *capacity, void *ram) {
	struct page page;
	build_page(&page, u, done);
	const uint32_t w = UI_SCREEN_W;
	size_t end = aligned(sizeof(struct updater_request));
	struct updater_picture picture[UPDATER_PICTURES];
	uint16_t counted = 0;
	for (int i = 0; i < UPDATER_PICTURES; i++) {
		const struct look l = look_of(&page, i);
		const bool whole = i == UPDATER_PICTURE_SCREEN;
		picture[i] = (struct updater_picture){.y = whole ? 0 : (uint16_t)l.y,
		        .w = (uint16_t)w,
		        .h = whole ? UI_SCREEN_H : (uint16_t)l.h,
		        .px = (uint32_t)end};
		end += aligned((size_t)w * 2 * picture[i].h);
		counted |= (uint16_t)(l.counts << i);
	}
	const uint32_t digits_h = (uint32_t)(UPDATER_GLYPHS * page.digit_h);
	const size_t digits = ((uint32_t)page.digit_w * 2 * digits_h + 3) & ~(size_t)3;
	*capacity = end + digits + runs * sizeof(struct updater_run);
	struct updater_request *r = *capacity > (ram ? UPDATER_RAM_RESERVE : UPDATER_REQUEST_MAX)
	                                    ? NULL
	                                    : ram ? ram : aligned_alloc(32, (*capacity + 31) & ~(size_t)31);
	bool ok = r != NULL;
	if (ok)
		memset(r, 0, sizeof(*r));
	for (int i = 0; ok && i < UPDATER_PICTURES; i++) {
		set_status(&page, i);
		r->picture[i] = picture[i];
		ok = draw(i == UPDATER_PICTURE_SCREEN ? page.screen : page.status,
		        (uint8_t *)r + picture[i].px, w, picture[i].h);
	}
	if (ok) {
		set_status(&page, UPDATER_PICTURE_WRITING);
		place_numbers(&page, u->total, r);
		r->counted = counted;
		r->digits.px = (uint32_t)end;
		ok = draw(page.digits, (uint8_t *)r + end, (uint32_t)page.digit_w, digits_h);
	}
	if (ok) {
		r->runs = (uint32_t)(end + digits);
		r->bar_x = (uint16_t)lv_obj_get_x(page.bar);
		r->bar_y = (uint16_t)lv_obj_get_y(page.bar);
		r->bar_w = (uint16_t)lv_obj_get_width(page.bar);
		r->bar_h = (uint16_t)lv_obj_get_height(page.bar);
		r->bar_on = lv_color_to_u16(ui_color(UI_C_PROGRESS_FILL));
		r->bar_off = lv_color_to_u16(ui_color(UI_C_PROGRESS_TRACK));
		r->file_size = file_size;
		r->nfiles = u->nfiles;
		for (unsigned i = 0; i < u->nfiles; i++)
			r->file[i] = (struct updater_file){.addr = u->file[i].addr,
			        .size = u->file[i].size,
			        .data = u->file[i].data,
			        .packed = u->file[i].packed,
			        .crc = u->file[i].crc,
			        .deflated = u->file[i].deflated};
	}
	lv_obj_delete(page.screen);
	lv_obj_delete(lv_obj_get_parent(page.digits));
	if (!ok) {
		if (!ram)
			free(r);
		r = NULL;
	}
	return r;
}
