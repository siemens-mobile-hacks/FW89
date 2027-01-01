/* SPDX-License-Identifier: MIT */
/*
 * The updater's screen (ui/sdk/update_page.c) for the walks: "update-page STATE" shows what the
 * updater (os/updater/main.c, show()) has on the display then, made from the request's pictures, and
 * fails if a text of it is cut or covers another.
 */
#include "../../../ui/sdk/update_page.c"
#include "src/widgets/label/lv_label_private.h"

bool update_page_command(const char *state);

static uint16_t px[UI_MAX_W * UI_MAX_H];
static lv_obj_t *image;

static void put(int x, int y, int w, int h, const uint16_t *from) {
	for (int i = 0; i < h; i++)
		memcpy(px + (y + i) * UI_SCREEN_W + x, from + i * w, (size_t)w * 2);
}

static void show(const struct updater_request *r, int id) {
	const struct updater_picture *p = &r->picture[id];
	put(p->x, p->y, p->w, p->h, (const uint16_t *)((const uint8_t *)r + p->px));
}

static void number(const struct updater_request *r, int id, const char *digits) {
	const struct updater_number *n = &r->number[id];
	const uint16_t *glyphs = (const uint16_t *)((const uint8_t *)r + r->digits.px);
	int x = n->x + n->w;
	for (int y = 0; y < r->digits.h; y++)
		for (int i = 0; i < n->w; i++)
			px[(n->y + y) * UI_SCREEN_W + n->x + i] = r->number_bg;
	for (size_t i = strlen(digits); i--;) {
		int glyph = digits[i] == '.' ? UPDATER_GLYPHS - 1 : digits[i] - '0';
		x -= r->digits.advance[glyph];
		for (int y = 0; y < r->digits.h; y++)
			memcpy(px + (n->y + y) * UI_SCREEN_W + x,
			        glyphs + (glyph * r->digits.h + y) * r->digits.w, r->digits.advance[glyph] * 2u);
	}
}

static void bar(const struct updater_request *r, int percent) {
	for (int y = 0; y < r->bar_h; y++)
		for (int x = 0; x < r->bar_w; x++)
			px[(r->bar_y + y) * UI_SCREEN_W + r->bar_x + x] =
			        x < r->bar_w * percent / 100 ? r->bar_on : r->bar_off;
}

/* No dots, no line over its room, and no word that goes on in the next line. */
static bool whole(const lv_obj_t *label) {
	lv_area_t a, room;
	char word[64];
	const char *text = lv_label_get_text(label);
	const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
	lv_point_t size;
	lv_obj_get_coords(label, &a);
	lv_obj_get_coords(lv_obj_get_parent(label), &room);
	bool ok = ((const lv_label_t *)label)->dot_begin == UINT32_MAX && a.y1 >= room.y1 &&
	          a.y2 <= room.y2 && a.x1 >= room.x1 && a.x2 <= room.x2;
	lv_text_get_size(&size, text, font, 0, 0, lv_obj_get_content_width(label), LV_TEXT_FLAG_NONE);
	ok &= size.y <= lv_obj_get_height(label);
	for (const char *at = text; *at;) {
		size_t n = strcspn(at, " \n");
		snprintf(word, sizeof(word), "%.*s", (int)n, at);
		lv_text_get_size(&size, word, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		ok &= size.x <= lv_obj_get_content_width(label);
		at += n + (at[n] != 0);
	}
	if (!ok)
		printf("update-page: cut: %s\n", text);
	return ok;
}

static bool apart(const lv_obj_t *a, const lv_obj_t *b) {
	lv_area_t x, y;
	lv_obj_get_coords(a, &x);
	lv_obj_get_coords(b, &y);
	return x.x2 < y.x1 || y.x2 < x.x1 || x.y2 < y.y1 || y.y2 < x.y1;
}

static bool layout_ok(const struct upd89 *u, const char *done, enum updater_picture_id id) {
	struct page p;
	build_page(&p, u, done);
	set_status(&p, id);
	bool ok = whole(p.text) && (lv_obj_is_hidden(p.counts) || apart(p.text, p.counts));
	/* A last picture hides what it covers, all but the title. */
	const bool strip = lv_obj_get_y2(p.status) == p.strip_y + p.strip_h;
	const uint32_t n = lv_obj_get_child_count(p.screen);
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *o = lv_obj_get_child(p.screen, (int32_t)i);
		if (lv_obj_is_hidden(o) || (!strip && i > 0 && o != p.status))
			continue;
		ok &= !lv_obj_check_type(o, &lv_label_class) || whole(o);
		for (uint32_t j = i + 1; j < n; j++) {
			lv_obj_t *other = lv_obj_get_child(p.screen, (int32_t)j);
			if (!lv_obj_is_hidden(other) && (strip || other == p.status) && !apart(o, other)) {
				printf("update-page: parts %u and %u overlap\n", (unsigned)i, (unsigned)j);
				ok = false;
			}
		}
	}
	lv_obj_delete(p.screen);
	lv_obj_delete(lv_obj_get_parent(p.digits));
	return ok;
}

