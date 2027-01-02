/* SPDX-License-Identifier: MIT */
/*
 * The system layer, over every screen (LVGL's top layer): system dialogs with their own softkey
 * bar (low battery, battery empty with its countdown, the SIM PIN), the full-screen boot, shutdown
 * (or restart) and charging screens, the error dialog, the keypad-lock card, the volume HUD and
 * toasts (the mockups' modals, .boot, .chg, .lockc, .hud, .toast).
 */
#include <fw89/system/app.h>
#include <fw89/system/sim.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/audio.h>
#include <fw89/bus.h>
#include <powerd/powerd.h>

#include "ui/build.h"
#include "ui/core.h"
#include "ui/sounds.h"
#include "ui/port.h"
#include "ui_images.h"

/* The charging screen's own colours (the mockup's .chg: the phone is off, no theme). */
#define CHG_BG    0x000000
#define CHG_TEXT  0xF3F4F6
#define CHG_TEXT2 0xA3A9B3
#define CHG_TEXT3 0x6E747E
#define CHG_LEVEL 0x3DD68C

#define ERROR_MAX  4
#define NOTICE_MAX 8

static struct {
	enum ui_sysmodal modal;
	enum ui_sysmodal under; /* a dialog that returns after the alarm */
	int under_value;
	int value;
	uint32_t modal_next; /* battery empty: the next second of the countdown; boot: its end;
	                        shutdown: the switch-off */
	bool off_sent;
	bool restart; /* the shutdown screen is a restart's */
	uint32_t step_at; /* shutdown: "Stopping audio" gives way to "Saving files" */
	lv_obj_t *modal_obj;
	lv_obj_t *modal_keys;       /* its softkeys, for a dialog that is answered */
	const char *modal_l, *modal_r; /* what they say while the keypad isn't locked */
	uint16_t *boot_px; /* the boot image in the scheme of boot_serial, while shown */
	unsigned boot_serial;
	lv_image_dsc_t boot_dsc;
	lv_obj_t *chg_clock, *chg_fill, *chg_pct, *chg_state;
	/* The charging diagnostics' lines, in a box that scrolls. */
	lv_obj_t *diag_text, *diag_box, *diag_thumb;
	enum ui_sysmodal diag_back; /* what the diagnostics go back to */
	int32_t chg_inner;
	bool chg_pulse;
	enum ui_lock_card lock_card;
	uint32_t lock_until;
	lv_obj_t *lock_obj;
	unsigned hud_level, hud_max;
	uint32_t hud_until;
	bool hud_shown;
	lv_obj_t *hud_obj;
	char toast[UI_STR_LONGEST + 1];
	uint16_t toast_icon;
	uint32_t toast_until;
	bool toast_shown;
	lv_obj_t *toast_obj;
	/* Errors not yet closed, oldest first. */
	struct {
		char *text;
		const char *title; /* NULL: an error */
		bool in_call; /* raised during a call: shown over it */
		/* ui_notice_keep() */
		const char *left;
		void (*run)(void);
		void (*read)(void);
	} err[ERROR_MAX + NOTICE_MAX];
	unsigned err_n;
	lv_obj_t *err_obj, *err_box, *err_thumb, *err_keys;
	const char *err_built; /* the text err_obj shows */
	const char *err_left;
	/* SIM PIN */
	char pin[9]; /* the field, whatever pin_stage asks for */
	unsigned pin_n;
	char puk[9], new_pin[9]; /* typed in the stages before */
	enum { PIN_ENTER, PUK_ENTER, PUK_NEW, PUK_REPEAT } pin_stage;
	enum { PIN_EDIT, PIN_CHECKING, PIN_SHORT, PIN_WRONG, PIN_FAILED, PIN_DIFFER, PIN_DEAD } pin_state;
	int puk_tries; /* as pin_tries; 0: the SIM is unusable for good */
	int pin_tries; /* left, as the card last said: -1 unknown, 0 blocked */
	bool pin_dismissed; /* Reset when registration leaves PIN_REQUIRED. */
	bool pin_auto; /* the SIM asked for it (not the menu or ui-alert): it goes when that stops */
} L = {.pin_tries = -1, .puk_tries = -1};

/* --- SIM PIN (doc/ui/README.md, "SIM PIN") -------------------------------------------------- */

/* The digits typed: a PIN as stars, a PUK readable, because a mistake costs one of its tries. */
static const char *pin_field(void) {
	static char buf[sizeof(L.pin)];
	if (L.pin_stage == PUK_ENTER)
		return L.pin;
	for (unsigned i = 0; i < L.pin_n; i++)
		buf[i] = '*';
	buf[L.pin_n] = '\0';
	return buf;
}

static const char *pin_title(void) {
	static const char *const keys[] = {
	        "ui.pin_title", "ui.puk_title", "ui.puk_new_title", "ui.puk_repeat_title"};
	return ui_tr(L.pin_state == PIN_DEAD ? "ui.puk_dead_title" : keys[L.pin_stage]);
}

static const char *pin_message(void) {
	static char buf[160];
	bool puk = L.pin_stage == PUK_ENTER;
	int tries = puk ? L.puk_tries : L.pin_tries;
	switch (L.pin_state) {
		case PIN_CHECKING:
			return ui_tr("ui.pin_checking");
		case PIN_SHORT:
			return ui_tr(puk ? "ui.puk_short" : "ui.pin_short");
		case PIN_WRONG:
			if (tries > 0)
				return ui_trn(puk ? "ui.puk_wrong_tries" : "ui.pin_tries", tries, buf, sizeof(buf));
			return ui_tr(puk ? "ui.puk_wrong" : "ui.pin_wrong");
		case PIN_FAILED:
			if (tries > 0)
				return ui_trn(puk ? "ui.puk_failed_tries" : "ui.pin_failed_tries", tries, buf,
				        sizeof(buf));
			return ui_tr("ui.pin_failed");
		case PIN_DIFFER:
			return ui_tr("ui.puk_differ");
		case PIN_DEAD:
			return ui_tr("ui.puk_dead");
		case PIN_EDIT:
			break;
	}
	if (puk)
		return tries > 0 ? ui_trn("ui.puk_tries", tries, buf, sizeof(buf)) : ui_tr("ui.puk_text");
	if (L.pin_stage != PIN_ENTER)
		return ui_tr(L.pin_stage == PUK_NEW ? "ui.puk_new_text" : "ui.puk_repeat_text");
	/* A card that has lost attempts says so before the first one too. */
	return tries > 0 && tries < 3 ? ui_trn("ui.pin_tries", tries, buf, sizeof(buf)) :
	                                ui_tr("ui.pin_text");
}

static void pin_wipe(void) {
	memset(L.pin, 0, sizeof(L.pin));
	memset(L.puk, 0, sizeof(L.puk));
	memset(L.new_pin, 0, sizeof(L.new_pin));
	L.pin_n = 0;
}

static void pin_field_clear(void) {
	memset(L.pin, 0, sizeof(L.pin));
	L.pin_n = 0;
}

/* Where the dialog starts for what the card told. */
static void pin_start(void) {
	pin_wipe();
	L.pin_stage = L.pin_tries == 0 ? PUK_ENTER : PIN_ENTER;
	L.pin_state = L.pin_tries == 0 && L.puk_tries == 0 ? PIN_DEAD : PIN_EDIT;
}

bool ui_pin_blocked(void) {
	return L.pin_tries == 0;
}

const char *ui_pin_wanted(void) {
	return !ui_pin_blocked() ? "ui.simcode_pin_first" : L.puk_tries == 0 ? "ui.puk_dead" : "ui.puk_title";
}

static void pin_show(void) {
	ui_layer_rebuild();
	ui_changed();
}

/* The request's answer. False: the dialog has closed, nothing asks for a PIN any more. */
static bool pin_sent(int ret) {
	if (ret == -EBUSY || ret == -ENOSYS) {
		ui_sysmodal_close();
		return false;
	}
	if (ret == 0)
		L.pin_state = PIN_CHECKING;
	return true;
}

static void pin_submit(void) {
	if (L.pin_n < (L.pin_stage == PUK_ENTER ? 8 : 4)) {
		L.pin_state = PIN_SHORT;
		pin_show();
		return;
	}
	switch (L.pin_stage) {
		case PIN_ENTER:
			if (!pin_sent(fw89_sim_enter_pin(L.pin)))
				return;
			break;
		case PUK_ENTER:
			memcpy(L.puk, L.pin, sizeof(L.puk));
			pin_field_clear();
			L.pin_stage = PUK_NEW;
			L.pin_state = PIN_EDIT;
			break;
		case PUK_NEW:
			memcpy(L.new_pin, L.pin, sizeof(L.new_pin));
			pin_field_clear();
			L.pin_stage = PUK_REPEAT;
			L.pin_state = PIN_EDIT;
			break;
		case PUK_REPEAT:
			if (strcmp(L.pin, L.new_pin)) {
				pin_field_clear();
				L.pin_stage = PUK_NEW;
				L.pin_state = PIN_DIFFER;
				break;
			}
			int ret = fw89_sim_unblock_pin(L.puk, L.new_pin);
			pin_wipe();
			if (!pin_sent(ret))
				return;
			L.pin_stage = PUK_ENTER;
			if (ret != 0)
				L.pin_state = PIN_FAILED;
			break;
	}
	pin_show();
}

