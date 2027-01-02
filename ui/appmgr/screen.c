/* SPDX-License-Identifier: MIT */
/*
 * Screens: building one from its def (the SDK calls in fw89/ui.h record what build() asks for;
 * the objects are made afterwards), the chrome around the body, and the keys of the screen in
 * front.
 */
#include <fw89/system/ui.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/drive_strip.h>
#include <fw89/system/market_ui.h>
#include "ui/core.h"
#include "sdk_port.h"

char *ui_strdup(const char *s) {
	if (!s)
		return NULL;
	size_t n = strlen(s) + 1;
	char *d = lv_malloc(n);
	LV_ASSERT_MALLOC(d);
	memcpy(d, s, n);
	return d;
}

void ui_strset(char **dst, const char *s) {
	if (*dst == s || (*dst && s && !strcmp(*dst, s)))
		return;
	char *n = ui_strdup(s);
	lv_free(*dst);
	*dst = n;
}

/* A titleless terminal uses every row above the softkeys. */
static bool has_status(const fw89_screen *s) {
	return !s->full && (!UI_SQUARE || s->home) && (s->body != UI_BODY_TERMINAL || s->title);
}

/* A full-screen body (FW89_SCREEN_LAYOUT_FULL_SCREEN: a MIDlet's pixels) has no bars at all. */
int32_t ui_body_top(const fw89_screen *s) {
	if (s->full)
		return 0;
	return (has_status(s) ? UI_BAR_STATUS : 0) + (s->title ? UI_BAR_HEADER : 0);
}

int32_t ui_body_height(const fw89_screen *s) {
	if (s->full)
		return UI_SCREEN_H;
	return UI_SCREEN_H - UI_BAR_SOFTKEY - ui_body_top(s);
}

static void clear_record(fw89_screen *s) {
	ui_strset(&s->title, NULL);
	ui_strset(&s->pill, NULL);
	ui_strset(&s->sk_left, NULL);
	ui_strset(&s->sk_right, NULL);
	ui_strset(&s->text, NULL);
	ui_strset(&s->hint, NULL);
	ui_strset(&s->list_path, NULL);
	s->sk_icon = FW89_ICON_NONE;
	s->body = UI_BODY_NONE;
	s->title_data = false;
	s->tabs = false;
	s->gallery = NULL;
	s->drive_mask = 0;
	s->title_done = 0;
	s->wall = s->noclock = s->full = s->nopad = false;
	ui_panel_free(s);
}

void ui_screen_refresh_softkeys(fw89_screen *s) {
	if (!s->obj)
		return;
	/* A full-screen body has no bars, but an overlay on it needs its softkeys. */
	if (s->full && s->ov != UI_OV_NONE && !s->softkeys) {
		s->softkeys = ui_softkeys_create(s->obj, NULL, FW89_ICON_NONE, NULL);
	} else if (s->full && s->ov == UI_OV_NONE && s->softkeys) {
		lv_obj_delete(s->softkeys);
		s->softkeys = NULL;
	}
	const char *l = s->sk_left, *r = s->sk_right;
	uint16_t ic = s->sk_icon;
	ui_overlay_softkeys(s, &l, &ic, &r);
	if (ui_status.locked && s != ui_call_screen()) { /* a call's keys work */
		l = r = NULL;
		ic = FW89_ICON_LOCK_SIMPLE;
	}
	if (s->softkeys)
		ui_softkeys_set(s->softkeys, l, ic, r);
}

