/* SPDX-License-Identifier: MIT */
/*
 * The SDK calls that need the UI thread or its state (sdk/README.md): theme sizes and colours,
 * screen styles, timers (LVGL timers, so they run between keys and screen updates), the clock,
 * events to apps, the status and the phone's settings. The calls that don't touch the UI are in
 * sdk/src.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <audiod/audiod.h>
#include <bus/bus.h>
#include <mediad/index.h>
#include <mediad/msg.h>
#include <powerd/powerd.h>
#include <settings/settings.h>
#include <storaged/storaged.h>
#include <telephony/telephony.h>

#include <fw89/bus.h>
#include <fw89/canvas.h>
#include <fw89/media.h>
#include <fw89/settings.h>
#include <fw89/timer.h>

#include "sdk_port.h"
#include "ui/core.h"

uint8_t ui_card_state = FW89_CARD_NONE;
static uint32_t card_generation;
struct ui_power ui_power;

/* --- Theme ---------------------------------------------------------------------------------- */

int fw89_ui_size(int size) {
	static const int16_t px[FW89_SIZE_COUNT] = {
	        [FW89_SIZE_SCREEN_W] = UI_SCREEN_W,
	        [FW89_SIZE_SCREEN_H] = UI_SCREEN_H,
	        [FW89_SIZE_STATUS_BAR] = UI_BAR_STATUS,
	        [FW89_SIZE_HEADER] = UI_BAR_HEADER,
	        [FW89_SIZE_SOFTKEY_BAR] = UI_BAR_SOFTKEY,
	        [FW89_SIZE_PAD] = UI_PAD,
	        [FW89_SIZE_COVER_THUMB] = UI_COVER_THUMB,
	        [FW89_SIZE_COVER_WIDGET] = UI_COVER_WIDGET,
	        [FW89_SIZE_COVER_PLAYER] = UI_COVER_PLAYER,
	        [FW89_SIZE_ICON_HERO] = UI_ICON_HERO,
	};
	return size >= 0 && size < FW89_SIZE_COUNT ? px[size] : 0;
}

uint16_t fw89_rgb565(int color) {
	return lv_color_to_u16(ui_color(ui_sdk_color(color)));
}

void fw89_screen_style(fw89_screen *s, unsigned flags) {
	s->wall = flags & FW89_SCREEN_WALLPAPER;
	s->noclock = flags & FW89_SCREEN_NO_CLOCK;
}

void fw89_hud(unsigned level, unsigned max) {
	ui_hud_show(level, max);
}

const char *fw89_lang(void) {
	return ui_lang_codes[ui_lang_get()];
}

/* --- Timers --------------------------------------------------------------------------------- */

struct fw89_timer {
	lv_timer_t *lt;
	fw89_app *app;
	void (*fn)(void *ctx);
	void *ctx;
	bool repeat;
	struct fw89_timer *next;
};

static struct fw89_timer *timers;

static void timer_cb(lv_timer_t *lt) {
	struct fw89_timer *t = lv_timer_get_user_data(lt);
	void (*fn)(void *) = t->fn;
	void *ctx = t->ctx;
	if (!t->repeat)
		fw89_timer_stop(t);
	fn(ctx);
}

fw89_timer *fw89_timer_start(
        fw89_app *app, unsigned ms, bool repeat, void (*fn)(void *ctx), void *ctx) {
	struct fw89_timer *t = calloc(1, sizeof(*t));
	if (!t)
		return NULL;
	t->lt = lv_timer_create(timer_cb, ms ? ms : 1, t);
	if (!t->lt) {
		free(t);
		return NULL;
	}
	t->app = app;
	t->fn = fn;
	t->ctx = ctx;
	t->repeat = repeat;
	t->next = timers;
	timers = t;
	return t;
}

void fw89_timer_stop(fw89_timer *t) {
	if (!t)
		return;
	for (struct fw89_timer **p = &timers; *p; p = &(*p)->next) {
		if (*p == t) {
			*p = t->next;
			lv_timer_delete(t->lt);
			free(t);
			return;
		}
	}
}