bool ui_pin_key(const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return true;
	if (L.pin_state == PIN_DEAD) {
		if (k->type == FW89_KEY_PRESS &&
		    (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END ||
		     k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT))
			ui_sysmodal_close();
		return true;
	}
	if (L.pin_state != PIN_CHECKING) {
		int d = fw89_key_digit(k);
		if (d >= 0) {
			if (L.pin_n < sizeof(L.pin) - 1) {
				L.pin[L.pin_n++] = (char)('0' + d);
				L.pin[L.pin_n] = '\0';
			}
			L.pin_state = PIN_EDIT;
			pin_show();
			return true;
		}
		if (k->code == FW89_KEY_CODE_STAR && L.pin_n) {
			L.pin[--L.pin_n] = '\0';
			L.pin_state = PIN_EDIT;
			pin_show();
			return true;
		}
	}
	if (k->type != FW89_KEY_PRESS)
		return true;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
		case FW89_KEY_ROLE_CENTER:
			if (L.pin_state != PIN_CHECKING)
				pin_submit();
			return true;
		case FW89_KEY_ROLE_SOFT_RIGHT:
		case FW89_KEY_ROLE_END:
			ui_sysmodal_close();
			return true;
		default:
			return true;
	}
}

/* The card's answer (FW89_SYSTEM_EVENT_SIM_PIN). After a good one the registration leaves PIN_REQUIRED,
 * which closes the dialog. */
void ui_pin_result(uint8_t result, uint8_t tries) {
	if (result == FW89_PIN_BLOCKED)
		L.pin_tries = 0;
	else if (result == FW89_PIN_ASKED || tries)
		L.pin_tries = tries;
	else
		L.pin_tries = -1;
	if (L.modal != UI_SYS_PIN)
		return;
	if (L.pin_tries == 0) {
		if (L.pin_stage == PIN_ENTER)
			pin_start();
		pin_show();
		return;
	}
	if (result == FW89_PIN_ASKED) {
		if (L.pin_stage != PIN_ENTER) {
			/* The card took a PUK whose answer was lost: "did not answer" stays, with the PIN's tries. */
			pin_wipe();
			L.pin_stage = PIN_ENTER;
			pin_show();
		} else if (L.pin_state == PIN_EDIT)
			pin_show();
		return;
	}
	pin_field_clear();
	if (result == FW89_PIN_OK && !L.pin_auto) {
		/* Opened by hand: the registration moves on without it. */
		ui_sysmodal_close();
		return;
	}
	L.pin_state = result == FW89_PIN_OK      ? PIN_CHECKING :
	              result == FW89_PIN_WRONG   ? PIN_WRONG :
	                                           PIN_FAILED;
	pin_show();
}

/* The card's answer to a PUK, or the tries it has (FW89_SYSTEM_EVENT_SIM_PUK). */
void ui_puk_result(uint8_t result, uint8_t tries) {
	if (result == FW89_PIN_OK) {
		L.pin_tries = L.puk_tries = -1;
		ui_toast_show(ui_tr("ui.puk_done"), FW89_ICON_SIM_CARD);
	} else {
		L.pin_tries = 0;
		if (result == FW89_PIN_BLOCKED)
			L.puk_tries = 0;
		else
			L.puk_tries = tries ? tries : -1;
	}
	if (L.modal != UI_SYS_PIN)
		return;
	if (result == FW89_PIN_ASKED && L.pin_stage != PIN_ENTER) {
		pin_show();
		return;
	}
	if (result == FW89_PIN_OK && !L.pin_auto) {
		ui_sysmodal_close();
		return;
	}
	pin_wipe();
	L.pin_stage = PUK_ENTER;
	L.pin_state = result == FW89_PIN_OK      ? PIN_CHECKING :
	              result == FW89_PIN_WRONG   ? PIN_WRONG :
	              result == FW89_PIN_BLOCKED ? PIN_DEAD :
	              result == FW89_PIN_ASKED   ? PIN_EDIT :
	                                           PIN_FAILED;
	pin_show();
}

/* The SIM asks for its PIN, or stopped asking. */
void ui_pin_required(bool required) {
	if (!required) {
		L.pin_dismissed = false;
		L.pin_tries = L.puk_tries = -1;
	}
	if (required) {
		if (L.pin_dismissed || L.modal != UI_SYS_NONE)
			return; /* ui_status_changed asks again when the other modal closes */
		ui_sysmodal_show(UI_SYS_PIN, 0);
		L.pin_auto = true;
	} else if (L.modal == UI_SYS_PIN && L.pin_auto) {
		ui_sysmodal_close();
	}
}

static bool expired(uint32_t until) {
	return !ui_test.hold && (int32_t)(ui_ms() - until) >= 0;
}

