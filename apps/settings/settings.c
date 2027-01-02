/* SPDX-License-Identifier: MIT */
/*
 * Settings (doc/ui/README.md, "Settings"): sound, display, date and time (datetime.c), language,
 * keypad lock, storage, reset, About and Bluetooth. Bluetooth reflects the live controller.
 */
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <fw89/system/app.h>
#include <fw89/system/settings.h>
#include <fw89/system/sound.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/bluetooth.h>
#include <fw89/system/card.h>
#include <fw89/system/idle.h>
#include <fw89/system/store.h>
#include <fw89/system/target.h>
#include <fw89/system/t9.h>
#include <fw89/system/usb.h>

#include "settings.h"

/* --- Values --------------------------------------------------------------------------------- */

#define SYS_COUNT (FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS + 1)

/* The running clock's caps (D65), fastest first. */
#if defined(FW89_SGOLD_FULL)
/* SGOLD: the stock's 104, 52 and 26 MHz and the AHB's 208 (platform/cpu.h). */
#ifdef FW89_RAMBOOT
#define CPU_DEFAULT_MHZ 104
#else
#define CPU_DEFAULT_MHZ 208
#endif
static const int16_t cpu_caps[] = {208, 104, 52, 26};
#else
#define CPU_DEFAULT_MHZ 208
static const int16_t cpu_caps[] = {CPU_DEFAULT_MHZ, 104, 52};
#endif
#define N_CPU_CAPS (sizeof(cpu_caps) / sizeof(cpu_caps[0]))

static int32_t vals[SYS_COUNT] = {
        [FW89_SYSTEM_SETTING_LANGUAGE] = 0,
        [FW89_SYSTEM_SETTING_CLOCK_24H] = 1,
        [FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES] = 0,
        [FW89_SYSTEM_SETTING_VOLUME] = 9,
        [FW89_SYSTEM_SETTING_KEY_TONE_VOLUME] = 8,
        [FW89_SYSTEM_SETTING_EQUALIZER] = FW89_EQUALIZER_FLAT,
        [FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG] = 1,
        [FW89_SYSTEM_SETTING_BRIGHTNESS] = 5,
        [FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS] = 30,
        [FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS] = 0,
        [FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING] = 0,
        [FW89_SYSTEM_SETTING_KEY_CLICKS] = 0,
        [FW89_SYSTEM_SETTING_SLIDER_LOCK] = FW89_SLIDER_LOCK_ON_IDLE_SCREEN,
        [FW89_SYSTEM_SETTING_CPU_WIDGET] = 0,
        [FW89_SYSTEM_SETTING_CPU_MAX_MHZ] = CPU_DEFAULT_MHZ,
        [FW89_SYSTEM_SETTING_MEMORY_WIDGET] = 0,
        [FW89_SYSTEM_SETTING_AUTOMATIC_TIME] = 1,
        [FW89_SYSTEM_SETTING_BATTERY_PERCENT] = FW89_BATTERY_PERCENT_INSIDE_ICON,
};
static fw89_screen *storage, *sound, *display, *power; /* while they are open; power: Backlight, Keypad lock */
static int setting; /* inside st_set: the id whose FW89_EVENT_SYSTEM_SETTING needs no reading back */

static void load(int id) {
	int32_t v;
	if (fw89_system_setting_get(id, &v) == 0)
		vals[id] = v;
}

int32_t st_get(int id) {
	return id > 0 && id < SYS_COUNT ? vals[id] : 0;
}

static void save_error(int err) {
	fw89_error_show(fw89_tr(err == -ENOSPC ? "files.err_phone_full" : "settings.save_failed"));
}

int st_set(int id, int32_t value) {
	setting = id;
	int ret = fw89_system_setting_set(id, value);
	setting = 0;
	if (!ret)
		vals[id] = value;
	else {
		load(id);
		if (id != FW89_SYSTEM_SETTING_CPU_MAX_MHZ && (id < FW89_SYSTEM_SETTING_T9 || id >= FW89_SYSTEM_SETTING_AUTOMATIC_TIME))
			save_error(ret);
	}
	return ret;
}

static void on_event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type == FW89_EVENT_CARD && storage)
		fw89_list_refresh_visible_rows(storage);
	if (ev->type == FW89_EVENT_SYSTEM_SETTING && ev->data.system_setting.id != setting &&
	        ev->data.system_setting.id < SYS_COUNT) {
		load(ev->data.system_setting.id);
		datetime_changed();
		if (sound)
			fw89_list_refresh_visible_rows(sound);
		if (display)
			fw89_list_refresh_visible_rows(display);
		if (power)
			fw89_list_refresh_visible_rows(power);
	}
#ifndef FW89_NO_PHONE
	phone_event(ev);
#endif
}

/* --- Text ----------------------------------------------------------------------------------- */

const char *st_subst(char *buf, size_t len, const char *key, const char *v) {
	const char *t = fw89_tr(key), *at = strstr(t, "{v}");
	if (!at)
		snprintf(buf, len, "%s", t);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, v, at + 3);
	return buf;
}

const char *st_duration(char *buf, size_t len, int32_t seconds) {
	char n[12];
	bool min = seconds >= 60 && seconds % 60 == 0;
	snprintf(n, sizeof(n), "%ld", (long)(min ? seconds / 60 : seconds));
	return st_subst(buf, len, min ? "settings.min" : "settings.sec", n);
}

static const char *st_size(char *buf, size_t len, uint64_t bytes) {
	unsigned unit = 0;
	uint64_t scale = 1;
	while (unit < 3 && bytes >= scale * 1024) {
		scale *= 1024;
		unit++;
	}
	char ukey[32];
	snprintf(ukey, sizeof(ukey), "settings.units.%u", unit);
	uint64_t tenths = (bytes * 10 + scale / 2) / scale;
	if (unit == 0 || tenths >= 1000)
		snprintf(buf, len, "%llu %s", (unsigned long long)((tenths + 5) / 10), fw89_tr(ukey));
	else
		snprintf(buf, len, "%llu%s%llu %s", (unsigned long long)(tenths / 10),
		        fw89_tr("settings.decimal"), (unsigned long long)(tenths % 10), fw89_tr(ukey));
	return buf;
}

static void slider(struct fw89_row *r, const char *key, int32_t level, int max, char *buf) {
	snprintf(buf, 12, "%ld", (long)level);
	r->kind = FW89_ROW_SLIDER;
	r->label = fw89_tr(key);
	r->value = buf;
	r->slider_level = (uint8_t)level;
	r->slider_max = (uint8_t)max;
}

static void radio(struct fw89_row *r, const char *label, bool on) {
	r->label = label;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = on;
}

static void toggle(struct fw89_row *r, const char *key, bool on) {
	r->label = fw89_tr(key);
	r->tail = FW89_ROW_TAIL_TOGGLE;
	r->on = on;
}

static bool left_right(const struct fw89_key *k) {
	return (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT) &&
	       (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT);
}

/* Left/Right on a slider row: one step within min..max. */
static void step(fw89_screen *s, int id, int min, int max, const struct fw89_key *k) {
	int32_t v = st_get(id) + (k->role == FW89_KEY_ROLE_RIGHT ? 1 : -1);
	if (v < min || v > max)
		return;
	st_set(id, v);
	fw89_list_set_focused_row(s, fw89_list_focused_row(s));
}