/* reading, writing, card, done, done-or-off (the SGOLD's), refused, failed; off: the UI again. */
bool update_page_command(const char *state) {
	static const struct {
		const char *name, *done;
		enum updater_picture_id id;
	} states[] = {{"reading", "update.done", UPDATER_PICTURE_READING},
	        {"writing", "update.done", UPDATER_PICTURE_WRITING},
	        {"card", "update.done", UPDATER_PICTURE_CARD},
	        {"done", "update.done", UPDATER_PICTURE_DONE},
	        {"done-or-off", "update.done_or_off", UPDATER_PICTURE_DONE},
	        {"refused", "update.done", UPDATER_PICTURE_REFUSED},
	        {"failed", "update.done", UPDATER_PICTURE_FAILED}};
	static const struct upd89 u = {.name = "FW89", .version = "2027-01-01-03", .total = 31u << 20};
	unsigned i = 0;
	if (image)
		lv_obj_delete(image);
	image = NULL;
	if (!strcmp(state, "off"))
		return true;
	while (i < sizeof(states) / sizeof(states[0]) && strcmp(states[i].name, state))
		i++;
	if (i == sizeof(states) / sizeof(states[0]))
		return false;
	const enum updater_picture_id id = states[i].id;
	const bool working = id != UPDATER_PICTURE_READING && id != UPDATER_PICTURE_REFUSED;
	size_t size;
	struct updater_request *r = ui_update_request(&u, states[i].done, 0, 64, &size, NULL);
	/* What an SGOLD phone has for it (platform/updater.h). */
	bool ok = r && (UI_SCREEN_W > 176 || size <= 384 * 1024) && layout_ok(&u, states[i].done, id);
	if (!r)
		return false;
	show(r, UPDATER_PICTURE_SCREEN);
	number(r, UPDATER_NUMBER_CHECKED, working ? "24.5" : "0.0");
	show(r, UPDATER_PICTURE_READING);
	bar(r, id == UPDATER_PICTURE_DONE ? 100 : working ? 70 : 10);
	for (int next = UPDATER_PICTURE_WRITING; next <= (int)id; next++) {
		if (next != UPDATER_PICTURE_WRITING && next != (int)id)
			continue;
		if (next == UPDATER_PICTURE_WRITING && !working)
			continue;
		show(r, next);
		if (r->counted & 1u << next) {
			number(r, UPDATER_NUMBER_WRITTEN, "20.1");
			number(r, UPDATER_NUMBER_SAME, "4.4");
		}
	}
	free(r);
	static lv_image_dsc_t dsc;
	dsc = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
	                               .w = UI_SCREEN_W, .h = UI_SCREEN_H, .stride = UI_SCREEN_W * 2},
	        .data_size = UI_SCREEN_W * UI_SCREEN_H * 2, .data = (const uint8_t *)px};
	image = lv_image_create(lv_layer_sys());
	lv_image_set_src(image, &dsc);
	return ok;
}
