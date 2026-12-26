/* SPDX-License-Identifier: MIT */
/* Text that scrolls sideways. LVGL's label goes through all its letters at each step, those out of
 * sight included. Here they are drawn once, into a strip as long as the text, and a step shows
 * another part of the strip. */
#include <stdlib.h>
#include <string.h>

#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_area_private.h"
#include "src/widgets/label/lv_label_private.h"
#include "ui/marquee.h"

/* A longer text is left to LVGL. */
#define STRIP_MAX (24 * 1024)

struct strip {
	lv_image_dsc_t img; /* data: NULL until the text has moved */
	bool unfit;         /* emoji, a missing letter, too long or no memory: LVGL draws it */
};

struct painter {
	lv_draw_task_t task; /* first: what the callback gets */
	const struct strip *strip;
	uint8_t *px;
	bool unfit;
};

static void add_letter(lv_draw_task_t *task, lv_draw_glyph_dsc_t *letter, lv_draw_fill_dsc_t *fill,
        const lv_area_t *area) {
	struct painter *p = (struct painter *)task;
	(void)area;
	if (fill || letter->format < LV_FONT_GLYPH_FORMAT_A1 ||
	        letter->format > LV_FONT_GLYPH_FORMAT_A4) {
		p->unfit = true;
		return;
	}
	const lv_draw_buf_t *glyph = lv_font_get_glyph_bitmap(letter->g, letter->_draw_buf);
	if (!glyph)
		return;
	lv_area_t in;
	if (!lv_area_intersect(&in, letter->letter_coords, &p->task.clip_area))
		return;
	for (int32_t y = in.y1; y <= in.y2; y++) {
		const uint8_t *from = glyph->data +
		        (uint32_t)(y - letter->letter_coords->y1) * glyph->header.stride +
		        (in.x1 - letter->letter_coords->x1);
		uint8_t *to = p->px + (uint32_t)y * p->strip->img.header.stride + in.x1;
		/* Kerned letters may overlap: as if drawn one over the other. */
		for (int32_t x = in.x1; x <= in.x2; x++, from++, to++)
			*to = *to ? (uint8_t)(255 - (255 - *to) * (255 - *from) / 255) : *from;
	}
}

static void drop(struct strip *s) {
	free((void *)(uintptr_t)s->img.data);
	s->img.data = NULL;
	s->unfit = false;
}

static bool ready(struct strip *s, const lv_label_t *label, lv_draw_label_dsc_t *text) {
	int32_t w = label->text_size.x, h = lv_font_get_line_height(text->font);
	if ((s->img.data || s->unfit) && s->img.header.w == (uint32_t)w &&
	        s->img.header.h == (uint32_t)h)
		return !s->unfit;
	drop(s);
	s->img.header = (lv_image_header_t){.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
	        .w = (uint32_t)w, .h = (uint32_t)h, .stride = (uint32_t)w};
	s->img.data_size = (uint32_t)(w * h);
	s->unfit = true;
	if (w <= 0 || h <= 0 || w > STRIP_MAX / h || label->text_size.y > h)
		return false;
	uint8_t *px = calloc(1, s->img.data_size);
	if (!px)
		return false;
	struct painter p = {.strip = s, .px = px};
	p.task.clip_area = (lv_area_t){0, 0, w - 1, h - 1};
	p.task.draw_dsc = text;
	lv_draw_label_iterate_characters(&p.task, text, &p.task.clip_area, add_letter);
	if (p.unfit) {
		free(px);
		return false;
	}
	s->img.data = px;
	s->unfit = false;
	return true;
}

static void draw(lv_event_t *e) {
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	const lv_label_t *label = (const lv_label_t *)obj;
	if (label->long_mode != LV_LABEL_LONG_MODE_SCROLL || !label->offset.x ||
	        lv_obj_get_style_bg_opa(obj, 0) > LV_OPA_MIN)
		return;
	lv_draw_label_dsc_t text;
	lv_draw_label_dsc_init(&text);
	lv_obj_init_draw_label_dsc(obj, LV_PART_MAIN, &text);
	text.text = label->text;
	text.text_size = label->text_size;
	text.flag = LV_TEXT_FLAG_EXPAND;
	text.align = LV_TEXT_ALIGN_LEFT;
	struct strip *s = lv_event_get_user_data(e);
	if (!ready(s, label, &text))
		return;

	lv_area_t box, seen;
	lv_obj_get_content_coords(obj, &box);
	lv_layer_t *layer = lv_event_get_layer(e);
	const lv_area_t clip = layer->_clip_area;
	if (lv_area_intersect(&seen, &clip, &box)) {
		lv_draw_image_dsc_t d;
		lv_draw_image_dsc_init(&d);
		d.src = &s->img;
		d.opa = text.opa;
		d.recolor = text.color;
		d.recolor_opa = LV_OPA_COVER;
		lv_area_t at = {.x1 = box.x1 + label->offset.x, .y1 = box.y1};
		at.x2 = at.x1 + (int32_t)s->img.header.w - 1;
		at.y2 = at.y1 + (int32_t)s->img.header.h - 1;
		layer->_clip_area = seen;
		lv_draw_image(layer, &d, &at);
		layer->_clip_area = clip;
	}
	lv_event_stop_processing(e);
}

static void gone(lv_event_t *e) {
	struct strip *s = lv_event_get_user_data(e);
	drop(s);
	lv_free(s);
}

static struct strip *strip_of(lv_obj_t *label) {
	for (uint32_t i = 0; i < lv_obj_get_event_count(label); i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(label, i);
		if (lv_event_dsc_get_cb(d) == gone)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

void ui_marquee(lv_obj_t *label, bool on) {
	struct strip *s = strip_of(label);
	if (s) {
		drop(s);
		return;
	}
	if (!on || !(s = lv_malloc_zeroed(sizeof(*s))))
		return;
	lv_obj_add_event_cb(label, draw, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, s);
	lv_obj_add_event_cb(label, gone, LV_EVENT_DELETE, s);
}