static void back_softkeys(fw89_screen *s, bool centre) {
	fw89_screen_set_softkeys(s, NULL, centre ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

/* --- Sound ---------------------------------------------------------------------------------- */

enum {
	S_PROFILE,
	S_RINGTONE,
	S_MESSAGE_TONE,
	S_VIBRATION,
	S_MESSAGE_VIBRATION,
	S_MEDIA,
	S_TONES,
	S_CLICKS,
	S_EQ,
	S_UNPLUG,
	S_COUNT
};

static const struct fw89_screen_definition eq_def;

static const char *eq_name(int eq) {
	static char key[32];
	snprintf(key, sizeof(key), "music.eq_names.%d", eq);
	return fw89_tr(key);
}

static void sound_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[2][12], name[2][FW89_FILE_NAME_MAX_UTF16_UNITS * 3 + 1];
	char tone[FW89_RINGTONE_SIZE];
	switch (i) {
		case S_PROFILE:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_BELL;
			r->label = fw89_tr("sound.profile");
			r->second_line = profile_summary();
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case S_RINGTONE:
		case S_MESSAGE_TONE:
			fw89_ringtone_get((int)i - S_RINGTONE, tone, sizeof(tone));
			fw89_ringtone_get_name(tone, name[i - S_RINGTONE], sizeof(name[0]));
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_MUSIC_NOTES;
			r->label = fw89_tr(i == S_RINGTONE ? "sound.tone_call" : "sound.tone_message");
			r->second_line = name[i - S_RINGTONE];
			r->second_line_scrolls = tone[0] == '/';
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case S_VIBRATION:
		case S_MESSAGE_VIBRATION:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_VIBRATE;
			r->label = fw89_tr(i == S_VIBRATION ? "sound.vibration_call" : "sound.vibration_message");
			r->second_line = fw89_vibration_pattern_name((int)i - S_VIBRATION);
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		case S_MEDIA:
			slider(r, "settings.media", st_get(FW89_SYSTEM_SETTING_VOLUME), FW89_VOLUME_MAX, v[0]);
			break;
		case S_TONES:
			slider(r, "settings.tones", st_get(FW89_SYSTEM_SETTING_KEY_TONE_VOLUME), FW89_VOLUME_MAX, v[1]);
			break;
		case S_CLICKS:
			toggle(r, "settings.key_clicks", st_get(FW89_SYSTEM_SETTING_KEY_CLICKS));
			break;
		case S_EQ:
			r->kind = FW89_ROW_DOUBLE;
			r->icon = FW89_ICON_EQUALIZER;
			r->label = fw89_tr("settings.equalizer");
			r->second_line = eq_name(st_get(FW89_SYSTEM_SETTING_EQUALIZER));
			r->tail = FW89_ROW_TAIL_ARROW;
			break;
		default:
			toggle(r, "settings.pause_unplug", st_get(FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG));
			break;
	}
}

static void sound_destroy(fw89_screen *s) {
	(void)s;
	sound = NULL;
}

static void sound_build(fw89_screen *s) {
	sound = s;
	load(FW89_SYSTEM_SETTING_VOLUME);
	fw89_screen_set_title(s, fw89_tr("settings.sound"));
	fw89_screen_set_list(s, S_COUNT, FW89_ROW_MIXED, sound_row, 0);
	back_softkeys(s, true);
}

static bool sound_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focused_row(s);
	if (!left_right(k) || (f != S_MEDIA && f != S_TONES))
		return false;
	step(s, f == S_MEDIA ? FW89_SYSTEM_SETTING_VOLUME : FW89_SYSTEM_SETTING_KEY_TONE_VOLUME, 0, FW89_VOLUME_MAX, k);
	if (f == S_TONES)
		fw89_audio_play_system_sound(FW89_SYSTEM_SOUND_KEY);
	return true;
}

static void sound_activate(fw89_screen *s, unsigned row) {
	if (row == S_PROFILE) {
		profiles_push(fw89_screen_app(s));
		return;
	} else if (row == S_RINGTONE || row == S_MESSAGE_TONE) {
		fw89_ringtone_picker_push(fw89_screen_app(s), (int)row - S_RINGTONE);
		return;
	} else if (row == S_VIBRATION || row == S_MESSAGE_VIBRATION) {
		fw89_vibration_pattern_picker_push(fw89_screen_app(s), (int)row - S_VIBRATION);
		return;
	} else if (row == S_CLICKS)
		st_set(FW89_SYSTEM_SETTING_KEY_CLICKS, !st_get(FW89_SYSTEM_SETTING_KEY_CLICKS));
	else if (row == S_UNPLUG)
		st_set(FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG, !st_get(FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG));
	else if (row == S_EQ) {
		fw89_screen_push(fw89_screen_app(s), &eq_def, NULL);
		return;
	}
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition sound_def = {
        .id = "sound", .build = sound_build, .key = sound_key, .row_chosen = sound_activate,
        .destroy = sound_destroy};

/* The presets; the custom curve isn't settable through the SDK. */
static const uint8_t eqs[] = {FW89_EQUALIZER_FLAT, FW89_EQUALIZER_BASS, FW89_EQUALIZER_TREBLE, FW89_EQUALIZER_VOCAL,
        FW89_EQUALIZER_ROCK, FW89_EQUALIZER_POP, FW89_EQUALIZER_JAZZ, FW89_EQUALIZER_CLASSICAL};
#define N_EQS (sizeof(eqs) / sizeof(eqs[0]))

static void eq_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, eq_name(eqs[i]), st_get(FW89_SYSTEM_SETTING_EQUALIZER) == eqs[i]);
}

static void eq_build(fw89_screen *s) {
	unsigned focus = 0;
	for (unsigned i = 0; i < N_EQS; i++)
		if (eqs[i] == st_get(FW89_SYSTEM_SETTING_EQUALIZER))
			focus = i;
	fw89_screen_set_title(s, fw89_tr("settings.equalizer"));
	fw89_screen_set_list(s, N_EQS, FW89_ROW_SINGLE, eq_row, focus);
	back_softkeys(s, true);
}

static void eq_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYSTEM_SETTING_EQUALIZER, eqs[row])) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition eq_def = {
        .id = "equalizer", .build = eq_build, .row_chosen = eq_activate};

void st_line(char *buf, size_t len, const char *key, const char *text) {
	size_t n = strlen(buf);
	if (!text[0])
		return;
	if (key)
		snprintf(buf + n, len - n, "%s%s: %s", n ? "\n" : "", fw89_tr(key), text);
	else
		snprintf(buf + n, len - n, "%s%s", n ? "\n" : "", text);
}

/* --- Display -------------------------------------------------------------------------------- */

enum { D_BRIGHTNESS, D_BACKLIGHT, D_COUNT };

#define BRIGHTNESS_MAX 5

static const struct fw89_screen_definition backlight_def, percent_def, switcher_def;

static const char *const percents[] = {
        [FW89_BATTERY_PERCENT_HIDDEN] = "settings.percent_off",
        [FW89_BATTERY_PERCENT_BESIDE_ICON] = "settings.percent_beside",
        [FW89_BATTERY_PERCENT_INSIDE_ICON] = "settings.percent_inside",
};
#define N_PERCENTS (sizeof(percents) / sizeof(percents[0]))

static const char *switcher_look(bool list) {
	return fw89_tr(list ? "settings.look_list" : "settings.look_cards");
}

/* The editor counts a large widget once. Saving expands it to two display rows. */
struct widget_editor {
	struct fw89_idle_entry item[FW89_IDLE_ROWS];
	unsigned count, selected, original;
	bool moving;
};
static struct widget_editor widgets;
static const char *widget_size(unsigned size) {
	return fw89_tr(size == 1 ? "extras.widget_small" : "extras.widget_large");
}

static unsigned widget_used(void) {
	unsigned used = 0;
	for (unsigned i = 0; i < widgets.count; i++)
		if (widgets.item[i].key[0])
			used += widgets.item[i].size;
	return used;
}

static void widget_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	const struct fw89_idle_entry *entry = &widgets.item[i];
	const struct fw89_idle_info *info = fw89_idle_find(entry->key);
	r->label = fw89_idle_title(info);
	r->icon = info ? info->icon : FW89_ICON_FOLDER_SIMPLE_PLUS;
	r->label_scrolls = true;
	if (info) {
		r->tail = FW89_ROW_TAIL_VALUE;
		r->value = widget_size(entry->size);
	}
	if (entry->size == 2) {
		r->kind = FW89_ROW_DOUBLE;
		r->second_line = fw89_tr("extras.widget_two");
	}
	if (widgets.moving && i == widgets.selected)
		r->icon = FW89_ICON_ARROWS_LEFT_RIGHT;
}

static void widgets_build(fw89_screen *s) {
	if (!widgets.moving) {
		struct fw89_idle_layout layout;
		fw89_idle_read(&layout);
		widgets.count = 0;
		for (unsigned i = 0; i < fw89_idle_capacity(); i++)
			if (layout.row[i].size)
				widgets.item[widgets.count++] = layout.row[i];
	}
	char badge[16];
	snprintf(badge, sizeof(badge), "%u/%u", widget_used(), fw89_idle_capacity());
	fw89_screen_set_title(s, fw89_tr(widgets.moving ? "extras.widget_move" : "extras.widget"));
	fw89_screen_set_title_badge(s, badge);
	fw89_screen_set_list(s, widgets.count, FW89_ROW_MIXED, widget_row, 0);
	if (widgets.selected >= widgets.count)
		widgets.selected = widgets.count - 1;
	fw89_list_set_focused_row(s, widgets.selected);
	fw89_screen_set_softkeys(s, fw89_tr(widgets.moving ? "extras.widget_place" : "mainmenu.move"),
	        FW89_ICON_CHECK, fw89_tr(widgets.moving ? "ui.cancel" : "ui.back"));
}

static bool widget_save(const struct widget_editor *edit) {
	struct fw89_idle_layout layout = {0};
	unsigned pos = 0;
	for (unsigned i = 0; i < edit->count; i++) {
		if (pos >= fw89_idle_capacity())
			return false;
		layout.row[pos] = edit->item[i];
		pos += edit->item[i].size;
	}
	int err = fw89_idle_save(&layout);
	if (err)
		save_error(err);
	return !err;
}

struct widget_choice {
	uint8_t index, size;
};
static struct widget_choice choices[2 * FW89_IDLE_MAX + 1];

static bool widget_fits(unsigned size) {
	const struct fw89_idle_entry *old = &widgets.item[widgets.selected];
	return widget_used() + size <= fw89_idle_capacity() + (*old->key ? old->size : 0);
}

static void widget_choice_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	struct widget_choice choice = choices[i];
	if (!choice.size) {
		r->icon = FW89_ICON_TRASH;
		r->label = fw89_tr("mainmenu.remove");
		return;
	}
	const struct fw89_idle_info *info = fw89_idle_info(choice.index);
	if (!info)
		return;
	r->icon = info->icon;
	r->label = fw89_idle_title(info);
	r->label_scrolls = true;
	r->tail = FW89_ROW_TAIL_VALUE;
	r->value = widget_size(choice.size);
	r->dimmed = !widget_fits(choice.size);
}