uint32_t fw89_ms(void) {
	return ui_ms();
}

void fw89_now(struct fw89_datetime *t) {
	int mon;
	ui_now(&t->hour, &t->min, &t->wday, &t->mday, &mon, &t->year);
	t->mon = mon + 1;
}

void fw89_format_clock(char *buf, size_t len) {
	ui_clock_text(buf, len);
}

void fw89_format_date(char *buf, size_t len) {
	struct fw89_datetime t;
	fw89_now(&t);
	ui_date_short(buf, len, t.wday, t.mday, t.mon - 1);
}

/* --- Events and status ---------------------------------------------------------------------- */

#define SUB_MAX 32

static struct sub {
	int id;
	fw89_app *app;
	unsigned mask;
	fw89_event_fn fn;
	void *ctx;
} subs[SUB_MAX];
static int next_sub = 1;
static struct fw89_status last;

int fw89_subscribe(fw89_app *app, unsigned mask, fw89_event_fn fn, void *ctx) {
	for (unsigned i = 0; i < SUB_MAX; i++) {
		if (!subs[i].fn) {
			subs[i] = (struct sub){next_sub++, app, mask, fn, ctx};
			return subs[i].id;
		}
	}
	return -ENOMEM;
}

void fw89_unsubscribe(int id) {
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (subs[i].fn && subs[i].id == id)
			memset(&subs[i], 0, sizeof(subs[i]));
}

static void deliver(const struct fw89_event *ev) {
	for (unsigned i = 0; i < SUB_MAX; i++) {
		struct sub s = subs[i];
		if (s.fn && (s.mask & FW89_EV_MASK(ev->type)))
			s.fn(ev, s.ctx);
	}
}

void ui_sdk_app_closed(fw89_app *app) {
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (subs[i].fn && subs[i].app == app)
			memset(&subs[i], 0, sizeof(subs[i]));
	struct fw89_timer *t = timers;
	while (t) {
		struct fw89_timer *next = t->next;
		if (t->app == app)
			fw89_timer_stop(t);
		t = next;
	}
}

void fw89_status_get(struct fw89_status *out) {
	memset(out, 0, sizeof(*out));
	out->battery = ui_status.battery;
	out->charging = ui_status.charging;
	out->card = ui_card_state;
	out->locked = ui_status.locked;
	out->playing = ui_status.playing == 1;
	out->queued = ui_status.playing >= 0;
	out->registration = ui_status.registration;
	out->signal = ui_status.signal;
	memcpy(out->operator, ui_status.operator, sizeof(out->operator));
}

void ui_sdk_status_events(void) {
	/* "ui-status card=" fakes the card like storaged would. */
	if (ui_status.card != (ui_card_state == FW89_CARD_MOUNTED)) {
		ui_card_state = ui_status.card ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
		if (ui_status.card)
			card_generation++;
	}
	struct fw89_status now;
	struct fw89_event ev;
	fw89_status_get(&now);
	if (now.battery != last.battery || now.charging != last.charging) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EV_BATTERY;
		ev.u.battery.percent = now.battery;
		ev.u.battery.charging = now.charging;
		deliver(&ev);
	}
	if (now.card != last.card) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EV_CARD;
		ev.u.card.state = now.card;
		ev.u.card.generation = card_generation;
		deliver(&ev);
	}
	if (now.playing != last.playing || now.queued != last.queued) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EV_PLAYBACK;
		fw89_audio_state(&ev.u.playback);
		ev.u.playback.state = now.playing  ? FW89_PLAY_PLAYING
		                      : now.queued ? FW89_PLAY_PAUSED
		                                   : FW89_PLAY_STOPPED;
		deliver(&ev);
	}
	if (now.registration != last.registration || now.signal != last.signal ||
	    strcmp(now.operator, last.operator) != 0) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EV_TELEPHONY;
		ev.u.telephony.registration = now.registration;
		ev.u.telephony.signal = now.signal;
		memcpy(ev.u.telephony.operator, now.operator, sizeof(ev.u.telephony.operator));
		deliver(&ev);
	}
	last = now;
}