void ui_screen_build(fw89_screen *s) {
	clear_record(s);
	s->building = true;
	s->def->build(s);
	s->building = false;

	/* This opaque screen replaces every pixel. Avoid tracking the intermediate
	   bounds of each widget while the tree is built and laid out. */
	lv_display_t *display = lv_obj_get_display(ui_root());
	lv_display_enable_invalidation(display, false);
	s->obj = ui_box(ui_root());
	lv_obj_set_size(s->obj, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(s->obj, UI_C_BG, LV_OPA_COVER);
	const lv_image_dsc_t *wallpaper = s->wall ? ui_wallpaper() : NULL;
	if (wallpaper)
		lv_image_set_src(lv_image_create(s->obj), wallpaper);
	s->status = has_status(s) ? ui_statusbar_create(s) : NULL;
	if (s->status && !ui_theme_plain()) {
		/* The wallpaper shows through it. */
		lv_opa_t opa = ui_color_opa(UI_C_STATUSBAR_BACKGROUND);
		ui_set_bg(s->status, UI_C_STATUSBAR_BACKGROUND, s->wall ? (lv_opa_t)(opa * 4 / 5) : opa);
	}
	s->counter = NULL;
	s->header = s->title && !s->full ? ui_header_create(s) : NULL;
	if (s->header && s->drive_mask) {
		s->drive_strip = ui_row(s->header, 1);
		for (unsigned i = 0; i < FW89_DRIVE_COUNT; i++) {
			if (!(s->drive_mask & (1u << i)))
				continue;
			bool active = i == s->drive_index;
			char number[2] = {(char)('0' + i), 0};
			int side = ui_line(UI_T_SMALL);
			lv_obj_t *box = ui_box(s->drive_strip);
			lv_obj_set_size(box, side, side);
			lv_obj_set_style_radius(box, 2, 0);
			if (active)
				ui_set_bg(box, UI_C_HEADER_BADGE_BACKGROUND, LV_OPA_COVER);
			else {
				lv_obj_set_style_border_width(box, 1, 0);
				lv_obj_set_style_border_color(box, ui_color(UI_C_HEADER_SECONDARY_FOREGROUND), 0);
			}
			lv_obj_t *digit = ui_label(box, UI_T_SMALL,
			        active ? UI_C_HEADER_BADGE_FOREGROUND : UI_C_HEADER_SECONDARY_FOREGROUND,
			        number);
			lv_obj_center(digit);
		}
	}
	if (s->header && !s->wall)
		ui_set_area(s->header, UI_C_HEADER_BACKGROUND);
	ui_header_progress(s);
	s->bodyobj = ui_box(s->obj);
	lv_obj_set_pos(s->bodyobj, 0, ui_body_top(s));
	lv_obj_set_size(s->bodyobj, UI_SCREEN_W, ui_body_height(s));
	s->widget = NULL;
	switch (s->body) {
		case UI_BODY_LIST:
			if (!s->wall)
				ui_set_area(s->bodyobj, UI_C_LIST_BACKGROUND);
			ui_list_build(s);
			break;
		case UI_BODY_TEXT:
			ui_textview_build(s, s->text);
			break;
		case UI_BODY_EMPTY: {
			lv_obj_t *area = s->bodyobj;
			if (s->list_path) {
				ui_list_path(s);
				area = ui_box(s->bodyobj);
				lv_obj_set_y(area, UI_BAR_PATH);
				lv_obj_set_size(area, UI_SCREEN_W, ui_body_height(s) - UI_BAR_PATH);
			}
			ui_empty_build(area, s->empty_icon, s->text, s->hint);
			break;
		}
		case UI_BODY_CUSTOM:
			if (s->custom)
				s->custom(s, s->bodyobj);
			break;
		case UI_BODY_PANEL:
			ui_panel_build(s);
			break;
		case UI_BODY_TERMINAL:
			ui_set_area(s->bodyobj, UI_C_TERMINAL_BACKGROUND);
			ui_term_build(s);
			break;
		default:
			break;
	}
	/* An editor can have a passive list behind it. Only the editor takes keys. */
	if (s->editor) {
		s->body = UI_BODY_EDITOR;
		ui_editor_build(s);
	}
	s->softkeys = s->full ? NULL : ui_softkeys_create(s->obj, NULL, FW89_ICON_NONE, NULL);
	s->ovobj = NULL;
	s->sheet.rows = NULL;
	if (s->ov != UI_OV_NONE)
		ui_overlay_build(s);
	ui_screen_refresh_softkeys(s);
	lv_obj_update_layout(s->obj);
	lv_display_enable_invalidation(display, true);
	lv_obj_invalidate(s->obj);
}

void ui_screen_unbuild(fw89_screen *s) {
	if (!s->obj)
		return;
	ui_editor_keep_words(s);
	lv_obj_delete(s->obj);
	s->obj = s->status = s->header = s->counter = s->bodyobj = s->softkeys = s->ovobj = NULL;
	s->drive_strip = s->title_bar = NULL;
	s->sheet.rows = NULL;
	s->widget = NULL;
	ui_panel_unbuilt(s);
}

static void free_overlay(fw89_screen *s) {
	ui_strset(&s->sheet.title, NULL);
	for (unsigned i = 0; i < s->sheet.count; i++)
		ui_strset(&s->sheet.items[i], NULL);
	s->sheet.count = 0;
	struct fw89_dialog *d = &s->dialog.d;
	lv_free((char *)d->title);
	lv_free((char *)d->subject);
	lv_free((char *)d->subject_info);
	lv_free((char *)d->text);
	lv_free((char *)d->accept_label);
	lv_free((char *)d->dismiss_label);
	memset(d, 0, sizeof(*d));
	ui_strset(&s->progress.title, NULL);
	ui_strset(&s->progress.item, NULL);
	ui_strset(&s->progress.counts, NULL);
	ui_strset(&s->progress.bytes, NULL);
}

void ui_screen_overlay_close(fw89_screen *s) {
	if (s->ovobj) {
		lv_obj_delete(s->ovobj);
		s->ovobj = NULL;
	}
	s->sheet.rows = NULL;
	s->ov = UI_OV_NONE;
	free_overlay(s);
	ui_screen_refresh_softkeys(s);
	ui_changed();
}

/* Callbacks may close their own screen and return false. Invalidate every active
 * dispatch, including a nested key on the same screen, before the address is reused. */
struct key_dispatch {
	fw89_screen *screen;
	struct key_dispatch *previous;
};
static struct key_dispatch *dispatching;

void ui_screen_free(fw89_screen *s) {
	for (struct key_dispatch *d = dispatching; d; d = d->previous)
		if (d->screen == s)
			d->screen = NULL;
	sdk_store_screen_closed(s, s->below);
	if (s->def->destroy)
		s->def->destroy(s);
	ui_screen_unbuild(s);
	ui_editor_free(s);
	ui_term_free(s);
	free_overlay(s);
	clear_record(s);
	ui_icon_preview_free(s);
	lv_free(s);
}

/* Keys of the screen in front: its overlay, its own key function, its body, its app, then the
   conventions (back). Returns true if something used the key. */
static bool dispatch_key(fw89_screen *s, const struct fw89_key *k) {
	if (s->ov != UI_OV_NONE)
		return ui_overlay_key(s, k);
	if (s->def->key && (s->def->key(s, k) || !dispatching->screen))
		return true;
	switch (s->body) {
		case UI_BODY_LIST:
			if (ui_list_key(s, k))
				return true;
			break;
		case UI_BODY_TEXT:
			if (ui_textview_key(s, k))
				return true;
			break;
		case UI_BODY_EDITOR:
			if (ui_editor_key(s, k))
				return true;
			break;
		case UI_BODY_TERMINAL:
			if (ui_term_key(s, k))
				return true;
			break;
		default:
			break;
	}
	if (!dispatching->screen)
		return true;
	if (s->app && s->app->def->key && (s->app->def->key(s->app, k) || !dispatching->screen))
		return true;
	if (k->type == FW89_KEY_PRESS &&
	        (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)) {
		ui_back(s);
		return true;
	}
	return false;
}

bool ui_screen_key(fw89_screen *s, const struct fw89_key *k) {
	struct key_dispatch d = {s, dispatching};
	dispatching = &d;
	bool used = dispatch_key(s, k);
	dispatching = d.previous;
	return used || !d.screen;
}

/* --- fw89/ui.h: chrome and bodies ----------------------------------------------------------- */

void fw89_screen_set_title(fw89_screen *s, const char *title) {
	ui_strset(&s->title, title);
	s->title_lang = (uint8_t)ui_lang_get();
	/* Outside build, a title on screen changes in place: the header's first child. */
	if (!s->building && s->header && lv_obj_get_child_count(s->header)) {
		lv_label_set_text(lv_obj_get_child(s->header, 0), s->title ? s->title : "");
		ui_changed();
	}
}

void fw89_title_data(fw89_screen *s, const char *title) {
	ui_strset(&s->title, title);
	s->title_data = true;
}

void fw89_title_drives(fw89_screen *s, unsigned visible, unsigned current) {
	s->drive_mask = visible;
	s->drive_index = current;
}

void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	ui_strset(&s->pill, pill);
	/* Outside build, a pill already on screen changes in place: the header's third child, after
	   the title and the counter (ui_header_create). */
	if (!s->building && pill && s->header &&
	        lv_obj_get_child_count(s->header) == (s->drive_strip ? 4u : 3u)) {
		lv_label_set_text(lv_obj_get_child(s->header, 2), pill);
		ui_changed();
	}
}