static void widget_pick_build(fw89_screen *s) {
	const struct fw89_idle_entry *current = &widgets.item[widgets.selected];
	unsigned n = 0, focus = 0;
	if (*current->key)
		choices[n++] = (struct widget_choice){0};
	for (unsigned size = 1; size <= 2; size++) {
		for (unsigned i = 0; fw89_idle_info(i); i++) {
			const struct fw89_idle_info *info = fw89_idle_info(i);
			if (!(info->sizes & size))
				continue;
			bool used = false;
			for (unsigned j = 0; j < widgets.count; j++)
				if (j != widgets.selected && !strcmp(widgets.item[j].key, info->key))
					used = true;
			if (used)
				continue;
			if (size == current->size && !strcmp(current->key, info->key))
				focus = n;
			choices[n++] = (struct widget_choice){i, size};
		}
	}
	fw89_screen_set_title(s, fw89_tr(*current->key ? "extras.widget_change" : "extras.widget_add"));
	fw89_screen_set_list(s, n, FW89_ROW_SINGLE, widget_choice_row, focus);
	fw89_list_enable_digit_shortcuts(s);
	back_softkeys(s, true);
}

static void widget_pick_choose(fw89_screen *s, unsigned i) {
	struct widget_choice choice = choices[i];
	if (!widget_fits(choice.size)) {
		fw89_toast_show(fw89_tr("extras.widget_need"), FW89_ICON_WARNING);
		return;
	}
	struct widget_editor next = widgets;
	unsigned pos = next.selected;
	unsigned old = next.item[pos].size;
	unsigned size = choice.size ? choice.size : 1;
	if (size > old) {
		/* Prefer the following gap at equal distance. Never displace another widget. */
		unsigned gap = next.count;
		for (unsigned d = 1; d < next.count; d++) {
			if (pos + d < next.count && !*next.item[pos + d].key)
				gap = pos + d;
			else if (d <= pos && !*next.item[pos - d].key)
				gap = pos - d;
			if (gap < next.count)
				break;
		}
		if (gap >= next.count)
			return;
		next.count--;
		memmove(next.item + gap, next.item + gap + 1, (next.count - gap) * sizeof(next.item[0]));
		if (gap < pos)
			pos--;
	} else if (size < old) {
		memmove(next.item + pos + 2, next.item + pos + 1,
		        (next.count - pos - 1) * sizeof(next.item[0]));
		next.item[pos + 1] = (struct fw89_idle_entry){.size = 1};
		next.count++;
	}
	next.item[pos] = (struct fw89_idle_entry){.size = size};
	if (choice.size) {
		const struct fw89_idle_info *info = fw89_idle_info(choice.index);
		if (!info)
			return;
		strcpy(next.item[pos].key, info->key);
	}
	if (widget_save(&next)) {
		widgets.selected = pos;
		fw89_screen_pop(s);
	}
}

static const struct fw89_screen_definition widget_picker = {
        .id = "widget-pick", .build = widget_pick_build, .row_chosen = widget_pick_choose};

static void widget_activate(fw89_screen *s, unsigned row) {
	if (widgets.moving) {
		if (widget_save(&widgets)) {
			widgets.moving = false;
			fw89_screen_rebuild(s);
		}
	} else {
		widgets.selected = row;
		fw89_screen_push(fw89_screen_app(s), &widget_picker, NULL);
	}
}

static bool widget_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_LEFT && k->type == FW89_KEY_PRESS) {
		if (widgets.moving)
			widget_activate(s, widgets.selected);
		else {
			widgets.original = widgets.selected = fw89_list_focused_row(s);
			widgets.moving = true;
			fw89_screen_rebuild(s);
		}
		return true;
	}
	if (!widgets.moving)
		return false;
	if (k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		widgets.moving = false;
		widgets.selected = widgets.original;
		fw89_screen_rebuild(s);
		return true;
	}
	if (k->role != FW89_KEY_ROLE_UP && k->role != FW89_KEY_ROLE_DOWN)
		return false;
	unsigned from = widgets.selected, to = k->role == FW89_KEY_ROLE_UP ? from - 1 : from + 1;
	if (to < widgets.count) {
		struct fw89_idle_entry tmp = widgets.item[from];
		widgets.item[from] = widgets.item[to];
		widgets.item[to] = tmp;
		widgets.selected = to;
		fw89_screen_rebuild(s);
	}
	return true;
}

static const struct fw89_screen_definition widgets_def = {.id = "idle-widgets",
        .build = widgets_build,
        .row_chosen = widget_activate,
        .key = widget_key};

static void push_widgets(fw89_app *app) {
	widgets = (struct widget_editor){0};
	fw89_screen_push(app, &widgets_def, NULL);
}

static const struct fw89_screen_definition status_bar_def;

static bool launcher_at(unsigned row, struct fw89_store_item *item) {
	for (int i = 0; !fw89_store_item(i, item); i++)
		if (item->launcher && !item->memory && item->state == FW89_STORE_READY && !--row)
			return true;
	return false;
}

static void launcher_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	struct fw89_store_item item;
	if (i && !launcher_at(i, &item))
		return;
	r->label = !i ? fw89_tr("ui.builtin_home") : item.title ? item.title : item.name;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = !strcmp(fw89_launcher_selected(), i ? item.name : "");
}

static void launcher_build(fw89_screen *s) {
	struct fw89_store_item item;
	unsigned n = 1;
	for (int i = 0; !fw89_store_item(i, &item); i++)
		if (item.launcher && !item.memory && item.state == FW89_STORE_READY)
			n++;
	fw89_screen_set_title(s, fw89_tr("ui.launcher"));
	fw89_screen_set_list(s, n, FW89_ROW_SINGLE, launcher_row, 0);
	back_softkeys(s, true);
}

static void launcher_choose(fw89_screen *s, unsigned i) {
	struct fw89_store_item item;
	if ((i && !launcher_at(i, &item)) || fw89_launcher_select(i ? item.name : ""))
		fw89_error_show(fw89_tr("tools.failed"));
	else if (!i)
		fw89_screen_pop(s);
}

static const struct fw89_screen_definition launcher_def = {
        .id = "launcher", .build = launcher_build, .row_chosen = launcher_choose};

enum { A_THEME, A_ICONS, A_FONTS, A_WALLPAPER, A_STATUS, A_WIDGETS, A_GRID, A_SWITCHER, A_LAUNCHER, A_COUNT };

static void appearance_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == A_LAUNCHER) {
		r->label = fw89_tr("ui.launcher");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_THEME) {
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_IMAGES;
		r->label = fw89_tr("theme.title");
		r->second_line = themes_summary();
		r->second_line_scrolls = true;
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_ICONS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_SQUARES_FOUR;
		r->label = fw89_tr("icons.title");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_FONTS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("fonts.title");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_WALLPAPER) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_FILE_IMAGE;
		r->label = fw89_tr("settings.wallpaper");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_STATUS) {
		r->kind = FW89_ROW_SINGLE; /* no icon: the Russian name has no room for it */
		r->label = fw89_tr("settings.status_bar");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_WIDGETS) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_CLOCK;
		r->label = fw89_tr("extras.widget");
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	if (i == A_GRID) {
		toggle(r, "settings.menu_3x3", st_get(FW89_SYSTEM_SETTING_MENU_THREE_ROWS));
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	r->icon = FW89_ICON_CARDS;
	r->label = fw89_tr("settings.task_switcher");
	r->second_line = switcher_look(st_get(FW89_SYSTEM_SETTING_SWITCHER_LIST));
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void appearance_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.appearance"));
	fw89_screen_set_list(s, A_COUNT, FW89_ROW_MIXED, appearance_row, 0);
	back_softkeys(s, true);
}

static bool wallpaper_picked(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)ctx;
	if (fw89_wallpaper_set(path)) {
		fw89_error_show(fw89_tr("pictures.cant_wallpaper"));
		return false;
	}
	fw89_toast_show(fw89_tr("pictures.wallpaper_set"), FW89_ICON_CHECK_CIRCLE);
	return true;
}

static void wallpaper_chosen(fw89_screen *s, int i) {
	if (i == 0) {
		struct fw89_folder_picker pick = {
		        .title = fw89_tr("settings.wallpaper"), .chosen = wallpaper_picked};
		fw89_file_pick(fw89_screen_app(s), &pick, NULL);
	} else if (i == 1) {
		int ret = fw89_wallpaper_set(NULL);
		if (ret == 0)
			fw89_toast_show(fw89_tr("settings.wallpaper_done"), FW89_ICON_CHECK_CIRCLE);
		else
			save_error(ret);
	}
}