static bool card_in(const struct bus_msg *m) {
	if (m->h.kind != BUS_K_EVENT && m->h.kind != BUS_K_REPLY)
		return false;
	if (m->h.type != STORAGED_EVT_MOUNTED && m->h.type != STORAGED_EVT_REMOVED &&
	        m->h.type != STORAGED_EVT_FAILED && m->h.type != STORAGED_REQ_STATUS)
		return false;
	struct storaged_card c;
	memcpy(&c, m->data, sizeof(c));
	ui_card_state = c.state == STORAGED_MOUNTED  ? FW89_CARD_MOUNTED
	                : c.state == STORAGED_FAILED ? FW89_CARD_FAILED
	                                             : FW89_CARD_NONE;
	card_generation = c.generation;
	ui_status.card = ui_card_state == FW89_CARD_MOUNTED;
	return true;
}

/* --- powerd (powerd/powerd.h) --------------------------------------------------------------- */

#define POWERD_TIMEOUT_MS 1000

/* notify: after start, with the screens built. */
static void battery_in(const struct powerd_battery *b, bool notify) {
	ui_power.mv = b->mv;
	if (ui_power.batt_override)
		return;
	bool was = ui_status.charging;
	ui_status.battery = b->percent;
	ui_status.charging = b->charging;
	if (!notify)
		return;
	if (ui_test.trace)
		printf("ui: battery %u%s\n", ui_status.battery, ui_status.charging ? " charging" : "");
	if (ui_status.charging != was)
		ui_charger_changed();
	ui_status_changed();
	ui_sdk_status_events();
}

static void powerd_send(uint16_t type, int32_t id, int32_t value) {
	struct powerd_req req = {.id = id, .value = value};
	if (sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_POWERD, type, &req, sizeof(req));
}

static int powerd_call(uint16_t type, struct powerd_req *req) {
	struct bus_msg reply;
	if (!sdk_port_bus())
		return -ENOSYS;
	int ret = bus_call(
	        sdk_port_bus(), BUS_EP_POWERD, type, req, sizeof(*req), &reply, POWERD_TIMEOUT_MS);
	if (ret < 0)
		return ret == -ENOENT ? -ENOSYS : ret;
	if (reply.h.status < 0)
		return reply.h.status;
	if (ret >= (int)sizeof(*req))
		memcpy(req, reply.data, sizeof(*req));
	return 0;
}

static bool powerd_in(const struct bus_msg *m) {
	if (m->h.kind != BUS_K_EVENT)
		return false;
	switch (m->h.type) {
		case POWERD_EVT_BATTERY: {
			struct powerd_battery b;
			memcpy(&b, m->data, sizeof(b));
			battery_in(&b, true);
			return true;
		}
		case POWERD_EVT_SCREEN:
			ui_power.dark = m->data[0] == POWERD_SCREEN_OFF;
			return true;
		case POWERD_EVT_AUTOLOCK:
			ui_autolock();
			return true;
		case POWERD_EVT_ALERT: {
			struct powerd_alert a;
			memcpy(&a, m->data, sizeof(a));
			ui_power_alert(a.alert, a.alert == POWERD_ALERT_EMPTY ? a.seconds : a.percent);
			return true;
		}
		case POWERD_EVT_MODE:
			if (m->data[0] == POWERD_MODE_NORMAL && ui_power.charge_mode)
				ui_power_switched_on();
			return true;
		case POWERD_EVT_SHUTDOWN:
			ui_power_shutdown_shown();
			return true;
		default:
			return false;
	}
}

/* A key reached the UI: tell powerd, and say whether the UI acts on it. With the backlight off
   the first press of a key only lights the screen, except media keys and END (D27 roles). */