static lv_obj_t *banner(lv_obj_t *area) {
	lv_obj_t *b = ui_row(area, UI_SPACE_M);
	lv_obj_set_width(b, UI_SCREEN_W - 2 * UI_PAD);
	lv_obj_set_style_margin_bottom(b, UI_SPACE_M, 0);
	ui_set_bg(b, UI_C_RAISED, LV_OPA_COVER);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_border_color(b, ui_color(UI_C_LINE), 0);
	lv_obj_set_style_radius(b, UI_RADIUS_L, 0);
	lv_obj_set_style_pad_ver(b, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(b, UI_SPACE_M, 0);
	return b;
}

static void drop(lv_obj_t **o) {
	if (*o)
		lv_obj_delete(*o);
	*o = NULL;
}

static void build_toast(void) {
	drop(&L.toast_obj);
	if (!L.toast_shown)
		return;
	L.toast_obj = ui_overlay_area(lv_layer_top(), false, LV_FLEX_ALIGN_END);
	lv_obj_t *b = banner(L.toast_obj);
	ui_set_bg(b, UI_C_TOAST_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_border_color(b, ui_color(UI_C_TOAST_BORDER), 0);
	ui_icon(b, L.toast_icon | FW89_ICON_FILL, UI_IS_INLINE, UI_C_TOAST_ICON);
	lv_obj_t *t = ui_label(b, UI_T_CAPTION_STRONG, UI_C_TOAST_FOREGROUND, L.toast);
	lv_obj_set_flex_grow(t, 1);
	lv_obj_set_width(t, 1);
	ui_label_wrap(t, 3);
}

static void build_hud(void) {
	char v[8];
	drop(&L.hud_obj);
	if (!L.hud_shown)
		return;
	L.hud_obj = ui_overlay_area(lv_layer_top(), false, LV_FLEX_ALIGN_END);
	lv_obj_t *b = banner(L.hud_obj);
	ui_icon(b, (L.hud_level ? FW89_ICON_SPEAKER_HIGH : FW89_ICON_SPEAKER_NONE) | FW89_ICON_FILL,
	        UI_IS_INLINE, UI_C_TEXT);
	lv_obj_t *seg = ui_row(b, UI_SEGMENT_GAP);
	lv_obj_set_flex_grow(seg, 1);
	for (unsigned i = 0; i < L.hud_max; i++) {
		lv_obj_t *s = ui_box(seg);
		lv_obj_set_height(s, UI_SPACE_S + 2);
		lv_obj_set_flex_grow(s, 1);
		lv_obj_set_style_radius(s, 1, 0);
		ui_set_bg(s, i < L.hud_level ? UI_C_PROGRESS_FILL : UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	}
	snprintf(v, sizeof(v), "%u", L.hud_level);
	lv_obj_t *t = ui_label(b, UI_T_CAPTION_STRONG, UI_C_TEXT, v);
	lv_obj_set_style_min_width(t, UI_TYPE_CAPTION_SIZE, 0);
	lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_RIGHT, 0);
}

static void lock_text(lv_obj_t *card, const char *key) {
	lv_obj_t *t = ui_label(card, UI_T_CAPTION, UI_C_TEXT2, ui_tr(key));
	ui_label_wrap(t, 0);
	lv_obj_set_width(t, LV_PCT(100));
	lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
}

static void build_lock(void) {
	drop(&L.lock_obj);
	if (!L.lock_card)
		return;
	L.lock_obj = ui_box(lv_layer_top());
	lv_obj_set_size(L.lock_obj, UI_SCREEN_W, UI_SCREEN_H);
	if (L.lock_card == UI_LOCK_CARD_ASK)
		ui_softkeys_create(L.lock_obj, ui_tr("ui.ok"), FW89_ICON_NONE, NULL);
	lv_obj_t *c = ui_col(ui_overlay_area(L.lock_obj, true, LV_FLEX_ALIGN_CENTER), UI_SPACE_S);
	lv_obj_set_width(c, UI_SCREEN_W - 4 * UI_PAD);
	ui_set_bg(c, UI_C_RAISED, LV_OPA_COVER);
	lv_obj_set_style_border_width(c, 1, 0);
	lv_obj_set_style_border_color(c, ui_color(UI_C_LINE), 0);
	lv_obj_set_style_radius(c, UI_RADIUS_L, 0);
	lv_obj_set_style_pad_all(c, UI_SPACE_L, 0);
	ui_icon(c, FW89_ICON_LOCK_SIMPLE | FW89_ICON_FILL, UI_IS_HERO, UI_C_ACCENT_SECONDARY);
	lv_obj_t *t1 = ui_label(c, UI_T_TITLE, UI_C_TEXT, ui_tr("ui.keypad_locked"));
	ui_label_wrap(t1, 0);
	lv_obj_set_width(t1, LV_PCT(100));
	lv_obj_set_style_text_align(t1, LV_TEXT_ALIGN_CENTER, 0);
	if (L.lock_card == UI_LOCK_CARD_ASK) {
		lock_text(c, "ui.ok_to_unlock");
		return;
	}
	bool closed = L.lock_card == UI_LOCK_CARD_CLOSED;
	lv_obj_t *t2 = ui_row(c, UI_SPACE_XS);
	ui_label(t2, UI_T_CAPTION, UI_C_TEXT2, ui_tr(closed ? "ui.press" : "ui.hold"));
	if (closed) {
		ui_keycap(t2, "END", false);
		lock_text(c, "ui.or_open_slider");
		return;
	}
	lv_obj_t *k = ui_label(t2, UI_T_CAPTION_STRONG, UI_C_TEXT, "#");
	lv_obj_set_style_min_width(k, (UI_TYPE_CAPTION_SIZE * 3 + 1) / 2, 0);
	lv_obj_set_style_border_width(k, 1, 0);
	lv_obj_set_style_border_color(k, ui_color(UI_C_TEXT2), 0);
	lv_obj_set_style_radius(k, UI_RADIUS_S, 0);
	lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_CENTER, 0);
	ui_label(t2, UI_T_CAPTION, UI_C_TEXT2, ui_tr("ui.to_unlock"));
	lv_obj_t *bar = ui_box(c);
	lv_obj_set_size(bar, LV_PCT(100), UI_PROGRESS);
	lv_obj_set_style_radius(bar, 2, 0);
	ui_set_bg(bar, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	lv_obj_t *fill = ui_box(bar);
	lv_obj_set_size(fill, 0, UI_PROGRESS);
	lv_obj_set_style_radius(fill, 2, 0);
	ui_set_bg(fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
	if (L.lock_card == UI_LOCK_CARD_HOLDING && !ui_test.noanim) {
		lv_obj_update_layout(bar);
		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, fill);
		lv_anim_set_values(&a, 0, lv_obj_get_content_width(bar));
		lv_anim_set_duration(&a, UI_MOTION_LONG_PRESS_MS);
		lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_width);
		lv_anim_start(&a);
	}
}

static lv_obj_t *centred(lv_obj_t *parent, enum ui_type t, uint32_t color, const char *text,
        int32_t y) {
	lv_obj_t *l = ui_label(parent, t, UI_C_TEXT, text);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	lv_obj_set_width(l, UI_SCREEN_W - 2 * UI_PAD);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(l, UI_PAD, y);
	return l;
}

/* --- The boot image (ui_images.h) ---------------------------------------------------------- */

static uint32_t isqrt(uint32_t n) {
	uint32_t r = 0, b = 1u << 30;
	while (b > n)
		b >>= 2;
	for (; b; b >>= 2) {
		if (n >= r + b) {
			n -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
	}
	return r;
}

enum { R0 = UI_IMG_BOOT_R0, R1 = UI_IMG_BOOT_R1, R2 = UI_IMG_BOOT_R2 };

/* R = 16 x the distance from the box centre in half pixels, from n = 256 x its square. */
static int32_t boot_r(uint32_t n) {
	return n < (uint32_t)R0 * R0 ? 0 : n >= (uint32_t)R2 * R2 ? R2 : (int32_t)isqrt(n);
}

/* The glow's colour (8.8) at R. */
static void boot_glow(const uint16_t (*c)[3], int32_t rr, int32_t g[3]) {
	static const int32_t r[3] = {R0, R1, R2};
	static const int32_t inv[2] = {((1 << 20) + (R1 - R0) / 2) / (R1 - R0),
	                               ((1 << 20) + (R2 - R1) / 2) / (R2 - R1)};
	int k = rr < R0 ? 0 : rr >= R2 ? 2 : -1;
	if (k >= 0) {
		for (int i = 0; i < 3; i++)
			g[i] = c[k][i];
		return;
	}
	k = rr >= R1;
	int32_t t = ((rr - r[k]) * inv[k]) >> 8;
	t = t > 4096 ? 4096 : t;
	for (int i = 0; i < 3; i++)
		g[i] = (c[k][i] * 4096 + (c[k + 1][i] - c[k][i]) * t) >> 12;
}

static uint16_t boot_glow565(const uint16_t (*c)[3], int32_t rr) {
	int32_t g[3];
	boot_glow(c, rr, g);
	return (uint16_t)((uint32_t)g[0] >> 11 << 11 | (uint32_t)g[1] >> 10 << 5 | (uint32_t)g[2] >> 11);
}

/* y / 255 for y < 65536, without a division (Thumb has none, nor a long multiply). */
static uint32_t div255(uint32_t y) {
	return (y + 1) * 257 >> 16;
}

static void boot_image_free(void) {
	free(L.boot_px);
	L.boot_px = NULL;
}

/* The snowflake on the theme's glow, into the heap; the same computation as boot_compose() in
   tools/ui/gen_images.py. */
static const lv_image_dsc_t *boot_image(void) {
	enum {
		SIZE = UI_IMG_BOOT_SIZE,
		BOX = UI_IMG_BOOT_BOX,
		W = UI_IMG_BOOT_W,
		N = SIZE * SIZE,
		CUT = (BOX - W) / 2,
		SX = CUT - UI_IMG_BOOT_OFF
	};
	if (L.boot_px && L.boot_serial == ui_theme_serial())
		return &L.boot_dsc;
	boot_image_free();
	uint32_t t0 = ui_port_us();
	/* The glow in RGB565 changes at a few radii only: runs[i] holds from n = runs[i].n on. */
	struct glow_run {
		uint32_t n;
		uint16_t v;
	} *runs = malloc((R2 - R0 + 2) * sizeof(*runs));
	uint8_t *snow = malloc(N * 3);
	uint16_t *px = malloc(W * BOX * 2);
	if (!runs || !snow || !px ||
	        fw89_inflate(snow, N * 3, ui_img_boot_snow, sizeof(ui_img_boot_snow)) != N * 3) {
		printf("ui: no memory for the boot image\n");
		free(runs);
		free(snow);
		free(px);
		return NULL;
	}
	uint32_t t1 = ui_port_us();
	const uint16_t *rgb = (const uint16_t *)snow;
	const uint8_t *alpha = snow + N * 2;
	uint16_t c[3][3];
	for (int i = 0; i < 3; i++) {
		uint32_t glow = ui_color_argb(UI_C_BOOT_GLOW) >> (16 - 8 * i) & 255,
		         bg = ui_color_argb(UI_C_BG) >> (16 - 8 * i) & 255;
		c[0][i] = (uint16_t)(glow << 8);
		c[1][i] = (uint16_t)(((glow * UI_IMG_BOOT_MID + bg * (100 - UI_IMG_BOOT_MID)) * 256 + 50) /
		                     100);
		c[2][i] = (uint16_t)(bg << 8);
	}
	int nr = 0;
	runs[nr++] = (struct glow_run){0, boot_glow565(c, 0)};
	for (int32_t rr = R0; rr <= R2; rr++) {
		uint16_t v = boot_glow565(c, rr);
		if (v != runs[nr - 1].v)
			runs[nr++] = (struct glow_run){(uint32_t)(rr * rr), v};
	}
	/* The glow is symmetric about the box's centre: one quadrant, mirrored. Along a row of it n
	   falls, so the run only steps back. */
	for (int32_t y = 0; y <= BOX / 2; y++) {
		int32_t dy = 2 * y + 1 - BOX, i = nr - 1;
		uint16_t *row = px + y * W, *mrow = px + (BOX - 1 - y) * W;
		for (int32_t bx = CUT; bx <= BOX / 2; bx++) {
			int32_t dx = 2 * bx + 1 - BOX, x = bx - CUT, xm = BOX - 1 - bx - CUT;
			uint32_t n = (uint32_t)(dx * dx + dy * dy) << 8;
			while (runs[i].n > n)
				i--;
			row[x] = mrow[x] = runs[i].v;
			if (xm < W)
				row[xm] = mrow[xm] = runs[i].v;
		}
	}
	free(runs);
	for (int32_t sy = 0; sy < SIZE; sy++) {
		int32_t y = sy + UI_IMG_BOOT_OFF, dy = 2 * y + 1 - BOX;
		for (int32_t sx = 0; sx < SIZE; sx++) {
			int32_t x = sx - SX, dx = 2 * (x + CUT) + 1 - BOX;
			uint32_t a = alpha[sy * SIZE + sx], s = rgb[sy * SIZE + sx];
			if (a == 0 || x < 0 || x >= W)
				continue;
			if (a == 255) {
				px[y * W + x] = (uint16_t)s;
				continue;
			}
			int32_t g[3];
			boot_glow(c, boot_r((uint32_t)(dx * dx + dy * dy) << 8), g);
			/* The levels widened to 8 bits by repeating their top bits, then mixed in 8.8. */
			uint32_t r = s >> 11, gr = s >> 5 & 63, b = s & 31, na = 255 - a;
			r = div255(((uint32_t)g[0] * na + (r << 3 | r >> 2) * 256 * a) >> 11);
			gr = div255(((uint32_t)g[1] * na + (gr << 2 | gr >> 4) * 256 * a) >> 10);
			b = div255(((uint32_t)g[2] * na + (b << 3 | b >> 2) * 256 * a) >> 11);
			px[y * W + x] = (uint16_t)(r << 11 | gr << 5 | b);
		}
	}
	free(snow);
	L.boot_px = px;
	L.boot_serial = ui_theme_serial();
	L.boot_dsc = (lv_image_dsc_t){
	        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = W,
	                   .h = BOX, .stride = W * 2},
	        .data_size = W * BOX * 2,
	        .data = (const uint8_t *)px,
	};
	printf("ui: boot image: inflated in %lu us, drawn in %lu us, %u bytes\n",
	        (unsigned long)(t1 - t0), (unsigned long)(ui_port_us() - t1), (unsigned)(W * BOX * 2));
	return &L.boot_dsc;
}

/* .boot: the image on its glow, centred with the lines below it. */
static void build_boot(lv_obj_t *o, const char *line1, const char *line2) {
	ui_set_bg(o, UI_C_BG, LV_OPA_COVER);
	int32_t cap = ui_line(UI_T_CAPTION);
	int32_t art = UI_SQUARE ? UI_BOOT_IMAGE * 3 / 4 : UI_BOOT_IMAGE;
	int32_t total = art + UI_SPACE_S + cap + (line2 ? UI_SPACE_S + cap : 0);
	int32_t top = (UI_SCREEN_H - total) / 2;
	const lv_image_dsc_t *img = boot_image();
	if (img) {
		lv_obj_t *im = lv_image_create(o);
		lv_image_set_src(im, img);
		if (UI_SQUARE)
			lv_image_set_scale(im, LV_SCALE_NONE * 3 / 4);
		lv_obj_set_pos(im, (UI_SCREEN_W - (int32_t)img->header.w) / 2,
		        top - ((int32_t)img->header.h - art) / 2);
	}
	int32_t y = top + art + UI_SPACE_S;
	lv_obj_t *l = centred(o, UI_T_CAPTION, 0, line1, y);
	lv_obj_set_style_text_color(l, ui_color(UI_C_TEXT2), 0);
	if (line2) {
		l = centred(o, UI_T_CAPTION, 0, line2, y + cap + UI_SPACE_S);
		lv_obj_set_style_text_color(l, ui_color(UI_C_TEXT3), 0);
	}
}

static void pulse_opa(void *obj, int32_t v) {
	lv_obj_set_style_bg_opa(obj, (lv_opa_t)v, 0);
}

/* The level's pulse (the mockup's chg keyframes: 55 % to full and back), only while the screen
   is lit: a dark screen isn't redrawn. */
static void charge_pulse(bool on) {
	if (!L.chg_fill || on == L.chg_pulse)
		return;
	L.chg_pulse = on;
	if (ui_test.trace)
		printf("ui: charge pulse %s\n", on ? "on" : "off");
	if (!on) {
		lv_anim_delete(L.chg_fill, pulse_opa);
		lv_obj_set_style_bg_opa(L.chg_fill, LV_OPA_COVER, 0);
		return;
	}
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, L.chg_fill);
	lv_anim_set_values(&a, LV_OPA_COVER * 55 / 100, LV_OPA_COVER);
	lv_anim_set_duration(&a, UI_MOTION_CHARGE_PULSE_MS / 2);
	lv_anim_set_reverse_duration(&a, UI_MOTION_CHARGE_PULSE_MS / 2);
	lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
	lv_anim_set_exec_cb(&a, pulse_opa);
	lv_anim_start(&a);
}