static void appearance_activate(fw89_screen *s, unsigned row) {
	fw89_app *app = fw89_screen_app(s);
	if (row == A_LAUNCHER)
		fw89_screen_push(app, &launcher_def, NULL);
	else if (row == A_THEME)
		themes_push(app);
	else if (row == A_ICONS)
		icon_packs_push(app);
	else if (row == A_FONTS)
		fonts_push(app);
	else if (row == A_WALLPAPER) {
		const char *items[] = {
		        fw89_tr("settings.wallpaper_pick"), fw89_tr("settings.default_location")};
		fw89_sheet(s, fw89_tr("settings.wallpaper"), items, 2, 0, wallpaper_chosen);
	} else if (row == A_STATUS)
		fw89_screen_push(app, &status_bar_def, NULL);
	else if (row == A_WIDGETS)
		push_widgets(app);
	else if (row == A_GRID) {
		st_set(FW89_SYSTEM_SETTING_MENU_THREE_ROWS, !st_get(FW89_SYSTEM_SETTING_MENU_THREE_ROWS));
		fw89_list_set_focused_row(s, row);
	} else if (row == A_SWITCHER)
		fw89_screen_push(app, &switcher_def, NULL);
}

static const struct fw89_screen_definition appearance_def = {
        .id = "appearance", .build = appearance_build, .row_chosen = appearance_activate};

enum { BAR_CPU, BAR_RAM, BAR_PERCENT, BAR_COUNT };

static void status_bar_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == BAR_CPU)
		toggle(r, "settings.cpu_widget", st_get(FW89_SYSTEM_SETTING_CPU_WIDGET));
	else if (i == BAR_RAM)
		toggle(r, "settings.ram_widget", st_get(FW89_SYSTEM_SETTING_MEMORY_WIDGET));
	else {
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_BATTERY_FULL;
		r->label = fw89_tr("settings.percent");
		r->second_line = fw89_tr(percents[st_get(FW89_SYSTEM_SETTING_BATTERY_PERCENT)]);
		r->tail = FW89_ROW_TAIL_ARROW;
	}
}

static void status_bar_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.status_bar"));
	fw89_screen_set_list(s, BAR_COUNT, FW89_ROW_MIXED, status_bar_row, 0);
	back_softkeys(s, true);
}

static void status_bar_activate(fw89_screen *s, unsigned row) {
	if (row == BAR_PERCENT) {
		fw89_screen_push(fw89_screen_app(s), &percent_def, NULL);
		return;
	}
	int id = row == BAR_CPU ? FW89_SYSTEM_SETTING_CPU_WIDGET : FW89_SYSTEM_SETTING_MEMORY_WIDGET;
	st_set(id, !st_get(id));
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition status_bar_def = {
        .id = "status-bar", .build = status_bar_build, .row_chosen = status_bar_activate};

static void display_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[12], sub[16];
	if (i == D_BRIGHTNESS) {
		slider(r, "settings.brightness", st_get(FW89_SYSTEM_SETTING_BRIGHTNESS), BRIGHTNESS_MAX, v);
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	r->icon = FW89_ICON_TIMER;
	r->label = fw89_tr("settings.backlight");
	r->second_line = st_duration(sub, sizeof(sub), st_get(FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS));
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void power_destroy(fw89_screen *s) {
	if (power == s)
		power = NULL;
}

static void display_destroy(fw89_screen *s) {
	(void)s;
	display = NULL;
}

static void display_build(fw89_screen *s) {
	display = s;
	fw89_screen_set_title(s, fw89_tr("settings.display"));
	fw89_screen_set_list(s, D_COUNT, FW89_ROW_MIXED, display_row, 0);
	back_softkeys(s, true);
}

static bool display_key(fw89_screen *s, const struct fw89_key *k) {
	if (!left_right(k) || fw89_list_focused_row(s) != D_BRIGHTNESS)
		return false;
	step(s, FW89_SYSTEM_SETTING_BRIGHTNESS, 1, BRIGHTNESS_MAX, k);
	return true;
}

static void display_activate(fw89_screen *s, unsigned row) {
	if (row == D_BACKLIGHT)
		fw89_screen_push(fw89_screen_app(s), &backlight_def, NULL);
}

static const struct fw89_screen_definition display_def = {
        .id = "display", .build = display_build, .key = display_key, .row_chosen = display_activate,
        .destroy = display_destroy};

static void switcher_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, switcher_look(i), st_get(FW89_SYSTEM_SETTING_SWITCHER_LIST) == (int32_t)i);
}

static void switcher_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.task_switcher"));
	fw89_screen_set_list(s, 2, FW89_ROW_SINGLE, switcher_row, (unsigned)st_get(FW89_SYSTEM_SETTING_SWITCHER_LIST));
	back_softkeys(s, true);
}

static void switcher_activate(fw89_screen *s, unsigned row) {
	st_set(FW89_SYSTEM_SETTING_SWITCHER_LIST, (int32_t)row);
	fw89_screen_rebuild(s);
}

static const struct fw89_screen_definition switcher_def = {
        .id = "switcher", .build = switcher_build, .row_chosen = switcher_activate};

static const int16_t backlights[] = {10, 15, 30, 60, 120, 300};
#define N_BACKLIGHTS (sizeof(backlights) / sizeof(backlights[0]))

static void backlight_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_BACKLIGHTS][16];
	radio(r, st_duration(label[i], sizeof(label[i]), backlights[i]),
	        st_get(FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS) == backlights[i]);
}

static void backlight_build(fw89_screen *s) {
	power = s;
	unsigned focus = 0;
	for (unsigned i = 0; i < N_BACKLIGHTS; i++)
		if (backlights[i] == st_get(FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS))
			focus = i;
	fw89_screen_set_title(s, fw89_tr("settings.backlight"));
	fw89_screen_set_list(s, N_BACKLIGHTS, FW89_ROW_SINGLE, backlight_row, focus);
	back_softkeys(s, true);
}

static void backlight_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS, backlights[row])) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition backlight_def = {
        .id = "backlight", .build = backlight_build, .row_chosen = backlight_activate,
        .destroy = power_destroy};

static void percent_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	radio(r, fw89_tr(percents[i]), st_get(FW89_SYSTEM_SETTING_BATTERY_PERCENT) == (int32_t)i);
}

static void percent_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.percent"));
	fw89_screen_set_list(s, N_PERCENTS, FW89_ROW_SINGLE, percent_row, (unsigned)st_get(FW89_SYSTEM_SETTING_BATTERY_PERCENT));
	back_softkeys(s, true);
}

static void percent_activate(fw89_screen *s, unsigned row) {
	if (st_set(FW89_SYSTEM_SETTING_BATTERY_PERCENT, (int32_t)row)) {
		fw89_screen_rebuild(s);
		return;
	}
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition percent_def = {
        .id = "battery-percent", .build = percent_build, .row_chosen = percent_activate};

/* --- Language ------------------------------------------------------------------------------- */

enum {
	L_INTERFACE,
	L_ENGLISH,
	L_RUSSIAN,
	L_TAGS,
	L_LATIN1,
	L_CP1251,
	L_INPUT,
	L_T9,
	L_LEARN,
	L_DICTIONARY,
	L_COUNT
};

static void language_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	switch (i) {
		case L_INPUT:
			r->kind = FW89_ROW_SECTION;
			r->label = fw89_tr("t9.input");
			break;
		case L_T9:
			toggle(r, "t9.predict", st_get(FW89_SYSTEM_SETTING_T9));
			break;
		case L_LEARN:
			toggle(r, "t9.learn", st_get(FW89_SYSTEM_SETTING_T9_LEARNING));
			break;
		case L_DICTIONARY:
			r->label = fw89_tr("t9.dictionary");
			break;
		case L_INTERFACE:
		case L_TAGS:
			r->kind = FW89_ROW_SECTION;
			r->label = fw89_tr(i == L_TAGS ? "settings.tags" : "settings.interface");
			break;
		case L_ENGLISH:
		case L_RUSSIAN:
			/* Each language in its own. */
			radio(r, i == L_ENGLISH ? "English" : "Русский",
			        st_get(FW89_SYSTEM_SETTING_LANGUAGE) == (int32_t)(i - L_ENGLISH));
			break;
		default:
			r->kind = FW89_ROW_DOUBLE;
			radio(r, fw89_tr(i == L_LATIN1 ? "settings.latin1" : "settings.cp1251"),
			        st_get(FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING) == (i == L_CP1251));
			r->second_line = fw89_tr(i == L_LATIN1 ? "settings.latin1_sub" : "settings.cp1251_sub");
			break;
	}
}

static void language_build(fw89_screen *s) {
	/* The SDK rebuilds this screen before st_set returns. */
	load(FW89_SYSTEM_SETTING_LANGUAGE);
	fw89_screen_set_title(s, fw89_tr("settings.language"));
	unsigned count = L_COUNT;
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	count = L_INPUT;
#endif
	fw89_screen_set_list(s, count, FW89_ROW_MIXED, language_row, L_ENGLISH + (unsigned)st_get(FW89_SYSTEM_SETTING_LANGUAGE));
	back_softkeys(s, true);
}

static void dictionary_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char word[FW89_T9_BYTES];
	if (i < 2)
		r->label = fw89_tr(i ? "t9.clear" : "t9.add");
	else if (fw89_t9_dictionary_get_word(i - 2, word, sizeof(word)))
		r->label = word;
}