bool ui_power_key(const struct fw89_key *k) {
	if (ui_power.swallow) {
		if (k->code == ui_power.swallow_code) {
			if (k->type == FW89_KEY_RELEASE)
				ui_power.swallow = false;
			return false;
		}
	}
	if (k->type != FW89_KEY_PRESS)
		return true;
	bool through = k->role == FW89_ROLE_VOLUME_UP || k->role == FW89_ROLE_VOLUME_DOWN ||
	               k->role == FW89_ROLE_PLAY_PAUSE || k->role == FW89_ROLE_END;
	bool dark = ui_power.dark;
	ui_power.dark = false;
	powerd_send(POWERD_REQ_ACTIVITY, 0, 0);
	if (!dark || through)
		return true;
	ui_power.swallow = true;
	ui_power.swallow_code = k->code;
	if (ui_test.trace)
		printf("ui: key woke the screen\n");
	return false;
}

void ui_power_inhibit(bool on) {
	if (on == ui_power.inhibit)
		return;
	ui_power.inhibit = on;
	powerd_send(POWERD_REQ_INHIBIT, 0, on);
}

void ui_power_switch_on(void) {
	powerd_send(POWERD_REQ_SWITCH_ON, 0, 0);
}

bool ui_power_off(void) {
	if (!sdk_port_bus())
		return false;
	return bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_POWEROFF, NULL, 0) >= 0;
}

bool ui_power_lit(void) {
	struct powerd_req req = {0};
	ui_power.dark = false;
	if (!sdk_port_bus())
		return false;
	return bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_ACTIVITY, &req, sizeof(req)) >= 0;
}

/* --- Playback (audiod) and the queue (mediad) ----------------------------------------------- */

static struct fw89_playback play_now;
static struct fw89_now media_now = {.song = FW89_MEDIA_NONE, .pos = FW89_MEDIA_NONE};

const struct fw89_playback *ui_play_now(void) {
	return &play_now;
}

const struct fw89_now *ui_media_now(void) {
	return &media_now;
}

/* The status bar's play icon: playing, paused (something queued), or nothing. */
static bool update_playing(void) {
	bool queued = media_now.song != FW89_MEDIA_NONE || play_now.state != FW89_PLAY_STOPPED;
	int8_t playing = play_now.state == FW89_PLAY_PLAYING ? 1 : queued ? 0 : -1;
	if (playing == ui_status.playing)
		return false;
	ui_status.playing = playing;
	return true;
}

static void now_from(const struct mediad_msg *mm) {
	media_now.song = mm->u.now.track;
	media_now.pos = mm->u.now.pos;
	media_now.len = mm->u.now.len;
	media_now.position_ms = mm->u.now.position_ms;
	media_now.generation = mm->u.now.generation;
	media_now.state = mm->u.now.state;
	media_now.shuffle = mm->u.now.shuffle;
	media_now.repeat = mm->u.now.repeat;
}

static bool playback_in(const struct bus_msg *m) {
	const struct audiod_msg *a = (const struct audiod_msg *)m->data;
	struct fw89_event ev;
	if (m->h.kind != BUS_K_EVENT)
		return false;
	memset(&ev, 0, sizeof(ev));
	ev.type = FW89_EV_PLAYBACK;
	switch (m->h.type) {
		case AUDIOD_EVT_STATE: {
			uint8_t was = play_now.state;
			sdk_audio_from_status(&a->u.state, &play_now);
			sdk_audio_volume_heard(play_now.volume);
			ev.u.playback = play_now;
			if (update_playing() || was != play_now.state)
				ui_status_changed();
			break;
		}
		case AUDIOD_EVT_ERROR:
			ev.u.playback = play_now;
			ev.u.playback.error = a->u.error.error;
			if (a->u.error.where != AUDIOD_AT_OUTPUT)
				ui_toast_show(ui_tr("ui.cant_play"), FW89_ICON_WARNING);
			break;
		default:
			return true;
	}
	deliver(&ev);
	ui_home_playback();
	return true;
}

static bool media_in(const struct bus_msg *m) {
	struct mediad_msg mm;
	struct fw89_event ev;
	if (m->h.kind != BUS_K_EVENT)
		return false;
	memset(&mm, 0, sizeof(mm));
	memcpy(&mm, m->data, sizeof(mm));
	memset(&ev, 0, sizeof(ev));
	ev.type = FW89_EV_MEDIA;
	if (m->h.type == MEDIAD_EVT_LIBRARY) {
		sdk_media_library_changed();
		ev.u.media.library = true;
	} else if (m->h.type == MEDIAD_EVT_NOW) {
		now_from(&mm);
	} else {
		return true;
	}
	ev.u.media.now = media_now;
	update_playing();
	deliver(&ev);
	ui_status_changed();
	return true;
}