/* The charging screen's changing parts, in place: a rebuild would restart the pulse. */
static void charging_update(void) {
	char buf[24];
	bool known = ui_status.battery != FW89_BATTERY_UNKNOWN;
	int level = !known ? 0 : ui_status.battery > 100 ? 100 : (int)ui_status.battery;
	ui_clock_text(buf, sizeof(buf));
	lv_label_set_text(L.chg_clock, buf);
	lv_obj_set_height(L.chg_fill, L.chg_inner * level / 100);
	snprintf(buf, sizeof(buf), "%d %%", level);
	lv_label_set_text(L.chg_pct, known ? buf : "");
	const char *state = level >= 100 ? "ui.charged" : "ui.charging";
	if (ui_power.charge == POWERD_CHARGE_FAULT)
		state = "ui.charge_fault";
	else if (ui_power.charge == POWERD_CHARGE_INHIBITED)
		state = "ui.charge_paused";
	else if (ui_power.charge == POWERD_CHARGE_FULL)
		state = "ui.charged";
	lv_label_set_text(L.chg_state, ui_tr(state));
}

/* .chg: the clock, a battery filled to the level, the percentage, the state and the hint. */
static void build_charging(lv_obj_t *o) {
	lv_obj_set_style_bg_color(o, lv_color_hex(CHG_BG), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	L.chg_clock = centred(o, UI_T_CAPTION, CHG_TEXT3, "", UI_SPACE_S);

	int32_t bw = UI_ICON_HERO * 9 / 10, bh = UI_ICON_HERO * (UI_SQUARE ? 14 : 16) / 10,
	        cap = UI_SPACE_S;
	int32_t head = ui_line(UI_T_HEADLINE), line = ui_line(UI_T_CAPTION);
	int32_t total = cap + bh + UI_SPACE_S + head + UI_SPACE_S + line;
	int32_t top = (UI_SCREEN_H - total) / 2 + (UI_SQUARE ? 0 : UI_SPACE_S / 2);
	lv_obj_t *nub = ui_box(o);
	lv_obj_set_size(nub, bw - 2 * (bw * 3 / 10), cap);
	lv_obj_set_pos(nub, (UI_SCREEN_W - bw) / 2 + bw * 3 / 10, top);
	lv_obj_set_style_bg_color(nub, lv_color_hex(CHG_TEXT2), 0);
	lv_obj_set_style_bg_opa(nub, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(nub, 2, 0);
	lv_obj_t *bat = ui_box(o);
	lv_obj_set_size(bat, bw, bh);
	lv_obj_set_pos(bat, (UI_SCREEN_W - bw) / 2, top + cap - 2);
	lv_obj_set_style_border_width(bat, 2, 0);
	lv_obj_set_style_border_color(bat, lv_color_hex(CHG_TEXT2), 0);
	lv_obj_set_style_radius(bat, UI_RADIUS_M, 0);
	lv_obj_set_style_bg_color(bat, lv_color_hex(CHG_BG), 0);
	lv_obj_set_style_bg_opa(bat, LV_OPA_COVER, 0);
	L.chg_inner = bh - 8;
	L.chg_fill = ui_box(bat);
	lv_obj_set_width(L.chg_fill, bw - 8);
	lv_obj_align(L.chg_fill, LV_ALIGN_BOTTOM_MID, 0, -4);
	lv_obj_set_style_bg_color(L.chg_fill, lv_color_hex(CHG_LEVEL), 0);
	lv_obj_set_style_bg_opa(L.chg_fill, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(L.chg_fill, 1, 0);
	lv_obj_t *bolt = ui_icon(bat, FW89_ICON_LIGHTNING | FW89_ICON_FILL, UI_IS_LIST, UI_C_TEXT);
	lv_obj_set_style_text_color(bolt, lv_color_white(), 0);
	lv_obj_center(bolt);

	int32_t y = top + cap + bh + UI_SPACE_S;
	L.chg_pct = centred(o, UI_T_HEADLINE, CHG_TEXT, "", y);
	L.chg_state = centred(o, UI_T_CAPTION, CHG_TEXT2, "", y + head + UI_SPACE_S);
	charging_update();
	L.chg_pulse = false;
	charge_pulse(!ui_test.noanim && !ui_power.dark);

	lv_obj_t *hint = ui_row(o, UI_SPACE_XS);
	lv_obj_t *parts[] = {
	        ui_label(hint, UI_T_CAPTION, UI_C_TEXT, ui_tr("ui.hold")),
	        ui_icon(hint, FW89_ICON_POWER, UI_IS_INLINE, UI_C_TEXT),
	        ui_label(hint, UI_T_CAPTION, UI_C_TEXT, ui_tr("ui.to_switch_on")),
	};
	for (unsigned i = 0; i < 3; i++)
		lv_obj_set_style_text_color(parts[i], lv_color_hex(CHG_TEXT3), 0);
	lv_obj_set_flex_align(hint, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_width(hint, UI_SCREEN_W);
	lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -UI_SPACE_M);
}

/* --- The charging diagnostics (doc/ui/README.md, "Charging diagnostics") ------------------ */

#define DIAG_REFRESH_MS 5000u

static const char *diag_name(const char *const *names, unsigned n, unsigned i) {
	return i < n ? names[i] : "?";
}
#define DIAG_NAME(names, i) diag_name(names, sizeof(names) / sizeof(names[0]), i)

static const char *const diag_states[] = {"none", "wait", "active", "full", "FAULT", "paused"};
static const char *const diag_reasons[] = {"ok", "PMIC overvoltage", "overvoltage", "short",
        "unexpected charging", "timeout", "temperature", "no temperature", "no voltage",
        "unsupported", "refused"};
static const char *const diag_paths[] = {"-", "stepped", "pulsed", "on/off", "steady"};

static void diag_dk(char *buf, size_t len, int dk) {
	if (dk < 0)
		snprintf(buf, len, "-");
	else
		snprintf(buf, len, "%d.%d C", (dk - 2730) / 10, abs(dk - 2730) % 10);
}

static void scroll_thumb(lv_obj_t *box, lv_obj_t *thumb) {
	if (!thumb)
		return;
	int32_t view = lv_obj_get_height(box);
	int32_t top = LV_MAX(lv_obj_get_scroll_top(box), 0);
	int32_t below = LV_MAX(lv_obj_get_scroll_bottom(box), 0);
	int32_t h = view * view / (view + top + below);
	lv_obj_set_hidden(lv_obj_get_parent(thumb), !(top + below));
	lv_obj_set_height(thumb, h);
	lv_obj_set_y(thumb, top + below ? (view - h) * top / (top + below) : 0);
}

static void diag_show(const char *text) {
	lv_label_set_text(L.diag_text, text);
	lv_obj_update_layout(L.diag_box);
	/* Shorter than before: no empty space under the last line. */
	int32_t over = -lv_obj_get_scroll_bottom(L.diag_box), top = lv_obj_get_scroll_top(L.diag_box);
	if (over > 0 && top > 0)
		lv_obj_scroll_by(L.diag_box, 0, over < top ? over : top, LV_ANIM_OFF);
	scroll_thumb(L.diag_box, L.diag_thumb);
}

/* Every DIAG_REFRESH_MS from powerd: labelled lines, readable at a glance. */
static void charge_diag_update(void) {
	struct powerd_charge_diag d;
	struct powerd_charge_history h;
	static char text[1024];
	char board[16], battery[16];
	size_t o = 0;
	if (!L.diag_text)
		return;
	int ret = ui_power_charge_diag(&d, &h);
	if (ret < 0) {
		snprintf(text, sizeof(text), "%s: %d", ui_tr("ui.chg_unavailable"), ret);
		diag_show(text);
		return;
	}
	diag_dk(board, sizeof(board), d.board_dk);
	diag_dk(battery, sizeof(battery), d.battery_dk);
#define ADD(...) o += (size_t)snprintf(text + o, o < sizeof(text) ? sizeof(text) - o : 0, __VA_ARGS__)
	ADD("%s: %s, %s\n", ui_tr("ui.chg_state"), DIAG_NAME(diag_states, d.state),
	        DIAG_NAME(diag_reasons, d.reason));
	ADD("%s: %s%s\n", ui_tr("ui.chg_path"), DIAG_NAME(diag_paths, d.path),
	        d.busy ? " (call)" : "");
	ADD("%s: %u", ui_tr("ui.chg_code"), d.code);
	if (d.path == POWERD_PATH_PULSED)
		ADD(", %s %u %%", ui_tr("ui.chg_duty"), d.duty);
	ADD("\n%s: %d / %d mV\n", ui_tr("ui.chg_volt"), d.low, d.high);
	ADD("%s: q %u, %d, e %d mV\n", ui_tr("ui.chg_step"), d.step_q, d.target, d.e);
	ADD(" %u>%u %%, n %u, %s %u\n", d.duty_before, d.duty, d.samples, ui_tr("ui.chg_in_pulse"),
	        d.in_pulse);
	if (d.rest_min != 0xFFFF)
		ADD(" %s %u / %u ms\n", ui_tr("ui.chg_rest"), d.rest_min, d.low_rest);
	ADD("%s: %s\n%s: %s\n", ui_tr("ui.chg_board"), board, ui_tr("ui.chg_battery"), battery);
	ADD("%s: %u / %u (%u:%02u h)\n", ui_tr("ui.chg_timer"), d.ticks, d.deadline,
	        d.ticks * 5u / 3600u, d.ticks * 5u / 60u % 60u);
	if (d.fault)
		ADD("%s: %s, %lu s\n", ui_tr("ui.chg_last_fault"), DIAG_NAME(diag_reasons, d.fault),
		        (unsigned long)d.fault_s);
	else
		ADD("%s: -\n", ui_tr("ui.chg_last_fault"));
	ADD("%s:\n", ui_tr("ui.chg_history"));
	for (unsigned i = 0; i < h.count && i < POWERD_CHARGE_HISTORY; i++)
		ADD(" %lu s %s %s %s %u\n", (unsigned long)h.at[i].s,
		        DIAG_NAME(diag_states, h.at[i].state), DIAG_NAME(diag_reasons, h.at[i].reason),
		        DIAG_NAME(diag_paths, h.at[i].path), h.at[i].code);
#undef ADD
	if (o && o < sizeof(text) && text[o - 1] == '\n')
		text[o - 1] = 0;
	diag_show(text);
	if (ui_test.trace)
		printf("ui: charge diag state=%u path=%u code=%u\n", d.state, d.path, d.code);
}

static void build_charge_diag(lv_obj_t *o) {
	lv_obj_set_style_bg_color(o, lv_color_hex(CHG_BG), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_t *t = centred(o, UI_T_BODY, CHG_TEXT, ui_tr("ui.chg_diag_title"), UI_SPACE_S);
	(void)t;
	int32_t top = UI_SPACE_S + ui_line(UI_T_BODY) + UI_SPACE_S;
	int32_t h = UI_SCREEN_H - top - ui_line(UI_T_CAPTION) - 2 * UI_SPACE_S;
	if (UI_SQUARE)
		h -= h % ui_line(UI_T_CAPTION);
	L.diag_box = ui_box(o);
	lv_obj_set_pos(L.diag_box, UI_PAD, top);
	lv_obj_set_size(L.diag_box, UI_SCREEN_W - 2 * UI_PAD - UI_SPACE_XS, h);
	L.diag_text = ui_label(L.diag_box, UI_T_CAPTION, UI_C_TEXT, "");
	lv_obj_set_style_text_color(L.diag_text, lv_color_hex(CHG_TEXT), 0);
	lv_obj_set_width(L.diag_text, LV_PCT(100));
	ui_label_wrap(L.diag_text, 0);
	lv_obj_t *track = ui_box(o);
	lv_obj_set_pos(track, UI_SCREEN_W - UI_SCROLLBAR, top);
	lv_obj_set_size(track, UI_SCROLLBAR, h);
	L.diag_thumb = ui_box(track);
	lv_obj_set_width(L.diag_thumb, UI_SCROLLBAR);
	lv_obj_set_style_bg_color(L.diag_thumb, lv_color_hex(CHG_TEXT3), 0);
	lv_obj_set_style_bg_opa(L.diag_thumb, LV_OPA_COVER, 0);
	lv_obj_t *back = ui_label(o, UI_T_CAPTION, UI_C_TEXT, ui_tr("ui.back"));
	lv_obj_set_style_text_color(back, lv_color_hex(CHG_TEXT3), 0);
	lv_obj_align(back, LV_ALIGN_BOTTOM_RIGHT, -UI_PAD, -UI_SPACE_S);
	charge_diag_update();
}

void ui_charge_diag_scroll(int lines) {
	if (!L.diag_box)
		return;
	lv_obj_scroll_by_bounded(L.diag_box, 0, -lines * ui_line(UI_T_CAPTION), LV_ANIM_OFF);
	scroll_thumb(L.diag_box, L.diag_thumb);
	ui_changed();
}

/* Back to the charging screen, or to what was shown. */
void ui_charge_diag_close(void) {
	if (L.diag_back == UI_SYS_CHARGING && ui_power.charge_mode)
		ui_sysmodal_show(UI_SYS_CHARGING, 0);
	else
		ui_sysmodal_close();
}

void ui_charge_diag_open(void) {
	enum ui_sysmodal m = ui_sysmodal_get();
	L.diag_back = m == UI_SYS_CHARGING ? UI_SYS_CHARGING : UI_SYS_NONE;
	ui_sysmodal_show(UI_SYS_CHARGE_DIAG, 0);
}

/* The dialogs' softkeys: the padlock while the keypad is locked, as on every screen, but for the
   call's, whose keys work then too. */
static void softkeys_lock(void) {
	bool lock = ui_status.locked && !ui_call_takes_keys();
	if (L.modal_keys)
		ui_softkeys_set(L.modal_keys, lock ? NULL : L.modal_l,
		        lock ? FW89_ICON_LOCK_SIMPLE : FW89_ICON_NONE, lock ? NULL : L.modal_r);
	if (L.err_keys)
		ui_softkeys_set(L.err_keys, lock ? NULL : L.err_left, lock ? FW89_ICON_LOCK_SIMPLE : FW89_ICON_CHECK,
		        lock ? NULL : ui_tr("ui.ok"));
}

static void build_modal(void) {
	char text[160];
	drop(&L.modal_obj);
	if (L.modal != UI_SYS_BOOT && L.modal != UI_SYS_SHUTDOWN)
		boot_image_free();
	L.chg_fill = NULL;
	L.chg_pulse = false;
	L.diag_text = L.diag_box = L.diag_thumb = NULL;
	L.modal_keys = NULL;
	if (L.modal == UI_SYS_NONE)
		return;
	L.modal_obj = ui_box(lv_layer_top());
	lv_obj_set_size(L.modal_obj, UI_SCREEN_W, UI_SCREEN_H);
	switch (L.modal) {
		case UI_SYS_BOOT: {
			char version[sizeof(UI_FW_BASE_VERSION) + 16];
			snprintf(version, sizeof(version), UI_FW_BASE_VERSION "-%s",
			        ui_test.build_fixed ? "0000000" : ui_build_commit);
			build_boot(L.modal_obj, version, NULL);
			return;
		}
		case UI_SYS_SHUTDOWN:
			build_boot(L.modal_obj, ui_tr(L.restart ? "ui.restarting" : "ui.switching_off"),
			        ui_tr(L.value == UI_SHUTDOWN_AUDIO ? "ui.stopping_audio" : "ui.saving_files"));
			return;
		case UI_SYS_CHARGING:
			build_charging(L.modal_obj);
			return;
		case UI_SYS_CHARGE_DIAG:
			build_charge_diag(L.modal_obj);
			return;
		default:
			break;
	}
	lv_obj_t *area = ui_overlay_area(L.modal_obj, true, LV_FLEX_ALIGN_CENTER);
	if (ui_power.alarm_mode || ui_power.charge_mode) {
		/* The phone isn't on: no idle screen behind the dialog. */
		lv_obj_set_style_bg_color(L.modal_obj, lv_color_black(), 0);
		lv_obj_set_style_bg_opa(L.modal_obj, LV_OPA_COVER, 0);
	}
	const char *l = NULL, *r = NULL;
	lv_obj_t *c;
	switch (L.modal) {
	case UI_SYS_PIN: {
		/* The dialog card: the SIM, the digits typed as stars, then the message. */
		lv_obj_t *col;
		c = ui_dialog_card(area, FW89_ICON_SIM_CARD,
			    L.pin_stage == PIN_ENTER ? UI_C_SEMANTIC_INFO : UI_C_SEMANTIC_ERROR,
			    pin_title());
		col = ui_col(c, UI_SPACE_XS);
		lv_obj_set_width(col, LV_PCT(100));
		lv_obj_set_style_pad_ver(col, UI_SQUARE ? 0 : UI_SPACE_S, 0);
		/* Eight digits fit, and the S75's clock font has no asterisk. */
		if (L.pin_state != PIN_DEAD)
			ui_label(col, UI_T_HEADLINE, UI_C_DIALOG_FOREGROUND, pin_field());
		lv_obj_t *m = ui_label(col, UI_SQUARE ? UI_T_CAPTION : UI_T_BODY,
			    L.pin_state == PIN_WRONG || L.pin_state == PIN_FAILED ||
			                    L.pin_state == PIN_DIFFER || L.pin_state == PIN_DEAD
			            ? UI_C_SEMANTIC_ERROR
			            : UI_C_DIALOG_SECONDARY_FOREGROUND,
			    pin_message());
		lv_obj_set_width(m, LV_PCT(100));
		ui_label_wrap(m, 0);
		if (L.pin_state != PIN_CHECKING && L.pin_state != PIN_DEAD)
			l = ui_tr("ui.ok");
		r = ui_tr(L.pin_state == PIN_DEAD ? "ui.ok" : "ui.cancel");
		text[0] = '\0';
		break;
	}
		case UI_SYS_ALARM: {
			char time[16];
			if (ui_reminder_shown()) {
				struct ui_reminder_card card;
				ui_reminder_card(&card);
				c = ui_dialog_card(area, FW89_ICON_CALENDAR_BLANK, UI_C_SEMANTIC_INFO, card.title);
				lv_obj_t *w = ui_label(c, UI_T_BODY, UI_C_DIALOG_FOREGROUND, card.when);
				lv_obj_set_width(w, LV_PCT(100));
				ui_label_wrap(w, 0);
				ui_label(c, UI_T_CAPTION, UI_C_DIALOG_SECONDARY_FOREGROUND, ui_tr("reminder.again"));
				lv_obj_t *t = ui_row(c, UI_SPACE_S);
				ui_icon(t, FW89_ICON_CARET_LEFT, UI_IS_INLINE, UI_C_ACCENT_SECONDARY);
				ui_label(t, UI_T_BODY, UI_C_DIALOG_FOREGROUND, card.again);
				ui_icon(t, FW89_ICON_CARET_RIGHT, UI_IS_INLINE, UI_C_ACCENT_SECONDARY);
				text[0] = '\0';
				l = ui_tr("alarm.snooze");
				r = ui_tr("reminder.close");
				break;
			}
			c = ui_dialog_card(area, FW89_ICON_ALARM, UI_C_SEMANTIC_INFO, ui_alarm_label());
			ui_clock_text(time, sizeof(time));
			char *half = strchr(time, ' '); /* "2:41 PM" */
			if (half)
				*half++ = '\0';
			lv_obj_t *t = ui_row(c, UI_SPACE_S);
			lv_obj_set_width(t, LV_PCT(100));
			lv_obj_set_flex_align(
			        t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
			ui_label(t, UI_T_DISPLAY, UI_C_DIALOG_FOREGROUND, time);
			if (half) {
				lv_obj_t *ap = ui_label(t, UI_T_TITLE, UI_C_DIALOG_FOREGROUND, half);
				lv_obj_set_height(ap, LV_SIZE_CONTENT);
				lv_obj_set_style_pad_bottom(ap, (UI_TYPE_DISPLAY_LINE - UI_TYPE_TITLE_LINE) / 4, 0);
			}
			text[0] = '\0';
			l = ui_tr("alarm.snooze");
			r = ui_tr("alarm.stop");
			break;
		}
		case UI_SYS_ALARM_ASK:
			c = ui_dialog_card(area, FW89_ICON_POWER, UI_C_SEMANTIC_INFO, ui_tr("alarm.name"));
			snprintf(text, sizeof(text), "%s", ui_tr("alarm.switch_on"));
			l = ui_tr("alarm.yes");
			r = ui_tr("alarm.no");
			break;
		case UI_SYS_LOW_BATTERY:
			c = ui_dialog_card(area, FW89_ICON_BATTERY_WARNING, UI_C_SEMANTIC_WARNING,
			        ui_tr("ui.battery_low"));
			fw89_trn("ui.battery_low_text", L.value, text, sizeof(text));
			r = ui_tr("ui.ok");
			break;
		default:
			c = ui_dialog_card(
			        area, FW89_ICON_BATTERY_EMPTY, UI_C_SEMANTIC_ERROR, ui_tr("ui.battery_empty"));
			fw89_trn("ui.battery_empty_text", L.value, text, sizeof(text));
			break;
	}
	if (text[0]) {
		lv_obj_t *t = ui_label(c, UI_T_BODY, UI_C_DIALOG_SECONDARY_FOREGROUND, text);
		lv_obj_set_width(t, LV_PCT(100));
		ui_label_wrap(t, 0);
	}
	lv_obj_t *keys = ui_softkeys_create(L.modal_obj, l, FW89_ICON_NONE, r);
	/* An alarm's keys work with the keypad locked too. */
	if ((l || r) && L.modal != UI_SYS_ALARM && L.modal != UI_SYS_ALARM_ASK) {
		L.modal_keys = keys;
		L.modal_l = l;
		L.modal_r = r;
	}
	softkeys_lock();
}

bool ui_sysmodal_under_call(void) {
	return L.modal != UI_SYS_BOOT && L.modal != UI_SYS_SHUTDOWN && L.modal != UI_SYS_CHARGING;
}

/* The battery-empty countdown only makes room while the phone rings. An alarm rings over an ended
   call's screen only. */
static bool modal_hidden(void) {
	return ui_call_shown && L.modal != UI_SYS_NONE && ui_sysmodal_under_call() &&
	       L.modal != UI_SYS_ALARM && L.modal != UI_SYS_ALARM_ASK &&
	       (L.modal != UI_SYS_BATTERY_EMPTY || ui_call_ringing());
}

static void restack(void);

/* --- Errors (doc/ui/README.md, "Errors") ----------------------------------------------------- */

/* The error to show now, or -1: a system dialog comes first, and so does a call, but for the
   errors raised during it, which only wait while the phone rings. */
static int error_due(void) {
	if (L.modal != UI_SYS_NONE && !modal_hidden())
		return -1;
	if (!ui_call_shown)
		return L.err_n ? 0 : -1;
	if (ui_call_ringing())
		return -1;
	for (unsigned i = 0; i < L.err_n; i++)
		if (L.err[i].in_call)
			return (int)i;
	return -1;
}

static void error_drop(void) {
	drop(&L.err_obj);
	L.err_box = L.err_thumb = L.err_keys = NULL;
	L.err_built = NULL;
}

static void build_error(const char *title, const char *text, const char *left) {
	L.err_built = text;
	L.err_left = left;
	/* On the square screen the toast ("Checking…") would lie on the answer's text. */
	if (UI_SQUARE && L.toast_shown) {
		L.toast_shown = false;
		drop(&L.toast_obj);
	}
	L.err_obj = ui_box(lv_layer_top());
	lv_obj_set_size(L.err_obj, UI_SCREEN_W, UI_SCREEN_H);
	lv_obj_t *area = ui_overlay_area(L.err_obj, true, LV_FLEX_ALIGN_CENTER);
	lv_obj_t *c = ui_dialog_card(area, title ? FW89_ICON_INFO : FW89_ICON_WARNING,
	        title ? UI_C_SEMANTIC_INFO : UI_C_SEMANTIC_WARNING, title ? title : ui_tr("ui.error"));
	lv_obj_t *row = ui_row(c, UI_SPACE_XS);
	lv_obj_set_width(row, LV_PCT(100));
	L.err_box = ui_box(row);
	lv_obj_set_width(L.err_box, 1);
	lv_obj_set_flex_grow(L.err_box, 1);
	lv_obj_set_height(L.err_box, LV_SIZE_CONTENT);
	lv_obj_t *t = ui_label(L.err_box, UI_T_BODY, UI_C_DIALOG_FOREGROUND, text);
	lv_obj_set_width(t, LV_PCT(100));
	ui_label_wrap(t, 0);
	lv_obj_update_layout(L.err_obj);
	/* A text too long for the screen scrolls. */
	int32_t over = lv_obj_get_height(c) + 2 * (UI_SQUARE ? UI_SPACE_XS : UI_PAD) -
	               lv_obj_get_height(area);
	if (over > 0) {
		int32_t h = lv_obj_get_height(L.err_box) - over;
		if (UI_SQUARE)
			h -= h % UI_TYPE_BODY_LINE;
		lv_obj_set_height(L.err_box, h);
		lv_obj_t *bar = ui_box(row);
		lv_obj_set_size(bar, UI_SCROLLBAR, h);
		ui_set_bg(bar, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
		L.err_thumb = ui_box(bar);
		lv_obj_set_width(L.err_thumb, UI_SCROLLBAR);
		ui_set_bg(L.err_thumb, UI_C_TEXT3, LV_OPA_COVER);
		lv_obj_update_layout(L.err_obj);
		scroll_thumb(L.err_box, L.err_thumb);
	}
	L.err_keys = ui_softkeys_create(L.err_obj, left, FW89_ICON_CHECK, ui_tr("ui.ok"));
	softkeys_lock();
}

/* Shows, changes or hides the dialog as the errors, the modals and the call now are. */
static void error_sync(void) {
	int i = error_due();
	const char *text = i < 0 ? NULL : L.err[i].text;
	if (text == L.err_built)
		return;
	error_drop();
	if (text)
		build_error(L.err[i].title, text, L.err[i].left);
	ui_changed();
}

static bool error_add(const char *title, const char *text) {
	unsigned same = 0; /* errors, or notices */
	for (unsigned i = 0; i < L.err_n; i++)
		same += !L.err[i].title == !title;
	char *copy = same < (title ? NOTICE_MAX : ERROR_MAX) ? ui_strdup(text) : NULL;
	if (!copy)
		return false;
	memset(&L.err[L.err_n], 0, sizeof(L.err[0]));
	L.err[L.err_n].text = copy;
	L.err[L.err_n].title = title;
	L.err[L.err_n++].in_call = ui_call_shown;
	restack();
	return true;
}

void ui_notice_show(const char *title, const char *text) {
	if (ui_test.trace)
		printf("ui: error %s\n", text);
	/* A failure that repeats before it was read is one dialog. */
	for (unsigned i = 0; i < L.err_n; i++) {
		if (!strcmp(L.err[i].text, text)) {
			L.err[i].in_call |= ui_call_shown;
			restack();
			return;
		}
	}
	if (!error_add(title, text))
		ui_toast_show(text, FW89_ICON_WARNING);
}

static int notice_of(const char *title) {
	for (unsigned i = 0; i < L.err_n; i++)
		if (L.err[i].title == title)
			return (int)i;
	return -1;
}

void ui_notice_replace(const char *title, const char *text) {
	int i = notice_of(title);
	char *copy = i >= 0 ? ui_strdup(text) : NULL;
	if (copy) {
		error_drop();
		lv_free(L.err[i].text);
		L.err[i].text = copy;
	} else {
		ui_notice_show(title, text);
		i = notice_of(title);
	}
	if (i >= 0)
		L.err[i].in_call = false;
	restack();
	ui_changed();
}

bool ui_notice_keep(const char *title, const char *text, const char *label, void (*run)(void),
        void (*read)(void)) {
	unsigned i = 0;
	while (i < L.err_n && L.err[i].read != read)
		i++;
	if (i < L.err_n) {
		char *copy = ui_strdup(text);
		if (!copy)
			return false;
		error_drop();
		lv_free(L.err[i].text);
		L.err[i].text = copy;
		L.err[i].title = title;
	} else if (!error_add(title, text)) {
		return false;
	}
	if (ui_test.trace)
		printf("ui: error %s\n", text);
	L.err[i].left = label;
	L.err[i].run = run;
	L.err[i].read = read;
	L.err[i].in_call = false;
	error_drop();
	restack();
	ui_changed();
	return true;
}

void ui_error_show(const char *text) {
	printf("ui: error \"%s\"\n", text);
	ui_notice_show(NULL, text);
}

void fw89_error_show(const char *text) {
	ui_error_show(text);
}

bool ui_error_shown(void) {
	return L.err_obj != NULL;
}

static void error_remove(int i) {
	if (i < 0)
		return;
	error_drop();
	lv_free(L.err[i].text);
	L.err_n--;
	memmove(&L.err[i], &L.err[i + 1], (L.err_n - (unsigned)i) * sizeof(L.err[0]));
	restack();
	ui_changed();
}

void ui_error_close(void) {
	int i = error_due();
	void (*read)(void) = i < 0 ? NULL : L.err[i].read;
	error_remove(i);
	if (read)
		read();
}

void ui_notice_close(const char *title) {
	error_remove(notice_of(title));
}

void ui_error_key(const struct fw89_key *k) {
	bool press = k->type == FW89_KEY_PRESS;
	if (press && (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_RIGHT)) {
		ui_error_close();
	} else if (press && k->role == FW89_KEY_ROLE_SOFT_LEFT && error_due() >= 0 &&
	           L.err[error_due()].run) {
		void (*run)(void) = L.err[error_due()].run;
		ui_error_close();
		run();
	} else if (L.err_thumb && (press || k->type == FW89_KEY_REPEAT) &&
	           (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		int32_t step = 2 * UI_TYPE_BODY_LINE;
		lv_obj_scroll_by_bounded(
		        L.err_box, 0, k->role == FW89_KEY_ROLE_UP ? step : -step, LV_ANIM_OFF);
		scroll_thumb(L.err_box, L.err_thumb);
		ui_changed();
	}
}

void ui_layer_call(void) {
	error_sync();
	softkeys_lock();
	if (!L.modal_obj || lv_obj_is_hidden(L.modal_obj) == modal_hidden())
		return;
	lv_obj_set_hidden(L.modal_obj, modal_hidden());
	ui_changed();
}

/* Keeps the layer's stacking: dialogs, errors, then the lock card, the HUD, the toast. */
static void restack(void) {
	ui_layer_call();
	lv_obj_t *order[] = {L.modal_obj, L.err_obj, L.lock_obj, L.hud_obj, L.toast_obj};
	for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); i++)
		if (order[i])
			lv_obj_move_foreground(order[i]);
}

void ui_layer_rebuild(void) {
	build_modal();
	error_drop();
	build_lock();
	build_hud();
	build_toast();
	restack();
}

void ui_toast_show(const char *text, uint16_t icon) {
	snprintf(L.toast, sizeof(L.toast), "%s", text);
	L.toast_icon = icon;
	L.toast_until = ui_ms() + UI_MOTION_TOAST_MS;
	L.toast_shown = true;
	build_toast();
	restack();
	ui_changed();
}

void fw89_toast_show(const char *text, uint16_t icon) {
	ui_toast_show(text, icon);
}

void ui_hud_show(unsigned level, unsigned max) {
	L.hud_level = level;
	L.hud_max = max;
	L.hud_until = ui_ms() + UI_MOTION_HUD_MS;
	L.hud_shown = true;
	build_hud();
	restack();
	ui_changed();
}

/* The stock's times for the closed phone (doc/hw/keypad.md fact 24). */
#define LOCK_CLOSED_MS 4000
#define LOCK_ASK_MS    3000

void ui_lock_card_show(enum ui_lock_card card) {
	L.lock_card = card;
	L.lock_until = ui_ms() + (card == UI_LOCK_CARD_CLOSED       ? LOCK_CLOSED_MS
	                                 : card == UI_LOCK_CARD_ASK ? LOCK_ASK_MS
	                                                            : UI_MOTION_LOCK_HINT_MS);
	build_lock();
	restack();
	ui_changed();
}

enum ui_lock_card ui_lock_card(void) {
	return L.lock_card;
}

void ui_lock_card_close(void) {
	L.lock_card = UI_LOCK_CARD_NONE;
	drop(&L.lock_obj);
	ui_changed();
}

void ui_sysmodal_show(enum ui_sysmodal m, int value) {
	bool dialog = m == UI_SYS_PIN || m == UI_SYS_LOW_BATTERY;
	if (L.modal == UI_SYS_ALARM && dialog) {
		L.under = m;
		L.under_value = value;
		return;
	}
	L.under = m == UI_SYS_ALARM && (L.modal == UI_SYS_PIN || L.modal == UI_SYS_LOW_BATTERY)
	                  ? L.modal
	                  : UI_SYS_NONE;
	L.under_value = L.value;
	if (ui_test.trace)
		printf("ui: sysmodal %d over %d\n", m, L.modal);
	if (m == UI_SYS_PIN && L.modal != UI_SYS_PIN) {
		/* A fresh field, whoever opens the dialog (ui_pin_required, the menu, ui-alert). */
		pin_start();
		L.pin_auto = false;
	}
	if (m != UI_SYS_SHUTDOWN)
		L.restart = false;
	L.modal = m;
	L.value = value;
	L.modal_next = ui_ms() + (m == UI_SYS_BOOT          ? UI_BOOT_MS :
	                          m == UI_SYS_CHARGE_DIAG ? DIAG_REFRESH_MS : 1000);
	L.step_at = ui_ms() + UI_SHUTDOWN_AUDIO_MS;
	build_modal();
	restack();
	ui_status_changed();
	ui_changed();
}

void ui_layer_status(void) {
	softkeys_lock();
	if (L.modal == UI_SYS_CHARGING && L.chg_fill) {
		charging_update();
		ui_changed();
	}
}

void ui_power_pending_alert(void) {
	int alert = ui_power.pending_alert;
	ui_power.pending_alert = 0;
	if (alert)
		ui_power_alert(alert, ui_power.pending_value);
}

void ui_boot_done(void) {
	ui_sysmodal_close();
	ui_power_pending_alert();
}

static void shutdown_step(int step) {
	if (ui_test.trace)
		printf("ui: shutdown step %s\n", step == UI_SHUTDOWN_AUDIO ? "audio" : "files");
	if (L.value != step) {
		L.value = step;
		build_modal();
		restack();
		ui_changed();
	}
}

static bool audio_active(void) {
	return ui_play_now()->state != FW89_PLAYBACK_STOPPED;
}

void ui_sysmodal_close(void) {
	if (L.modal == UI_SYS_PIN) {
		pin_wipe();
		if (ui_status.registration == FW89_REG_PIN_REQUIRED)
			L.pin_dismissed = true;
	}
	if (ui_test.trace)
		printf("ui: sysmodal %d closed\n", L.modal);
	enum ui_sysmodal under = L.under;
	L.modal = L.under = UI_SYS_NONE;
	if (under == UI_SYS_LOW_BATTERY ||
	        (under == UI_SYS_PIN && ui_status.registration == FW89_REG_PIN_REQUIRED)) {
		ui_sysmodal_show(under, L.under_value);
		return;
	}
	drop(&L.modal_obj);
	L.modal_keys = NULL;
	boot_image_free();
	error_sync();
	ui_status_changed();
	ui_changed();
}

enum ui_sysmodal ui_sysmodal_get(void) {
	return L.modal;
}

void ui_shutdown_show(bool restart, int step) {
	fw89_app *recorder = ui_app_running("screenrec");
	if (recorder)
		fw89_app_close(recorder);
	ui_apps_stop_work();
	if (L.modal != UI_SYS_SHUTDOWN) {
		ui_app_pause_front();
		ui_editor_keep_words(ui_front());
	}
	ui_sysmodal_show(UI_SYS_SHUTDOWN, step);
	if (L.restart != restart) {
		L.restart = restart;
		build_modal();
		restack();
	}
}

/* The steps follow powerd's order: audio stops, then the files are synced. The UI stops audiod
   itself while "Stopping audio" shows; powerd syncs after the UI has asked and stopped drawing. */
static void wind_down(bool restart) {
	if (ui_test.trace)
		printf("ui: %s\n", restart ? "restart" : "switch off");
	bool audio = audio_active();
	ui_shutdown_show(restart, audio ? UI_SHUTDOWN_AUDIO : UI_SHUTDOWN_FILES);
	shutdown_step(L.value);
	if (!audio) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
		/* No powerd on the S66 cable path. A new track can start before
		 * its status event reaches the UI. Stop it before syncing. */
		(void)fw89_audio_stop();
#endif
		return;
	}
	lv_refr_now(NULL);
	ui_core_trace();
	int err = fw89_audio_stop();
	if (ui_test.trace)
		printf("ui: audio stopped %d\n", err);
}

void ui_switch_off(void) {
	wind_down(false);
}

void ui_restart(void) {
	wind_down(true);
}

/* powerd is switching off by itself (battery empty, charger out in charge-only mode): the UI
   can't draw again, so it shows the first step that applies. */
void ui_power_shutdown_shown(bool restart) {
	if (L.modal != UI_SYS_SHUTDOWN) {
		ui_shutdown_show(restart, audio_active() ? UI_SHUTDOWN_AUDIO : UI_SHUTDOWN_FILES);
		shutdown_step(L.value);
	}
	L.off_sent = true;
	lv_refr_now(NULL);
	ui_core_trace();
	ui_port_freeze();
}

uint32_t ui_layer_tick(void) {
	uint32_t next = UI_TICK_NONE;

	/* The boot screen stays until the start is done (ui_core_started), and at least UI_BOOT_MS. */
	if (L.modal == UI_SYS_BOOT && !ui_power.starting && expired(L.modal_next))
		ui_boot_done();
	if (L.modal == UI_SYS_SHUTDOWN && L.value == UI_SHUTDOWN_AUDIO && !L.off_sent &&
	        expired(L.step_at))
		shutdown_step(UI_SHUTDOWN_FILES);
	if (!UI_SHELL_ONLY && L.modal == UI_SYS_SHUTDOWN && !L.off_sent && expired(L.modal_next)) {
		/* The last step is on the panel before the UI stops drawing. */
		L.off_sent = true;
		lv_refr_now(NULL);
		ui_core_trace();
		if (L.restart)
			ui_port_restart();
		else
			ui_port_switch_off();
	}
	if (L.modal == UI_SYS_BATTERY_EMPTY && expired(L.modal_next)) {
		L.modal_next += 1000;
		if (--L.value <= 0) {
			ui_switch_off();
		} else {
			build_modal();
			restack();
			ui_changed();
		}
	}
	if (L.modal == UI_SYS_CHARGING)
		charge_pulse(!ui_test.noanim && !ui_power.dark);
	if (L.modal == UI_SYS_CHARGE_DIAG && expired(L.modal_next)) {
		L.modal_next = ui_ms() + DIAG_REFRESH_MS;
		charge_diag_update();
		ui_changed();
	}
	if (L.toast_shown && expired(L.toast_until)) {
		L.toast_shown = false;
		drop(&L.toast_obj);
		ui_changed();
	}
	if (L.hud_shown && expired(L.hud_until)) {
		L.hud_shown = false;
		drop(&L.hud_obj);
		ui_changed();
	}
	if (L.lock_card && expired(L.lock_until))
		ui_lock_card_close();

	if (L.modal == UI_SYS_BOOT && !ui_power.starting)
		next = ui_tick_min(next, ui_tick_until(L.modal_next));
	if (L.modal == UI_SYS_SHUTDOWN && !L.off_sent)
		next = UI_TICK_ACTIVE;
	if (L.modal == UI_SYS_BATTERY_EMPTY || L.modal == UI_SYS_CHARGE_DIAG)
		next = ui_tick_min(next, ui_tick_until(L.modal_next));
	if (L.modal == UI_SYS_CHARGING && !ui_test.noanim && !ui_power.dark)
		next = UI_TICK_ACTIVE;
	if (L.toast_shown)
		next = ui_tick_min(next, ui_tick_until(L.toast_until));
	if (L.hud_shown)
		next = ui_tick_min(next, ui_tick_until(L.hud_until));
	if (L.lock_card)
		next = ui_tick_min(next, ui_tick_until(L.lock_until));
	return next;
}

void ui_toast_dismiss(void) {
	if (L.toast_shown) {
		L.toast_shown = false;
		drop(&L.toast_obj);
		ui_changed();
	}
}

/* With hold=1 nothing times out; the next key closes what would have. */
void ui_layer_close_transient(void) {
	if (!ui_test.hold)
		return;
	ui_toast_dismiss();
	if (L.hud_shown) {
		L.hud_shown = false;
		drop(&L.hud_obj);
		ui_changed();
	}
	if (L.lock_card && L.lock_card != UI_LOCK_CARD_ASK) /* the next key answers it */
		ui_lock_card_close();
}

bool ui_layer_transient(void) {
	return L.toast_shown || L.hud_shown || L.lock_card;
}

void ui_layer_path(char *buf, size_t len) {
	static const char *const names[] = {"", "+lowbattery", "+batteryempty", "+pin", "+boot",
	        "+shutdown", "+charging", "+chargediag", "+alarm", "+alarmask"};
	static const char *const lock_paths[] = {"", "+lock", "+lock", "+lockclosed", "+lockask"};
	size_t o = strlen(buf);
	snprintf(buf + o, len - o, "%s%s%s%s%s",
	        L.modal == UI_SYS_SHUTDOWN && L.restart ? "+restart"
	        : modal_hidden()                        ? ""
	                                                : names[L.modal],
	        L.err_obj ? "+error" : "", lock_paths[L.lock_card], L.hud_shown ? "+hud" : "",
	        L.toast_shown ? "+toast" : "");
}