static void dictionary_build(fw89_screen *s) {
	char word[FW89_T9_BYTES];
	unsigned count = 0;
	while (fw89_t9_dictionary_get_word(count, word, sizeof(word)))
		count++;
	fw89_screen_set_title(s, fw89_tr("t9.dictionary"));
	fw89_screen_set_list(s, count + 2, FW89_ROW_SINGLE, dictionary_row, 0);
	back_softkeys(s, true);
}

static bool add_word(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	int ret = fw89_t9_dictionary_add_word(text);
	if (ret)
		*why = fw89_tr(ret == -EINVAL ? "t9.invalid" : "t9.failed");
	return !ret;
}

static void delete_word(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	unsigned i = fw89_list_focused_row(s);
	char word[FW89_T9_BYTES];
	if (i > 1 && !fw89_t9_dictionary_get_word(i - 2, word, sizeof(word)))
		return;
	if (fw89_t9_delete(i == 1 ? NULL : word))
		fw89_error_show(fw89_tr("t9.failed"));
	fw89_screen_rebuild(s);
}

static void dictionary_activate(fw89_screen *s, unsigned i) {
	if (!i) {
		struct fw89_editor_definition def = {
		        .title = fw89_tr("t9.add"), .max_characters = FW89_T9_LENGTH, .done = add_word};
		fw89_editor_push(fw89_screen_app(s), &def, NULL);
		return;
	}
	char word[FW89_T9_BYTES];
	if (i > 1 && !fw89_t9_dictionary_get_word(i - 2, word, sizeof(word)))
		return;
	struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr(i == 1 ? "t9.clear_all" : "t9.delete"),
	        .subject = i == 1 ? NULL : word,
	        .text = i == 1 ? fw89_tr("t9.clear_text") : NULL,
	        .accept_label = fw89_tr("ui.ok"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_word};
	fw89_dialog_show(s, &d);
}

static const struct fw89_screen_definition dictionary = {
        .id = "dictionary", .build = dictionary_build, .row_chosen = dictionary_activate};

static void language_activate(fw89_screen *s, unsigned row) {
	if (row == L_DICTIONARY) {
		fw89_screen_push(fw89_screen_app(s), &dictionary, NULL);
		return;
	}
	if (row >= L_T9 && row <= L_LEARN) {
		int id = FW89_SYSTEM_SETTING_T9 + row - L_T9;
		if (st_set(id, !st_get(id))) {
			fw89_error_show(fw89_tr("t9.failed"));
		}
	}
	if (row == L_ENGLISH || row == L_RUSSIAN) {
		/* Every screen is built again in the new language. */
		st_set(FW89_SYSTEM_SETTING_LANGUAGE, row - L_ENGLISH);
		return;
	}
	if (row == L_LATIN1 || row == L_CP1251)
		st_set(FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING, row == L_CP1251);
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition language_def = {
        .id = "language", .build = language_build, .row_chosen = language_activate};

/* --- Keypad lock ---------------------------------------------------------------------------- */

static const int16_t autolocks[] = {0, 30, 60, 120, 300};
#define N_AUTOLOCKS (sizeof(autolocks) / sizeof(autolocks[0]))
/* Rows: a section, the times; with a slider, a section, what closing it does, a section, its
 * sounds. */
#define K_CLOSING        (1 + N_AUTOLOCKS)
#define K_SLIDER_LOCK    (2 + N_AUTOLOCKS) /* the first enum fw89_slider_lock */
#define K_SLIDER_SECTION (K_SLIDER_LOCK + FW89_SLIDER_LOCK_ALWAYS + 1)
#define K_SLIDER_SOUNDS  (K_SLIDER_SECTION + 1)

static const char *autolock_text(char *buf, size_t len, int32_t s, const char *key) {
	char d[16];
	if (!s) {
		snprintf(buf, len, "%s", fw89_tr(key ? "settings.manual" : "settings.never"));
		return buf;
	}
	return st_subst(buf, len, key ? key : "settings.after", st_duration(d, sizeof(d), s));
}

static void keypad_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_AUTOLOCKS][32];
	const bool narrow = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200;
	const char *const closing[] = {
	        [FW89_SLIDER_LOCK_NEVER] = "settings.closing_nothing",
	        [FW89_SLIDER_LOCK_ON_IDLE_SCREEN] =
	                narrow ? "settings.closing_idle_short" : "settings.closing_idle",
	        [FW89_SLIDER_LOCK_ALWAYS] =
	                narrow ? "settings.closing_always_short" : "settings.closing_always",
	};
	if (i == 0 || i == K_CLOSING || i == K_SLIDER_SECTION) {
		r->kind = FW89_ROW_SECTION;
		r->label = fw89_tr(!i               ? "settings.lock_auto"
		                   : i == K_CLOSING ? "settings.closing_slider"
		                                    : "settings.slider");
	} else if (i >= K_SLIDER_LOCK && i < K_SLIDER_SECTION) {
		radio(r, fw89_tr(closing[i - K_SLIDER_LOCK]),
		        st_get(FW89_SYSTEM_SETTING_SLIDER_LOCK) == (int32_t)(i - K_SLIDER_LOCK));
	} else if (i == K_SLIDER_SOUNDS) {
		toggle(r, "settings.slider_sounds", st_get(FW89_SYSTEM_SETTING_SLIDER_SOUNDS));
	} else {
		radio(r, autolock_text(label[i - 1], sizeof(label[i - 1]), autolocks[i - 1], NULL),
		        st_get(FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS) == autolocks[i - 1]);
	}
}

static void keypad_build(fw89_screen *s) {
	power = s;
	unsigned focus = 1;
	for (unsigned i = 0; i < N_AUTOLOCKS; i++)
		if (autolocks[i] == st_get(FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS))
			focus = 1 + i;
	fw89_screen_set_title(s, fw89_tr("settings.keypad_lock"));
	fw89_screen_set_list(s, fw89_device_has_slider() ? K_SLIDER_SOUNDS + 1 : K_CLOSING, FW89_ROW_MIXED, keypad_row, focus);
	back_softkeys(s, true);
}

static void keypad_activate(fw89_screen *s, unsigned row) {
	if (row >= K_SLIDER_LOCK && row < K_SLIDER_SECTION)
		st_set(FW89_SYSTEM_SETTING_SLIDER_LOCK, (int32_t)(row - K_SLIDER_LOCK));
	else if (row == K_SLIDER_SOUNDS)
		st_set(FW89_SYSTEM_SETTING_SLIDER_SOUNDS, !st_get(FW89_SYSTEM_SETTING_SLIDER_SOUNDS));
	else if (row >= 1 && row <= N_AUTOLOCKS)
		st_set(FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS, autolocks[row - 1]);
	fw89_list_set_focused_row(s, row);
}

static const struct fw89_screen_definition keypad_def = {
        .id = "keypad-lock", .build = keypad_build, .row_chosen = keypad_activate,
        .destroy = power_destroy};

/* --- Storage -------------------------------------------------------------------------------- */

enum {
	M_PHONE,
	M_CARD,
	M_RESCAN,
	M_SHOTS,
	M_CARD_FORMAT,
#ifdef FW89_ERASE_DRIVES
	M_SIZES,
	M_ERASE,
	/* Only while a drive's format was cut (D125). */
	M_FORMAT_CUT,
#endif
	M_COUNT
};

static bool storage_has(unsigned item) {
	if (item == M_CARD_FORMAT)
		return fw89_device_has_card_slot();
#ifdef FW89_ERASE_DRIVES
	if (item == M_FORMAT_CUT)
		return fw89_drive_count_interrupted_formats();
#endif
	return item != M_CARD || fw89_device_has_card_slot();
}

/* The item of a row, or M_COUNT. */
static unsigned storage_item(unsigned row) {
	unsigned item = 0;
	while (item < M_COUNT && (!storage_has(item) || row--))
		item++;
	return item;
}

static unsigned storage_rows(void) {
	unsigned n = 0;
	while (storage_item(n) < M_COUNT)
		n++;
	return n;
}

static void storage_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	i = storage_item(i);
	static char sub[2][40];
#ifdef FW89_ERASE_DRIVES
	if (i == M_SIZES) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_ARROWS_LEFT_RIGHT;
		r->label = fw89_tr("settings.drive_resize");
		return;
	}
	if (i == M_ERASE) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.erase_drives");
		return;
	}
	if (i == M_FORMAT_CUT) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.format_cut");
		return;
	}
#endif
	if (i == M_CARD_FORMAT) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_WARNING;
		r->label = fw89_tr("settings.card_format");
		return;
	}
	if (i == M_RESCAN) {
		r->kind = FW89_ROW_SINGLE;
		r->icon = FW89_ICON_MUSIC_NOTES;
		r->label = fw89_tr("settings.rescan");
		return;
	}
	if (i == M_SHOTS) {
		static char where[256];
		char chosen[256];
		fw89_screenshot_get_chosen_folder(chosen, sizeof(chosen));
		if (chosen[0])
			fw89_folder_display(where, sizeof(where), chosen);
		else
			snprintf(where, sizeof(where), "%s", fw89_tr("settings.default_location"));
		r->kind = FW89_ROW_DOUBLE;
		r->icon = FW89_ICON_FOLDER_SIMPLE;
		r->second_line_scrolls = true;
		r->label = fw89_tr("settings.shots");
		r->second_line = where;
		r->tail = FW89_ROW_TAIL_ARROW;
		return;
	}
	const char *dir = i == M_CARD ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE;
	uint64_t avail, total;
	r->kind = FW89_ROW_DOUBLE;
	r->second_line_large = true;
	r->label = fw89_tr(i == M_CARD ? "settings.card" : "settings.phone_memory");
	const char *missing = i == M_CARD ? fw89_card_missing(false, NULL) : NULL;
	if (missing || !fw89_fs_space(dir, &avail, &total, NULL)) {
		r->second_line = missing ? missing : fw89_tr(i == M_CARD ? "settings.no_card" : "settings.unknown");
		return;
	}
	char size[24];
	r->second_line = st_subst(sub[i], sizeof(sub[i]), "settings.free", st_size(size, sizeof(size), avail));
	if (total)
		r->usage_per_mille = (int16_t)((total - avail) * 1000 / total);
}