/* --- telephony (telephony/telephony.h) ------------------------------------------------------ */

static bool telephony_in(const struct bus_msg *m) {
	if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_PIN) {
		struct telephony_pin_result r;
		struct fw89_event ev = {.type = FW89_EV_PIN};

		memcpy(&r, m->data, sizeof(r));
		if (ui_test.trace)
			printf("ui: pin %u (%u tries)\n", r.result, r.tries);
		ev.u.pin.result = r.result;
		ev.u.pin.tries = r.tries;
		deliver(&ev);
		ui_pin_result(r.result, r.tries);
		return true;
	}
	if (m->h.kind != BUS_K_EVENT || m->h.type != TELEPHONY_EVT_STATUS)
		return false;
	struct telephony_status st;
	memcpy(&st, m->data, sizeof(st));
	if (ui_test.trace)
		printf("ui: telephony %u %s signal %u\n", st.registration, st.operator, st.signal);
	ui_status.registration = st.registration;
	ui_status.signal = st.signal;
	memcpy(ui_status.operator, st.operator, sizeof(ui_status.operator));
	return true;
}

void ui_sdk_bus_in(const struct bus_msg *m) {
	if (powerd_in(m))
		return;
	uint16_t block = m->h.type & 0xFF00;
	if (block == 0x0900) {
		if (m->h.type == TELEPHONY_EVT_PIN) {
			telephony_in(m);
			return;
		}
		if (telephony_in(m)) {
			ui_status_changed();
			ui_sdk_status_events();
		}
		return;
	}
	if (block == 0x0400) {
		playback_in(m);
		return;
	}
	if (block == 0x0300) {
		media_in(m);
		return;
	}
	if (!card_in(m))
		return;
	ui_status_changed();
	ui_sdk_status_events();
}

/* The state at start: mediad restored the queue (without playing), audiod may play already. */
static void playback_start(void) {
	struct fw89_now now;
	if (fw89_audio_state(&play_now) != 0)
		memset(&play_now, 0, sizeof(play_now));
	if (fw89_media_now(&now) == 0)
		media_now = now;
	if (sdk_port_bus())
		update_playing();
}

/* --- The phone's settings ------------------------------------------------------------------- */

enum {
	SYS_LANGUAGE = 1,
	SYS_CLOCK_24H = 2,
	SYS_TIMEZONE = 3
};

static const struct settings_key sys_keys[] = {
        SETTINGS_KEY_INT(SYS_LANGUAGE, "language", 0, 0, UI_LANG_COUNT - 1),
        SETTINGS_KEY_BOOL(SYS_CLOCK_24H, "clock_24h", 1),
        SETTINGS_KEY_INT(SYS_TIMEZONE, "timezone_min", 0, -720, 840),
};

static const struct settings_ns sys_ns = {
        .name = "system",
        .id = SETTINGS_NS_SYSTEM,
        .version = 1,
        .keys = sys_keys,
        .n_keys = sizeof(sys_keys) / sizeof(sys_keys[0]),
};

static struct settings *sys;

/* The namespace, opened when it is first written or when its file exists. */
static struct settings *sys_open(bool create) {
	if (!sys && (create || access(SETTINGS_DIR "/system", F_OK) == 0))
		sys = settings_open(&sys_ns, NULL, sdk_port_bus());
	return sys;
}

static void setting_event(int id) {
	struct fw89_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = FW89_EV_SETTING;
	ev.u.setting.id = id;
	deliver(&ev);
}

static int sys_power_id(int id) {
	return id == FW89_SYS_BRIGHTNESS    ? POWERD_SET_BRIGHTNESS
	       : id == FW89_SYS_BACKLIGHT_S ? POWERD_SET_BACKLIGHT_S
	                                    : POWERD_SET_AUTOLOCK_S;
}