void fw89_screen_set_title_progress(fw89_screen *s, int permille) {
	uint16_t done = permille < 0 ? 0 : (uint16_t)(LV_MIN(permille, 1000) + 1);
	if (done == s->title_done)
		return;
	s->title_done = done;
	if (!s->building && s->obj) {
		ui_header_progress(s);
		ui_changed();
	}
}

void fw89_screen_set_softkeys(fw89_screen *s, const char *left, uint16_t centre, const char *right) {
	ui_strset(&s->sk_left, left);
	ui_strset(&s->sk_right, right);
	s->sk_icon = centre;
	if (!s->building)
		ui_screen_refresh_softkeys(s);
}

void fw89_screen_set_list(fw89_screen *s, unsigned count, enum fw89_row_kind kind, fw89_row_callback row, unsigned focus) {
	s->body = UI_BODY_LIST;
	s->list.count = count;
	s->list.kind = kind == FW89_ROW_MIXED ? -1 : (int)kind;
	s->list.row = row;
	if (!s->list.has_state) {
		s->list.focus = focus;
		s->list.scroll = 0;
		s->list.has_state = true;
	}
	if (!s->building)
		fw89_screen_rebuild(s);
}

void fw89_list_set_path_line(fw89_screen *s, const char *path) {
	ui_strset(&s->list_path, path);
	if (!s->building)
		fw89_screen_rebuild(s);
}