static void storage_destroy(fw89_screen *s) {
	(void)s;
	storage = NULL;
}

static void storage_build(fw89_screen *s) {
	storage = s;
	fw89_screen_set_title(s, fw89_tr("settings.storage"));
	fw89_screen_set_list(s, storage_rows(), FW89_ROW_MIXED, storage_row, 0);
	back_softkeys(s, true);
}

static bool shots_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	(void)ctx;
	if (fw89_screenshot_set_folder(path)) {
		fw89_error_show(fw89_tr("settings.shots_failed"));
		return false;
	}
	return true;
}

/* Screenshot location (fw89_screenshot_get_folder): the folder picker, from the folder in use. */
static void shots_pick(fw89_app *app) {
	char at[256];
	fw89_screenshot_get_folder(at, sizeof(at));
	struct fw89_folder_picker def = {.title = fw89_tr("settings.shots"),
	        .start_folder = at,
	        .default_label = fw89_tr("settings.default_location"),
	        .default_subtitle = fw89_tr("settings.shots_default"),
	        .can_create_folder = true,
	        .chosen = shots_chosen};
	fw89_folder_picker_push(app, &def, NULL);
}

#define FORMAT_ASK_MS 300

static int format_timer; /* while the card is formatted */

static void format_failed(int err) {
	fw89_error_show(fw89_tr(err == -ENODEV                     ? "settings.no_card"
	                   : err == -EROFS                    ? "settings.card_format_protected"
	                   : err == -EBUSY || err == -ETXTBSY ? "settings.card_format_busy"
	                                                      : "settings.card_format_failed"));
}

static void format_tick(void *ctx) {
	struct fw89_card_format f;
	(void)ctx;
	fw89_card_format_get(&f);
	if (f.busy) {
		if (storage)
			fw89_progress_update(
			        storage, fw89_tr("settings.card_format_wait"), NULL, f.percent, NULL);
		return;
	}
	fw89_timer_stop(format_timer);
	format_timer = 0;
	if (storage)
		fw89_progress_dialog_close(storage);
	if (f.error == -ENODEV)
		fw89_error_show(fw89_tr("settings.card_format_cut"));
	else if (f.error)
		format_failed(f.error);
	else
		fw89_toast_show(fw89_tr("settings.card_formatted"), FW89_ICON_CHECK_CIRCLE);
}

static void format_show(fw89_screen *s) {
	fw89_progress_dialog_show(s, FW89_ICON_WARNING, fw89_tr("settings.card_formatting"), NULL);
	if (format_timer <= 0)
		format_timer = fw89_timer_start_repeating(fw89_screen_app(s), FORMAT_ASK_MS, format_tick, NULL);
	format_tick(NULL);
}

static void format_answer(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	int err = fw89_card_format();
	if (err)
		format_failed(err);
	else
		format_show(s);
}

static void card_format(fw89_screen *s) {
	struct fw89_card_format f;
	fw89_card_format_get(&f);
	if (f.busy) {
		format_show(s);
		return;
	}
	struct fw89_status st;
	fw89_status_get(&st);
	if (st.card == FW89_CARD_NONE) {
		format_failed(fw89_usb_has_card() ? -EBUSY : -ENODEV);
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("settings.card_format_title"),
	        .text = fw89_tr("settings.card_format_text"),
	        .accept_label = fw89_tr("settings.cut_format"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = format_answer};
	fw89_dialog_show(s, &d);
}

static void storage_activate(fw89_screen *s, unsigned row) {
	row = storage_item(row);
	if (row == M_CARD_FORMAT) {
		card_format(s);
		return;
	}
	if (row == M_SHOTS) {
		shots_pick(fw89_screen_app(s));
		return;
	}
#ifdef FW89_ERASE_DRIVES
	if (row == M_SIZES) {
		fw89_app_start("storage-sizes", NULL);
		return;
	}
	if (row == M_ERASE) {
		fw89_app_start("storage-setup", NULL);
		return;
	}
	if (row == M_FORMAT_CUT) {
		fw89_app_start("storage-format", NULL);
		return;
	}
#endif
	if (row != M_RESCAN)
		return;
	if (fw89_media_rescan() == 0)
		fw89_toast_show(fw89_tr("settings.rescanning"), FW89_ICON_MUSIC_NOTES);
	else
		fw89_error_show(fw89_tr("settings.rescan_failed"));
}

static const struct fw89_screen_definition storage_def = {
        .id = "storage", .build = storage_build, .row_chosen = storage_activate,
        .destroy = storage_destroy};

/* --- Processor ----------------------------------------------------------------------------- */

static const char *mhz_text(char *buf, size_t len, const char *key, int32_t mhz) {
	char n[12];
	snprintf(n, sizeof(n), "%ld", (long)mhz);
	return st_subst(buf, len, key, n);
}

#define CPU_HELD_ROW 3 /* under 104 MHz */

/* The speed of row i, or N_CPU_CAPS for the other rows. */
static unsigned cpu_row(unsigned i) {
	bool held = fw89_system_speed_held();
	if (i == 0 || (held && i == CPU_HELD_ROW))
		return N_CPU_CAPS;
	return i - 1 - (held && i > CPU_HELD_ROW);
}

static void processor_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char label[N_CPU_CAPS][40];
	unsigned at = cpu_row(i);
	if (at >= N_CPU_CAPS) {
		r->kind = i ? FW89_ROW_NOTE : FW89_ROW_SECTION;
		r->label = fw89_tr(i ? "settings.cpu_held" : "settings.cpu_max");
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	/* 52 MHz only where the work allows: the SIM, calls and data lift it to 104 (D70). The narrow
	   screen has no room for "(best effort)" on the label: its second line says it. */
	const bool best = cpu_caps[at] == 52;
	const bool narrow = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200;
	const char *key = best && !narrow ? "settings.mhz_best" : "settings.mhz";
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_fastest", "settings.cpu_saving",
	        "settings.cpu_saving", "settings.cpu_slowest"};
#elif defined(FW89_SGOLD_FULL)
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_top", "settings.cpu_default",
	        "settings.cpu_saving", "settings.cpu_slowest"};
#else
	static const char *const subs[N_CPU_CAPS] = {"settings.cpu_fastest", "settings.cpu_saving",
	        "settings.cpu_slowest"};
#endif
	r->second_line = fw89_tr(best && narrow ? "settings.cpu_best_slowest" : subs[at]);
	radio(r, mhz_text(label[at], sizeof(label[at]), key, cpu_caps[at]),
	        st_get(FW89_SYSTEM_SETTING_CPU_MAX_MHZ) == cpu_caps[at]);
}

static void processor_build(fw89_screen *s) {
	unsigned focus = 1, n = 1 + N_CPU_CAPS + fw89_system_speed_held();
	for (unsigned i = 0; i < n; i++)
		if (cpu_row(i) < N_CPU_CAPS && cpu_caps[cpu_row(i)] == st_get(FW89_SYSTEM_SETTING_CPU_MAX_MHZ))
			focus = i;
	fw89_screen_set_title(s, fw89_tr("settings.processor"));
	fw89_screen_set_list(s, n, FW89_ROW_MIXED, processor_row, focus);
	back_softkeys(s, true);
}

static void processor_apply(fw89_screen *s, unsigned row) {
	unsigned at = cpu_row(row);
	bool held = fw89_system_speed_held();
	if (at >= N_CPU_CAPS)
		return;
	int ret = st_set(FW89_SYSTEM_SETTING_CPU_MAX_MHZ, cpu_caps[at]);
	if (ret < 0)
		fw89_error_show(fw89_tr(ret == -ENOSPC ? "files.err_phone_full" : "settings.cpu_failed"));
	if (ret < 0 || held)
		fw89_screen_rebuild(s);
	else
		fw89_list_set_focused_row(s, row);
}

static void processor_activate(fw89_screen *s, unsigned row) {
	processor_apply(s, row);
}

static const struct fw89_screen_definition processor_def = {
        .id = "processor", .build = processor_build, .row_chosen = processor_activate};

/* --- The list ------------------------------------------------------------------------------- */

#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define CABLE_IMAGE 1
#else
#define CABLE_IMAGE 0
#endif

static const struct fw89_screen_definition keyboard_def;