int fw89_sys_get(int id, int32_t *value) {
	switch (id) {
		case FW89_SYS_LANGUAGE:
			*value = ui_lang_get();
			return 0;
		case FW89_SYS_CLOCK_24H:
			*value = ui_status.h24;
			return 0;
		case FW89_SYS_TIMEZONE_MIN:
			*value = sys_open(false) ? settings_get_int(sys, SYS_TIMEZONE) : 0;
			return 0;
		case FW89_SYS_VOLUME:
			*value = (int32_t)fw89_audio_volume();
			return 0;
		case FW89_SYS_BRIGHTNESS:
		case FW89_SYS_BACKLIGHT_S:
		case FW89_SYS_AUTOLOCK_S: {
			struct powerd_req req = {.id = sys_power_id(id)};
			int ret = powerd_call(POWERD_REQ_GET, &req);
			if (ret == 0)
				*value = req.value;
			return ret;
		}
		default:
			return -ENOSYS;
	}
}

int fw89_sys_set(int id, int32_t value) {
	int ret = 0;
	switch (id) {
		case FW89_SYS_LANGUAGE:
			if (value < 0 || value >= UI_LANG_COUNT)
				return -ERANGE;
			if (sys_open(true))
				ret = settings_set_int(sys, SYS_LANGUAGE, value);
			ui_lang_set((enum ui_lang)value);
			ui_rebuild_all();
			break;
		case FW89_SYS_CLOCK_24H:
			if (value != 0 && value != 1)
				return -ERANGE;
			if (sys_open(true))
				ret = settings_set_bool(sys, SYS_CLOCK_24H, value);
			ui_status.h24 = value;
			ui_status_changed();
			break;
		case FW89_SYS_TIMEZONE_MIN:
			if (value < -720 || value > 840)
				return -ERANGE;
			ret = sys_open(true) ? settings_set_int(sys, SYS_TIMEZONE, value) : -errno;
			break;
		case FW89_SYS_VOLUME:
			ret = fw89_audio_set_volume((unsigned)value);
			break;
		case FW89_SYS_BRIGHTNESS:
		case FW89_SYS_BACKLIGHT_S:
		case FW89_SYS_AUTOLOCK_S: {
			struct powerd_req req = {.id = sys_power_id(id), .value = value};
			ret = powerd_call(POWERD_REQ_SET, &req);
			break;
		}
		default:
			return -ENOSYS;
	}
	if (ret >= 0)
		setting_event(id);
	return ret;
}

void ui_sdk_start(struct bus *bus) {
	sdk_port_init(bus);
	if (bus) {
		struct bus_msg reply;
		if (bus_call(bus, BUS_EP_STORAGED, STORAGED_REQ_STATUS, NULL, 0, &reply, 2000) >= 0 &&
		        reply.h.status == 0)
			card_in(&reply);
		if (bus_call(bus, BUS_EP_POWERD, POWERD_REQ_STATUS, NULL, 0, &reply, 2000) >=
		                (int)sizeof(struct powerd_status) &&
		        reply.h.status == 0) {
			struct powerd_status st;
			memcpy(&st, reply.data, sizeof(st));
			ui_power.charge_mode = st.mode == POWERD_MODE_CHARGE;
			ui_power.dark = st.screen.state == POWERD_SCREEN_OFF;
			battery_in(&st.battery, false);
		}
	}
	if (sys_open(false)) {
		ui_lang_set((enum ui_lang)settings_get_int(sys, SYS_LANGUAGE));
		ui_status.h24 = settings_get_bool(sys, SYS_CLOCK_24H);
	}
	playback_start();
}

void ui_cover_sizes(uint16_t sizes[3], uint32_t *bg) {
	sizes[0] = UI_COVER_THUMB;
	sizes[1] = UI_COVER_WIDGET;
	sizes[2] = UI_COVER_PLAYER;
	lv_color_t c = ui_color(UI_C_RAISED);
	*bg = (uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue;
}