void fw89_list_enable_digit_shortcuts(fw89_screen *s) {
	s->list.digits = true;
}

unsigned fw89_list_focused_row(fw89_screen *s) {
	return s->list.focus;
}

void fw89_list_set_focused_row(fw89_screen *s, unsigned focus) {
	s->list.focus = focus;
	if (!s->building)
		ui_list_redraw(s);
}

void fw89_list_keep_focus_on_row(fw89_screen *s, unsigned row) {
	if (s->list.kind >= 0)
		s->list.scroll +=
		        ((int32_t)row - (int32_t)s->list.focus) * ui_row_height((uint8_t)s->list.kind);
	fw89_list_set_focused_row(s, row);
}

void fw89_list_refresh_visible_rows(fw89_screen *s) {
	if (s->building || !s->widget)
		return;
	ui_list_redraw(s);
	ui_changed();
}

void fw89_textview(fw89_screen *s, const char *text) {
	s->body = UI_BODY_TEXT;
	s->text_small = s->text_log = s->text_nowrap = false;
	ui_strset(&s->text, text);
}

void fw89_title_tabs(fw89_screen *s, const char *left, const char *right, bool second) {
	fw89_screen_set_title(s, left);
	fw89_screen_set_title_badge(s, right);
	s->tabs = true;
	s->second_tab = second;
}

void fw89_textview_gallery(fw89_screen *s, const struct fw89_gallery *gallery, bool reveal) {
	s->gallery = gallery;
	if (reveal)
		s->text_scroll = INT32_MAX;
}

void fw89_textview_log(fw89_screen *s, const char *text) {
	fw89_textview(s, text);
	s->text_small = s->text_log = true;
}

void fw89_textview_dense(fw89_screen *s, const char *text) {
	fw89_textview(s, text);
	s->text_small = true;
}

void fw89_text_view_set_line_wrap(fw89_screen *s, bool on) {
	if (s->text_nowrap == !on)
		return;
	s->text_nowrap = !on;
	if (!s->building && s->body == UI_BODY_TEXT && s->widget) {
		ui_textview_rewrap(s);
		ui_changed();
	}
}

void fw89_screen_set_empty_message(fw89_screen *s, uint16_t icon, const char *line, const char *hint) {
	s->text_scroll = 0;
	s->body = UI_BODY_EMPTY;
	s->empty_icon = icon;
	ui_strset(&s->text, line);
	ui_strset(&s->hint, hint);
}

void fw89_screen_set_text_view(fw89_screen *s, const char *text, enum fw89_text_view_style style) {
	fw89_textview(s, text);
	s->text_small = style != FW89_TEXT_VIEW_NORMAL;
	s->text_log = style == FW89_TEXT_VIEW_LOG;
}