enum {
	R_BLUETOOTH,
	R_APPEARANCE,
	R_DISPLAY,
	R_SOUND,
	R_APPS,
	R_STORAGE,
	R_KEYBOARD,
	R_PROCESSOR,
	R_DATETIME,
	R_BATTERY,
	R_LANGUAGE,
#ifndef FW89_NO_PHONE
	R_PHONE,
#endif
	R_RESET,
	R_COUNT
};

static const struct {
	uint16_t icon;
	const char *label;
	const struct fw89_screen_definition *def;
} rows[R_COUNT] = {
        [R_BLUETOOTH] = {FW89_ICON_BLUETOOTH, "settings.bluetooth", NULL},
        [R_APPEARANCE] = {FW89_ICON_IMAGES, "settings.appearance", &appearance_def},
        [R_DISPLAY] = {FW89_ICON_SUN, "settings.display", &display_def},
        [R_SOUND] = {FW89_ICON_SPEAKER_HIGH, "settings.sound", &sound_def},
        [R_APPS] = {FW89_ICON_SQUARES_FOUR, "settings.apps", NULL},
        [R_STORAGE] = {FW89_ICON_FOLDER_SIMPLE, "settings.storage", &storage_def},
        [R_KEYBOARD] = {FW89_ICON_KEYBOARD, "settings.keyboard", &keyboard_def},
        [R_PROCESSOR] = {FW89_ICON_LIGHTNING, "settings.processor", &processor_def},
        [R_DATETIME] = {FW89_ICON_CLOCK, "settings.date_time", NULL},
        [R_BATTERY] = {FW89_ICON_BATTERY_FULL, "settings.battery", NULL},
        [R_LANGUAGE] = {FW89_ICON_GLOBE, "settings.language", &language_def},
#ifndef FW89_NO_PHONE
        [R_PHONE] = {FW89_ICON_SIM_CARD, "phone.name", NULL},
#endif
        [R_RESET] = {FW89_ICON_WARNING, "settings.reset", NULL},
};

/* The cable image has fixed backlight and lock settings. */
#if CABLE_IMAGE
static const uint8_t s66_rows[] = {
        R_APPEARANCE, R_STORAGE, R_KEYBOARD, R_PROCESSOR, R_DATETIME, R_BATTERY, R_LANGUAGE};
#define ROOT_COUNT (sizeof(s66_rows) / sizeof(s66_rows[0]))
static unsigned root_item(unsigned row) {
	return s66_rows[row];
}
#else
static unsigned root_first(void) {
	return fw89_bluetooth_is_supported() ? R_BLUETOOTH : R_APPEARANCE;
}
#define ROOT_COUNT (R_COUNT - root_first())
static unsigned root_item(unsigned row) {
	return row + root_first();
}
#endif

/* "Music · Files" */
static const char *softkeys_text(void) {
	static char text[2 * FW89_TARGET_NAME_MAX + 4];
	char left[FW89_TARGET_NAME_MAX], right[FW89_TARGET_NAME_MAX];
	fw89_place_label(FW89_PLACE_SOFT_LEFT, left, sizeof(left));
	fw89_place_label(FW89_PLACE_SOFT_RIGHT, right, sizeof(right));
	snprintf(text, sizeof(text), "%s · %s", left[0] ? left : fw89_tr("mainmenu.empty"),
	        right[0] ? right : fw89_tr("mainmenu.empty"));
	return text;
}

enum { K_LOCK, K_SPEED, K_IDLE, K_MENU, K_KEYS, K_KEYCAPS };

static const uint8_t keyboard_rows[] = {
#if !CABLE_IMAGE
        K_LOCK,
#endif
#ifndef FW89_NO_PHONE
        K_SPEED,
#endif
        K_IDLE, K_MENU, K_KEYS,
        K_KEYCAPS}; /* the last: only on a phone with a letter keyboard */

static void keyboard_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char lock[48];
	switch (keyboard_rows[i]) {
		case K_LOCK:
			r->icon = FW89_ICON_LOCK_SIMPLE;
			r->label = fw89_tr("settings.keypad_lock");
			autolock_text(lock, sizeof(lock), st_get(FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS), "settings.auto_after");
			r->second_line = lock;
			break;
		case K_SPEED:
			r->kind = FW89_ROW_SINGLE;
			r->icon = FW89_ICON_DEVICE_MOBILE;
			if (fw89_icon_pack_selected(FW89_ICONS_APPS)[0])
				r->app_id = "speeddial"; /* the pack's picture */
			r->label = fw89_tr("speeddial.name");
			break;
		case K_IDLE:
			r->icon = FW89_ICON_CLOCK;
			r->label = fw89_tr("ui.idle_screen");
			r->second_line = softkeys_text();
			r->second_line_scrolls = true;
			break;
		case K_MENU:
			r->kind = FW89_ROW_SINGLE;
			r->icon = FW89_ICON_LIST;
			r->label = fw89_tr("mainmenu.name");
			break;
		case K_KEYCAPS:
			r->icon = FW89_ICON_KEYBOARD;
			r->label = fw89_tr("settings.keycaps");
			r->second_line = fw89_tr(st_get(FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS) ? "settings.keycaps_russian"
			                                                                     : "settings.keycaps_latin");
			break;
		default:
			r->icon = FW89_ICON_KEY_PRESS;
			r->label = fw89_tr("keys.name");
			r->second_line = fw89_tr("keys.sub");
	}
}

static void keyboard_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("settings.keyboard"));
	int32_t russian;
	bool letters = fw89_system_setting_get(FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS, &russian) == 0;
	fw89_screen_set_list(s, sizeof(keyboard_rows) - !letters, FW89_ROW_DOUBLE, keyboard_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	back_softkeys(s, true);
}

static void keyboard_activate(fw89_screen *s, unsigned row) {
	static const struct fw89_target targets[] = {
	        [K_SPEED] = {.id = FW89_TARGET_PAGE "keyboard/speed"},
	        [K_IDLE] = {.id = FW89_TARGET_PAGE "keyboard/idle"},
	        [K_MENU] = {.id = FW89_TARGET_PAGE "keyboard/menu"},
	};
	unsigned key = keyboard_rows[row];
	if (key == K_LOCK)
		fw89_screen_push(fw89_screen_app(s), &keypad_def, NULL);
	else if (key == K_KEYS)
		keys_push(fw89_screen_app(s));
	else if (key == K_KEYCAPS) {
		st_set(FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS, !st_get(FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS));
		fw89_list_set_focused_row(s, row);
	} else
		fw89_target_open(&targets[key]);
}

static const struct fw89_screen_definition keyboard_def = {
        .id = "keyboard", .build = keyboard_build, .row_chosen = keyboard_activate};

/* The list measures, draws and refocuses the same row. Count packages once
   when entering Settings, including on return from the package manager. */
static int packages = -1; /* not counted yet */

/* "3,80 V · 52 %" */
static const char *battery_text(char *buf, size_t len) {
	struct fw89_status st;
	fw89_status_get(&st);
	if (st.battery_mv)
		snprintf(buf, len, "%u%s%02u %s · %u %%", st.battery_mv / 1000, fw89_tr("settings.decimal"),
		        st.battery_mv % 1000 / 10, fw89_tr("settings.volts"), st.battery);
	else if (st.battery == FW89_BATTERY_UNKNOWN)
		snprintf(buf, len, "%s", fw89_tr("settings.unknown"));
	else
		snprintf(buf, len, "%u %%", st.battery);
	return buf;
}

/* The second line of the few rows that have one, or NULL. */
static const char *list_sub(unsigned i) {
	static char sub[R_COUNT][48];
	char *b = sub[i];
	size_t n = sizeof(sub[i]);
	switch (i) {
		case R_DATETIME:
			datetime_now_text(b, n);
			return b;
		case R_PROCESSOR:
			return mhz_text(b, n, "settings.mhz", st_get(FW89_SYSTEM_SETTING_CPU_MAX_MHZ));
		case R_BATTERY:
			return battery_text(b, n);
		case R_BLUETOOTH:
			bt_summary(b, n);
			return b;
		case R_APPS: {
			if (packages < 0 && fw89_store_running())
				return NULL;
			if (fw89_store_available())
				snprintf(b, n, "%d %s", packages > 0 ? packages : 0, fw89_tr("settings.apps_installed"));
			else if (packages > 0)
				snprintf(b, n, "%d %s", packages, fw89_tr("apps.in_memory"));
			else
				snprintf(b, n, "%s", fw89_tr("settings.apps_none"));
			return b;
		}
		default:
			return NULL;
	}
}

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	i = root_item(i);
	r->icon = rows[i].icon;
	r->label = fw89_tr(rows[i].label);
	r->second_line = list_sub(i);
	r->kind = r->second_line ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
}

static void list_build(fw89_screen *s) {
#if !CABLE_IMAGE
	if (!fw89_store_running()) /* a job refuses the question: the last count stays */
		packages = fw89_store_packages(NULL);
#endif
	fw89_screen_set_title(s, fw89_tr("settings.name"));
	fw89_screen_set_list(s, ROOT_COUNT, FW89_ROW_MIXED, list_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	back_softkeys(s, true);
}

static void load_all(void);

static void reset_done(fw89_screen *s, bool left) {
	if (!left)
		return;
	/* The wallpaper is a setting too; the picture it came from stays. */
	int ret = fw89_system_setting_reset_all();
	if (fw89_wallpaper_set(NULL) < 0 && !ret)
		ret = -1;
	load_all();
	if (ret)
		fw89_error_show(fw89_tr("settings.reset_failed"));
	else
		fw89_toast_show(fw89_tr("settings.reset_done"), FW89_ICON_CHECK_CIRCLE);
	fw89_screen_rebuild(s);
}

static void list_activate(fw89_screen *s, unsigned row) {
	row = root_item(row);
	fw89_app *app = fw89_screen_app(s);
	if (rows[row].def) {
		fw89_screen_push(app, rows[row].def, NULL);
	} else if (row == R_DATETIME) {
		datetime_push(app);
	} else if (row == R_APPS) {
		fw89_app_start("apps", "manage");
#ifndef FW89_NO_PHONE
	} else if (row == R_PHONE) {
		phone_push(app);
#endif
	} else if (row == R_BATTERY) {
		battery_push(app);
	} else if (row == R_BLUETOOTH) {
		bt_push(app);
	} else if (row == R_RESET) {
		struct fw89_dialog d = {
		        .icon = FW89_ICON_WARNING,
		        .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("settings.reset_title"),
		        .text = fw89_tr("settings.reset_text"),
		        .accept_label = fw89_tr("settings.reset_ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = reset_done,
		};
		fw89_dialog_show(s, &d);
	}
}

static const struct fw89_screen_definition list_def = {
        .id = "settings", .build = list_build, .row_chosen = list_activate};

/* --- The app -------------------------------------------------------------------------------- */

static void load_all(void) {
	for (int id = 1; id < SYS_COUNT; id++)
		load(id);
}

/* Back in front: the volume keys or another app may have changed something. */
static void settings_resume(fw89_app *app) {
	load_all();
	bt_resume(app);
}

static int settings_create(fw89_app *app) {
	format_timer = 0;
	load_all();
	fw89_event_subscribe(app,
	        FW89_EVENT_SYSTEM_SETTING | FW89_EVENT_CARD | FW89_EVENT_NETWORK,
	        on_event, NULL);
#ifndef FW89_NO_PHONE
	fw89_system_event_subscribe(app, FW89_SYSTEM_EVENT_SIM_CODE, phone_sim_event, NULL);
	phone_start(app);
#endif
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void push_sound(fw89_app *app) {
	fw89_screen_push(app, &sound_def, NULL);
}
static void push_normal(fw89_app *app) {
	profile_edit_push(app, FW89_SOUND_PROFILE_NORMAL);
}
static void push_meeting(fw89_app *app) {
	profile_edit_push(app, FW89_SOUND_PROFILE_MEETING);
}
static void push_outdoors(fw89_app *app) {
	profile_edit_push(app, FW89_SOUND_PROFILE_OUTDOORS);
}
static void push_silent(fw89_app *app) {
	profile_edit_push(app, FW89_SOUND_PROFILE_SILENT);
}
static void push_call_tone(fw89_app *app) {
	fw89_ringtone_picker_push(app, 0);
}
static void push_message_tone(fw89_app *app) {
	fw89_ringtone_picker_push(app, 1);
}
static void push_equalizer(fw89_app *app) {
	fw89_screen_push(app, &eq_def, NULL);
}
static void push_display(fw89_app *app) {
	fw89_screen_push(app, &display_def, NULL);
}
static void push_backlight(fw89_app *app) {
	fw89_screen_push(app, &backlight_def, NULL);
}
static void push_appearance(fw89_app *app) {
	fw89_screen_push(app, &appearance_def, NULL);
}
static void push_wallpaper(fw89_app *app) {
	fw89_screen *s = fw89_screen_push(app, &appearance_def, NULL);
	if (s)
		fw89_list_set_focused_row(s, A_WALLPAPER);
}
static void push_launcher(fw89_app *app) {
	fw89_screen_push(app, &launcher_def, NULL);
}
static void push_status_bar(fw89_app *app) {
	fw89_screen_push(app, &status_bar_def, NULL);
}
static void push_switcher(fw89_app *app) {
	fw89_screen_push(app, &switcher_def, NULL);
}
static void push_app_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_APPS);
}
static void push_system_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_SYSTEM);
}
static void push_status_icons(fw89_app *app) {
	icon_packs_group_push(app, FW89_ICONS_STATUS);
}
static void push_date(fw89_app *app) {
	datetime_edit_push(app, true);
}
static void push_time(fw89_app *app) {
	datetime_edit_push(app, false);
}
static void push_language(fw89_app *app) {
	fw89_screen_push(app, &language_def, NULL);
}
static void push_dictionary(fw89_app *app) {
	fw89_screen_push(app, &dictionary, NULL);
}
static void push_keyboard(fw89_app *app) {
	fw89_screen_push(app, &keyboard_def, NULL);
}
static void push_keypad(fw89_app *app) {
	fw89_screen_push(app, &keypad_def, NULL);
}
static void push_storage(fw89_app *app) {
	fw89_screen_push(app, &storage_def, NULL);
}
static void push_processor(fw89_app *app) {
	fw89_screen_push(app, &processor_def, NULL);
}

/* The pages of fw89_settings_page_at() that are Settings' own. */
static const struct {
	const char *id;
	void (*push)(fw89_app *app);
} pages[] = {
        {"sound", push_sound},
        {"sound/profile", profiles_push},
        {"sound/profile/normal", push_normal},
        {"sound/profile/meeting", push_meeting},
        {"sound/profile/outdoors", push_outdoors},
        {"sound/profile/silent", push_silent},
        {"sound/call", push_call_tone},
        {"sound/message", push_message_tone},
        {"sound/equalizer", push_equalizer},
        {"display", push_display},
        {"display/backlight", push_backlight},
        {"appearance", push_appearance},
        {"appearance/status-bar", push_status_bar},
        {"appearance/switcher", push_switcher},
        {"appearance/widgets", push_widgets},
        {"appearance/theme", themes_push},
        {"appearance/icons", icon_packs_push},
        {"appearance/fonts", fonts_push},
        {"appearance/wallpaper", push_wallpaper},
        {"appearance/launcher", push_launcher},
        {"appearance/icons/apps", push_app_icons},
        {"appearance/icons/system", push_system_icons},
        {"appearance/icons/status", push_status_icons},
        {"time", datetime_push},
        {"time/date", push_date},
        {"time/time", push_time},
        {"time/zone", datetime_zone_push},
        {"language", push_language},
        {"language/dictionary", push_dictionary},
        {"keyboard", push_keyboard},
        {"keyboard/lock", push_keypad},
        {"keyboard/keys", keys_push},
        {"storage", push_storage},
        {"storage/screenshots", shots_pick},
        {"processor", push_processor},
        {"battery", battery_push},
        {"battery/statistics", battery_statistics_push},
#ifndef FW89_NO_PHONE
        {"phone", phone_push},
        {"phone/network", network_push},
        {"phone/access", access_push},
        {"phone/codes", phone_codes_push},
        {"phone/fixed", phone_fixed_push},
#endif
        {"bluetooth", bt_push},
        {"bluetooth/phone", bt_phone_push},
        /* Direct page: requests from older clients. */
        {"display/appearance", push_appearance},
        {"display/status-bar", push_status_bar},
        {"switcher", push_switcher},
        {"display/widgets", push_widgets},
        {"display/appearance/theme", themes_push},
        {"display/appearance/icons", icon_packs_push},
        {"display/appearance/fonts", fonts_push},
        {"display/appearance/icons/apps", push_app_icons},
        {"display/appearance/icons/system", push_system_icons},
        {"display/appearance/icons/status", push_status_icons},
        {"lock", push_keypad},
        {"keys", keys_push},
};

static void open_page(fw89_app *app, const char *id) {
	for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		if (!strcmp(pages[i].id, id))
			pages[i].push(app);
}

/* "page:ID" opens a page (fw89_settings_page_at), "theme:PATH" installs a colour scheme's file, "icons:PATH" an icon pack's, "bt..." is
   Bluetooth's. */
static void settings_open(fw89_app *app, const char *arg) {
	if (!strncmp(arg, "page:", 5))
		open_page(app, arg + 5);
	else if (!strncmp(arg, "theme:", 6))
		themes_import(app, arg + 6);
	else if (!strncmp(arg, "font:", 5))
		fonts_import(app, arg + 5);
	else if (!strncmp(arg, "icons:", 6))
		icon_packs_import(app, arg + 6);
	else
		bt_open(app, arg);
}

/* fw89 settings open ARG: as an app opens it. */
static int settings_command(fw89_app *app, int argc, char *argv[]) {
	if (argc != 2 || strcmp(argv[0], "open"))
		return -EINVAL;
	settings_open(app, argv[1]);
	return 0;
}

const struct fw89_app_definition fw89_app_settings = {
        .id = "settings",
        .name = "settings.name",
        .status_line = "settings.status",
        .icon = FW89_ICON_GEAR_SIX,
        .create = settings_create,
        .resume = settings_resume,
        .pause = bt_pause,
        .open = settings_open,
        .console_command = settings_command,
};
