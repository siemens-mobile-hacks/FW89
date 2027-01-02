/* SPDX-License-Identifier: MIT */
/*
 * The SDK calls that need the UI thread or its state (sdk/README.md): theme sizes and colours,
 * screen styles, timers (LVGL timers, so they run between keys and screen updates), the clock,
 * events to apps, the status and the phone's settings. The calls that don't touch the UI are in
 * sdk/src.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include "reminder.h"
#include <fw89/system/device.h>
#include <fw89/system/fs.h>
#include <fw89/system/settings.h>
#include <fw89/system/sms.h>
#include <fw89/system/ui.h>
#include <fw89/system/clock.h>
#include <fw89/clock.h>
#include <fw89/system/fonts.h>
#include <fw89/system/event.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <audiod/audiod.h>
#include <bus/bus.h>
#include <mediad/index.h>
#include <mediad/msg.h>
#include <fw89/sms.h>
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/imei.h>
#include <platform/input.h>
#include <platform/lagtrace.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <safefile/safefile.h>
#include <platform/sgold_storage.h>
#include <powerd/powerd.h>
#include <settings/settings.h>
#include <storaged/storaged.h>
#include <telephony/telephony.h>

#include <fw89/bus.h>
#include <fw89/canvas.h>
#include <fw89/contacts.h>
#include <fw89/device.h>
#include <fw89/network.h>
#include <fw89/fs.h>
#include <fw89/media.h>
#include <fw89/settings.h>
#include <fw89/system/keys.h>
#include <fw89/system/speed.h>
#include <fw89/system/target.h>
#include <fw89/system/theme.h>
#include <fw89/system/download.h>
#include <fw89/system/jars.h>
#include <fw89/system/store.h>
#include <fw89/timer.h>
#include <ui/port.h>

#include "clock.h"
#include "sdk_port.h"
#include "history.h"
#include "ui/build.h"
#include "ui/core.h"
#include "ui/keys.h"
#include "stock_clock.h"
#include "file_zone.h"
#include "zone.h"
#include "ui/sounds.h"
#include "ui/ui.h"

uint8_t ui_card_state = FW89_CARD_NONE;
static uint32_t card_generation;
struct ui_power ui_power;

bool ui_has_slider(void) {
	struct platform_board_device dev;

	platform_board_device(&dev);
	return dev.slider;
}

/* --- Theme ---------------------------------------------------------------------------------- */

int fw89_theme_size(enum fw89_size size) {
	if (size == FW89_SIZE_SCREEN_W)
		return UI_SCREEN_W;
	if (size == FW89_SIZE_SCREEN_H)
		return UI_SCREEN_H;
	if (size == FW89_SIZE_STATUS_BAR_HEIGHT)
		return UI_SQUARE ? 0 : UI_BAR_STATUS;
	static const int16_t px[FW89_SIZE_COUNT] = {
	        [FW89_SIZE_TITLE_HEIGHT] = UI_BAR_HEADER,
	        [FW89_SIZE_SOFTKEY_BAR_HEIGHT] = UI_BAR_SOFTKEY,
	        [FW89_SIZE_SIDE_PADDING] = UI_PAD,
	        [FW89_SIZE_COVER_THUMBNAIL] = UI_COVER_THUMB,
	        [FW89_SIZE_COVER_WIDGET] = UI_COVER_WIDGET,
	        [FW89_SIZE_COVER_PLAYER] = UI_COVER_PLAYER,
	        [FW89_SIZE_ICON_LARGE] = UI_ICON_HERO,
	        [FW89_SIZE_ROW_IMAGE] = UI_COVER_ROW,
	        [FW89_SIZE_ICON_SMALL] = UI_ICON_STATUS,
	};
	return (unsigned)size < FW89_SIZE_COUNT ? px[size] : 0;
}

uint16_t fw89_theme_color(enum fw89_color color) {
	/* The accent for a fill, which FW89_COLOR_TEXT_ON_ACCENT is readable on. */
	return lv_color_to_u16(ui_color(color == FW89_COLOR_ACCENT ? UI_C_ACCENT : ui_sdk_color(color)));
}

void fw89_screen_set_wallpaper_visible(fw89_screen *s, bool visible) {
	s->wall = visible;
}

void fw89_screen_set_status_bar_clock_visible(fw89_screen *s, bool visible) {
	s->noclock = !visible;
}

void fw89_screen_set_layout(fw89_screen *s, enum fw89_screen_layout layout) {
	s->full = layout == FW89_SCREEN_LAYOUT_FULL_SCREEN;
	s->nopad = layout != FW89_SCREEN_LAYOUT_NORMAL;
}

void fw89_volume_overlay_show(unsigned level, unsigned max) {
	ui_hud_show(level, max);
}

const char *fw89_language_current_code(void) {
	return ui_lang_codes[ui_lang_get()];
}

/* --- Timers --------------------------------------------------------------------------------- */

struct fw89_timer {
	int id;
	lv_timer_t *lt;
	fw89_app *app;
	void (*fn)(void *ctx);
	void *ctx;
	bool repeat, foreground, posted, deliver;
	struct fw89_timer *next;
};

static struct fw89_timer *timers;
int ui_terminal_fd = -1, ui_terminal_listener;
bool fw89_terminal_watch_output(int fd, int listener) {
#ifdef __NuttX__
	ui_terminal_fd = fd;
	ui_terminal_listener = listener;
	return true;
#else
	(void)fd;
	(void)listener;
	return false;
#endif
}
static fw89_app *timer_front;
static pthread_mutex_t timer_lock = PTHREAD_MUTEX_INITIALIZER;

void ui_sdk_timer_front(fw89_app *app) {
	if (app == timer_front)
		return;
	timer_front = app;
	for (struct fw89_timer *t = timers; t; t = t->next) {
		if (!t->foreground)
			continue;
		if (t->app == app) {
			lv_timer_reset(t->lt);
			lv_timer_resume(t->lt);
		} else
			lv_timer_pause(t->lt);
	}
}

void fw89_app_post(int id) {
	if (id <= 0)
		return;
	bool wake = false;
	pthread_mutex_lock(&timer_lock);
	for (struct fw89_timer *t = timers; t; t = t->next) {
		if (t->id == id && t->repeat) {
			wake = !t->posted;
			t->posted = true;
			break;
		}
	}
	pthread_mutex_unlock(&timer_lock);
	if (wake)
		ui_port_wake();
}

/* Callbacks may remove any listener or close their module. Never retain a
 * list cursor across a callback, and defer posts during dispatch. */
static void posted_tick(void) {
	pthread_mutex_lock(&timer_lock);
	for (struct fw89_timer *t = timers; t; t = t->next) {
		t->deliver = t->posted;
		t->posted = false;
	}
	pthread_mutex_unlock(&timer_lock);
	for (;;) {
		struct fw89_timer *t = timers;
		while (t && !t->deliver)
			t = t->next;
		if (!t)
			return;
		t->deliver = false;
		if (!t->lt)
			t->fn(t->ctx);
		else if (!t->foreground || t->app == timer_front)
			lv_timer_ready(t->lt);
	}
}

static void timer_cb(lv_timer_t *lt) {
	struct fw89_timer *t = lv_timer_get_user_data(lt);
	void (*fn)(void *) = t->fn;
	void *ctx = t->ctx;
	if (!t->repeat)
		fw89_timer_stop(t->id);
	fn(ctx);
}

static int start_timer(fw89_app *app, unsigned ms, bool repeat, bool foreground,
        fw89_timer_callback fn, void *ctx) {
	static int last_id;
	if (!fn || (foreground && !app))
		return -EINVAL;
	if (last_id == INT_MAX)
		return -EOVERFLOW;
	struct fw89_timer *t = calloc(1, sizeof(*t));
	if (!t)
		return -ENOMEM;
	if (!repeat || ms)
		t->lt = lv_timer_create(timer_cb, ms ? ms : 1, t);
	if ((!repeat || ms) && !t->lt) {
		free(t);
		return -ENOMEM;
	}
	t->id = ++last_id;
	t->app = app;
	t->fn = fn;
	t->ctx = ctx;
	t->repeat = repeat;
	t->foreground = foreground;
	if (foreground && app != timer_front)
		lv_timer_pause(t->lt);
	pthread_mutex_lock(&timer_lock);
	t->next = timers;
	timers = t;
	pthread_mutex_unlock(&timer_lock);
	return t->id;
}

int fw89_timer_start_once(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, ms, false, false, fn, ctx);
}

int fw89_timer_start_repeating(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return ms ? start_timer(app, ms, true, false, fn, ctx) : -EINVAL;
}

int fw89_timer_start_foreground(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return ms ? start_timer(app, ms, true, true, fn, ctx) : -EINVAL;
}

int fw89_app_listen(fw89_app *app, fw89_timer_callback fn, void *ctx) {
	return app ? start_timer(app, 0, true, false, fn, ctx) : -EINVAL;
}

void fw89_timer_stop(int id) {
	if (id <= 0)
		return;
	for (struct fw89_timer **p = &timers; *p; p = &(*p)->next) {
		struct fw89_timer *t = *p;
		if (t->id == id) {
			pthread_mutex_lock(&timer_lock);
			*p = t->next;
			pthread_mutex_unlock(&timer_lock);
			if (t->lt)
				lv_timer_delete(t->lt);
			free(t);
			return;
		}
	}
}

uint32_t fw89_uptime_ms(void) {
	return ui_ms();
}

void fw89_clock_get(struct fw89_date_time *t) {
	int mon;
	ui_now(&t->hour, &t->minute, &t->weekday, &t->day, &mon, &t->year);
	t->month = mon + 1;
}

static bool leap(int y) {
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

/* The clock moves by the difference between t and the time shown: the RTC keeps UTC, and what is
   shown may have the time zone added or be the test configuration's fixed clock, which moves
   with it. */
int fw89_clock_set(const struct fw89_date_time *t) {
	static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (!t || t->year < 2000 || t->year > 2099 || t->month < 1 || t->month > 12 || t->day < 1 ||
	        t->day > days[t->month - 1] + (t->month == 2 && leap(t->year)) || t->hour < 0 ||
	        t->hour > 23 || t->minute < 0 || t->minute > 59)
		return -EINVAL;
	struct fw89_date_time shown;
	fw89_clock_get(&shown);
	struct tm a = {.tm_year = t->year - 1900,
	        .tm_mon = t->month - 1,
	        .tm_mday = t->day,
	        .tm_hour = t->hour,
	        .tm_min = t->minute};
	struct tm b = {.tm_year = shown.year - 1900,
	        .tm_mon = shown.month - 1,
	        .tm_mday = shown.day,
	        .tm_hour = shown.hour,
	        .tm_min = shown.minute};
	time_t delta = timegm(&a) - timegm(&b), now = time(NULL);
	/* The seconds go on when only the date is set. */
	if (t->hour != shown.hour || t->minute != shown.minute)
		now -= now % 60;
	struct timespec ts = {.tv_sec = now};
	if (delta) {
		int64_t local = (now + delta) / 60 + ui_zone_offset(now / 60);
		ts.tv_sec = (time_t)(ui_zone_utc(local) * 60) + now % 60;
	}
	int ret = ui_clock_set(&ts);
	bool fixed = ui_test.clock_min >= 0 || ui_test.year;
	if (ui_test.clock_min >= 0)
		ui_test.clock_min = t->hour * 60 + t->minute;
	if (ui_test.year) {
		ui_test.year = t->year;
		ui_test.mon = t->month - 1;
		ui_test.mday = t->day;
	}
	ui_status_changed();
	return fixed ? 0 : ret;
}

static int formatted(char *buf, size_t len, const char *text) {
	if (!buf && len)
		return -EINVAL;
	size_t n = strlen(text);
	if (n >= len) {
		if (len)
			buf[0] = 0;
		return -ENOSPC;
	}
	memcpy(buf, text, n + 1);
	return 0;
}

int fw89_format_current_time(char *buf, size_t len) {
	char text[32];
	ui_clock_text(text, sizeof(text));
	return formatted(buf, len, text);
}

int fw89_format_time_of_day(unsigned minute, char *buf, size_t len) {
	if (minute >= 24 * 60)
		return -ERANGE;
	char text[32];
	ui_time_text(text, sizeof(text), minute / 60, minute % 60);
	return formatted(buf, len, text);
}

int fw89_format_current_date(char *buf, size_t len) {
	struct fw89_date_time t;
	char text[64];
	fw89_clock_get(&t);
	ui_date_short(text, sizeof(text), t.weekday, t.day, t.month - 1);
	return formatted(buf, len, text);
}

int fw89_local_time_from_unix(uint32_t when, struct fw89_date_time *t) {
	time_t at = (time_t)when + (time_t)ui_zone_offset(when / 60) * 60;
	struct tm tm;
	if (!t || !gmtime_r(&at, &tm))
		return -EINVAL;
	*t = (struct fw89_date_time){.year = tm.tm_year + 1900,
	        .month = tm.tm_mon + 1,
	        .day = tm.tm_mday,
	        .weekday = tm.tm_wday,
	        .hour = tm.tm_hour,
	        .minute = tm.tm_min};
	return 0;
}

unsigned fw89_time_region_at(unsigned n) {
	return zones_eastward(n);
}

const char *fw89_time_region_city(unsigned region) {
	char key[32];
	const char *id = zones_id(region);
	if (!id)
		return NULL;
	snprintf(key, sizeof(key), "world.%s", id);
	return fw89_tr(key);
}

int fw89_time_region_offset_minutes(unsigned region) {
	return zones_offset(region, ui_utc_min());
}

static int format_local(uint32_t when, char *buf, size_t len, bool full, bool omit_current_year) {
	struct fw89_date_time now, at;
	int err = fw89_local_time_from_unix(when, &at);
	if (err)
		return err;
	fw89_clock_get(&now);
	char clock[32], date[64], text[128];
	ui_time_text(clock, sizeof(clock), at.hour, at.minute);
	if (full) {
		ui_date_short(date, sizeof(date), at.weekday, at.day, at.month - 1);
		if (omit_current_year && at.year == now.year)
			snprintf(text, sizeof(text), "%s, %s", date, clock);
		else
			snprintf(text, sizeof(text), "%s %d, %s", date, at.year, clock);
	} else if (at.year != now.year) {
		snprintf(text, sizeof(text), "%02d.%02d.%d", at.day, at.month, at.year);
	} else if (at.month == now.month && at.day == now.day) {
		return formatted(buf, len, clock);
	} else {
		ui_date_short(date, sizeof(date), at.weekday, at.day, at.month - 1);
		const char *day = strstr(date, ", ");
		return formatted(buf, len, day ? day + 2 : date);
	}
	return formatted(buf, len, text);
}

int fw89_format_date_time(uint32_t when, char *buf, size_t len) {
	return format_local(when, buf, len, true, false);
}

int fw89_format_message_time(uint32_t when, char *buf, size_t len) {
	return format_local(when, buf, len, true, true);
}

int fw89_format_date_time_short(uint32_t when, char *buf, size_t len) {
	return format_local(when, buf, len, false, false);
}

/* --- Events and status ---------------------------------------------------------------------- */

#define SUB_MAX 32

static struct sub {
	int id;
	fw89_app *app;
	uint32_t mask;
	fw89_event_callback fn;
	fw89_system_event_callback system;
	void *ctx;
} subs[SUB_MAX];
static int last_sub;
static struct fw89_status last;

static int subscribe(struct sub sub, uint32_t allowed) {
	if (!sub.app || !sub.mask || (sub.mask & ~allowed) || (!sub.fn && !sub.system))
		return -EINVAL;
	if (last_sub == INT_MAX)
		return -EOVERFLOW;
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (!subs[i].id) {
			sub.id = ++last_sub;
			subs[i] = sub;
			return sub.id;
		}
	return -ENOMEM;
}

int fw89_event_subscribe(fw89_app *app, uint32_t mask, fw89_event_callback fn, void *ctx) {
	return subscribe((struct sub){.app = app, .mask = mask, .fn = fn, .ctx = ctx},
	        (FW89_EVENT_SCHEDULE << 1) - 1);
}

int fw89_system_event_subscribe(fw89_app *app, uint32_t mask, fw89_system_event_callback fn,
        void *ctx) {
	return subscribe((struct sub){.app = app, .mask = mask, .system = fn, .ctx = ctx},
	        (FW89_SYSTEM_EVENT_SIM_CODE << 1) - 1);
}

void fw89_event_unsubscribe(int id) {
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (id > 0 && subs[i].id == id)
			subs[i] = (struct sub){0};
}

static void deliver(const struct fw89_event *ev) {
	int through = last_sub;
	for (unsigned i = 0; i < SUB_MAX; i++) {
		struct sub s = subs[i];
		if (s.fn && s.id <= through && (s.mask & ev->type))
			s.fn(ev, s.ctx);
	}
}

static void deliver_system(const struct fw89_system_event *ev) {
	int through = last_sub;
	for (unsigned i = 0; i < SUB_MAX; i++) {
		struct sub s = subs[i];
		if (s.system && s.id <= through && (s.mask & ev->type))
			s.system(ev, s.ctx);
	}
}

static uint32_t pending_events;

void ui_sdk_notify(uint32_t events) {
	pending_events |= events;
}

/* The asynchronous catalog can finish without a Java frame. Do not keep a
 * reference to a retired card or wake a sleeping handset to check for it. */
static void catalog_tick(void) {
	static bool busy, ready;
	static uint32_t generation;
	if (fw89_store_running()) {
		busy = true;
		return;
	}
	if (busy) {
		busy = false;
		ui_sdk_notify(FW89_EVENT_LAUNCHABLES);
	}
	for (unsigned i = 0; i < SUB_MAX; i++) {
		if (!subs[i].fn || !(subs[i].mask & FW89_EVENT_LAUNCHABLES))
			continue;
		struct jars jars = {0};
		if (ui_image_app("j2me") && jars_get(&jars)) {
			if (!ready || generation != jars.generation)
				ui_sdk_notify(FW89_EVENT_LAUNCHABLES);
			generation = jars.generation;
			ready = true;
			jars_put(&jars);
		} else
			ready = false;
		break;
	}
}

void ui_sdk_events_tick(void) {
	posted_tick();
	catalog_tick();
	static int64_t minute = -1;
	int64_t now = ui_alarm_now() / 60;
	if (now != minute) {
		minute = now;
		pending_events |= FW89_EVENT_CLOCK;
	}
	uint32_t events = pending_events;
	pending_events = 0;
	for (uint32_t bit = 1; events; bit <<= 1)
		if (events & bit) {
			events &= ~bit;
			deliver(&(struct fw89_event){.type = bit});
		}
}

void ui_call_event(const struct ui_call_details *c) {
	struct fw89_event ev = {.type = FW89_EVENT_CALL, .data.call = {.state = c->state, .incoming = c->dir != 0}};
	bool connected = ui_call_connected();

	/* First the apps: one that records gives the audio path back for the ring. */
	deliver(&ev);
	ui_call_state(c);
	if (ui_call_connected() != connected)
		ui_status_bar_changed();
}

void ui_sdk_app_closed(fw89_app *app) {
	if (ui_power.vibrator == app) {
		fw89_app_vibrate(app, 0, 0);
		ui_power.vibrator = NULL;
	}
	if (ui_power.keeper == app)
		fw89_app_set_keep_screen_on(app, false);
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (subs[i].id && subs[i].app == app)
			memset(&subs[i], 0, sizeof(subs[i]));
	struct fw89_timer *t = timers;
	while (t) {
		struct fw89_timer *next = t->next;
		if (t->app == app)
			fw89_timer_stop(t->id);
		t = next;
	}
}

void ui_sdk_forget_code(uintptr_t start, uintptr_t end) {
	for (unsigned i = 0; i < SUB_MAX; i++)
		if (((uintptr_t)subs[i].fn >= start && (uintptr_t)subs[i].fn < end) ||
		        ((uintptr_t)subs[i].system >= start && (uintptr_t)subs[i].system < end))
			memset(&subs[i], 0, sizeof(subs[i]));
	struct fw89_timer *t = timers;
	while (t) {
		struct fw89_timer *next = t->next;
		if ((uintptr_t)t->fn >= start && (uintptr_t)t->fn < end)
			fw89_timer_stop(t->id);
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
	memcpy(out->operator_name, ui_status.operator, sizeof(out->operator_name));
	memcpy(out->msisdn, ui_status.msisdn, sizeof(out->msisdn));
	out->battery_mv = ui_power.mv;
}

int fw89_call_get_status(struct fw89_call_status *out) {
	if (!out)
		return -EINVAL;
	if (!UI_HAS_GSM)
		return -ENOSYS;
	out->state = ui_call.st.state;
	out->incoming = ui_call.st.dir != 0;
	return 0;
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
		ev.type = FW89_EVENT_BATTERY;
		ev.data.battery.percent = now.battery;
		ev.data.battery.charging = now.charging;
		deliver(&ev);
	}
	if (now.card != last.card) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EVENT_CARD;
		ev.data.card.state = now.card;
		ev.data.card.generation = card_generation;
		deliver(&ev);
	}
	if (now.playing != last.playing || now.queued != last.queued) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EVENT_PLAYBACK;
		fw89_audio_query_playback(&ev.data.playback);
		ev.data.playback.error = 0; /* had its own event */
		ev.data.playback.state = now.playing  ? FW89_PLAYBACK_PLAYING
		                      : now.queued ? FW89_PLAYBACK_PAUSED
		                                   : FW89_PLAYBACK_STOPPED;
		deliver(&ev);
	}
	static char network[sizeof(ui_status.network)], provider[sizeof(ui_status.provider)];
	if (now.registration != last.registration || now.signal != last.signal ||
	    strcmp(network, ui_status.network) != 0 || strcmp(provider, ui_status.provider) != 0 ||
	    strcmp(now.operator_name, last.operator_name) != 0 || strcmp(now.msisdn, last.msisdn) != 0) {
		memset(&ev, 0, sizeof(ev));
		ev.type = FW89_EVENT_NETWORK;
		ev.data.network.registration = now.registration;
		ev.data.network.signal_bars = now.signal;


		memcpy(network, ui_status.network, sizeof(network));
		memcpy(provider, ui_status.provider, sizeof(provider));
		deliver(&ev);
	}
	last = now;
}

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	struct statvfs v;
	if (statvfs(dir, &v) != 0 || !v.f_blocks)
		return false;
	uint64_t u = v.f_frsize ? v.f_frsize : v.f_bsize;
	*total = (uint64_t)v.f_blocks * u;
	*avail = ui_test.free_fixed ? v.f_blocks / 2 * u : (uint64_t)v.f_bavail * u;
	if (unit)
		*unit = u;
	return true;
}

bool ui_card_free(uint64_t *bytes) {
	uint64_t total;
	return ui_card_state == FW89_CARD_MOUNTED && fw89_fs_space(FW89_FOLDER_CARD, bytes, &total, NULL);
}

/* The updater reads the file across shutdown. Only reclaim the store's private
   staging names on the first mount of each volume at boot. */
static void clean_downloads(const char *base) {
	static const char *const names[] = {STORE_PART, STORE_UPDATE, STORE_PACKAGE, STORE_SHOT};
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char path[DOWNLOAD_PATH];
		snprintf(path, sizeof(path), "%s%s", base, names[i]);
		unlink(path);
	}
}

static bool card_in(const struct bus_msg *m) {
	if (m->h.kind != BUS_K_EVENT && m->h.kind != BUS_K_REPLY)
		return false;
	if (m->h.type != STORAGED_EVT_MOUNTED && m->h.type != STORAGED_EVT_REMOVED &&
	        m->h.type != STORAGED_EVT_LEAVING && m->h.type != STORAGED_EVT_FAILED &&
	        m->h.type != STORAGED_REQ_STATUS)
		return false;
	struct storaged_card c;
	memcpy(&c, m->data, sizeof(c));
	ui_card_state = c.state == STORAGED_MOUNTED  ? FW89_CARD_MOUNTED
	                : c.state == STORAGED_FAILED ? FW89_CARD_FAILED
	                                             : FW89_CARD_NONE;
	static bool cleaned;
	if (ui_card_state == FW89_CARD_MOUNTED && !cleaned) {
		cleaned = true;
		clean_downloads(FW89_FOLDER_CARD);
	}
	card_generation = c.generation;
	if (!UI_SHELL_ONLY)
		jars_card(ui_card_state == FW89_CARD_MOUNTED, c.id);
	ui_status.card = ui_card_state == FW89_CARD_MOUNTED;
	return true;
}

/* --- powerd (powerd/powerd.h) --------------------------------------------------------------- */

#define POWERD_TIMEOUT_MS 1000

#define HISTORY_FILE FW89_VAR_LOGS "/battery-v1"
static struct battery_log history;
static uint32_t checkpoint_ms;
static bool history_enabled;

/* The history's file is written on a thread of its own: on a nearly full /data one save can take
   the file system seconds, which neither the keys nor a switch-off may wait for. */
#define HISTORY_STACK  12288 /* sieffs writes: 7.7 KB seen on a phone */
#define HISTORY_END_MS 2000
static struct {
	pthread_mutex_t lock;
	pthread_cond_t done;
	struct battery_log log;
	bool busy;
} saver = {.lock = PTHREAD_MUTEX_INITIALIZER, .done = PTHREAD_COND_INITIALIZER};

static void *history_save(void *arg) {
	(void)arg;
	int err = safefile_mkdirs(FW89_VAR_LOGS);
	if (!err)
		err = battery_save(&saver.log, HISTORY_FILE, time(NULL));
	if (err < 0)
		printf("ui: battery history save failed %d\n", err);
	pthread_mutex_lock(&saver.lock);
	saver.busy = false;
	pthread_cond_signal(&saver.done);
	pthread_mutex_unlock(&saver.lock);
	return NULL;
}

/* Waits up to HISTORY_END_MS for a save that runs. */
static bool history_wait(void) {
	struct timespec until;
	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += HISTORY_END_MS / 1000;
	int err = 0;
	pthread_mutex_lock(&saver.lock);
	while (saver.busy && !err)
		err = pthread_cond_timedwait(&saver.done, &saver.lock, &until);
	bool idle = !saver.busy;
	pthread_mutex_unlock(&saver.lock);
	return idle;
}

static void trial_leave(void);
static void trial_clock(void);

static void history_checkpoint(bool shutdown) {
	if (!history_enabled || !history.data.count)
		return;
	uint32_t now = ui_ms();
	if (!shutdown && now - checkpoint_ms < 3600000u)
		return;
	checkpoint_ms = now;
	if (shutdown)
		history_enabled = false;
	battery_step(&history, now, history.activity, history.data.percent,
	        history.data.valid ? history.data.mv : 0, history.data.external);
	(void)fw89_battery_history();
	pthread_mutex_lock(&saver.lock);
	bool busy = saver.busy;
	pthread_mutex_unlock(&saver.lock);
	if (busy && (!shutdown || !history_wait()))
		return;
	saver.log = history;
	saver.busy = true;
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, HISTORY_STACK);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int err = pthread_create(&thread, &attr, history_save, NULL);
	pthread_attr_destroy(&attr);
	if (err) {
		saver.busy = false;
		printf("ui: battery history thread failed %d\n", -err);
	} else if (shutdown && !history_wait()) {
		printf("ui: battery history not saved in time\n");
	}
}

static enum battery_activity activity(void) {
	if (ui_call.st.state != FW89_CALL_NONE && ui_call.st.state != FW89_CALL_ENDED)
		return BATTERY_CALL;
	if (ui_status.playing > 0)
		return BATTERY_AUDIO;
	return ui_power.dark ? BATTERY_BACKGROUND : BATTERY_SCREEN;
}

/* Follow existing ticks and events. No timer to wake a sleeping handset. */
void ui_history_tick(void) {
	if (UI_SHELL_ONLY || !history.data.count)
		return;
	uint32_t now = ui_ms();
	enum battery_activity mode = activity();
	if (now - history.last_ms >= 30000 || history.activity != mode)
		battery_step(&history, now, mode, history.data.percent,
		        history.data.valid ? history.data.mv : 0, history.data.external);
	history_checkpoint(false);
}

const struct battery_history *fw89_battery_history(void) {
	if (!UI_SHELL_ONLY) {
		struct cpu_snapshot cpu;
		cpu_stats_snapshot(&cpu);
		uint64_t idle = cpu.sleep_us;
		for (unsigned i = 0; i < CPU_LEVELS; i++)
			idle += cpu.wait_us[i];
		uint64_t total = cpu.now_us - cpu.since_us;
		if (idle > total)
			idle = total;
		history.data.idle_seconds = history.prior_idle + idle / 1000000;
		history.data.active_seconds = history.prior_active + (total - idle) / 1000000;
	}
	return &history.data;
}

void fw89_battery_sleep(struct battery_sleep *out) {
	*out = (struct battery_sleep){0};
#ifdef CPU_SCCU_SLEEP
	_Static_assert((int)BATTERY_AWAKES == (int)CPU_AWAKE_COUNT &&
	                       (int)BATTERY_AWAKE_RADIO == (int)CPU_AWAKE_RADIO &&
	                       (int)BATTERY_AWAKE_SCREEN == (int)CPU_SLEEP_BUSY_FAST,
	        "enum cpu_awake's order");
	struct cpu_snapshot cpu;
	struct cpu_sleep_stats s;
	cpu_stats_snapshot(&cpu);
	cpu_sleep_stats(&s);
	uint64_t total = cpu.now_us - cpu.since_us;
	uint64_t slept = cpu.sleep_us < total ? cpu.sleep_us : total;
	out->known = true;
	out->off = s.stop != CPU_SLEEP_GOES_ON;
	out->usb = s.vetoes & 1u << CPU_SLEEP_VETO_USB;
	out->cable = s.vetoes & 1u << CPU_SLEEP_VETO_CABLE;
	out->percent = total ? (uint8_t)((slept * 100 + total / 2) / total) : 0;
	out->seconds = (uint32_t)(slept / 1000000);
	for (unsigned i = 0; i < BATTERY_AWAKES; i++)
		out->awake[i] = (uint32_t)(s.awake_us[i] / 1000000);
#endif
}

/* notify: after start, with the screens built. */
static void battery_in(const struct powerd_battery *b, bool notify) {
	if (!UI_SHELL_ONLY)
		battery_step(&history, ui_ms(), activity(), b->percent, b->mv,
		        b->charging || b->charger == POWER_CHARGER_CHARGER ||
		                b->charger == POWER_CHARGER_USB);
	if (!ui_power.mv_override)
		ui_power.mv = b->mv;
	bool fault = b->charge == POWERD_CHARGE_FAULT && ui_power.charge != POWERD_CHARGE_FAULT;
	bool charge_changed =
	        b->charge != ui_power.charge || b->charge_reason != ui_power.charge_reason;
	ui_power.charge = b->charge;
	ui_power.charge_reason = b->charge_reason;
	if (fault && notify)
		ui_charge_fault();
	if (charge_changed && notify)
		ui_layer_status();
	bool cleared = ui_power.alert == POWERD_ALERT_EMPTY && b->alert != POWERD_ALERT_EMPTY;
	ui_power.alert = b->alert;
	if (cleared)
		ui_power_empty_cleared();
	if (ui_power.batt_override)
		return;
	bool was = ui_status.charging;
	/* No voltage, no level: the reading failed. */
	ui_status.battery = b->mv || b->percent ? b->percent : FW89_BATTERY_UNKNOWN;
	ui_status.charging = b->charging;
	if (!notify)
		return;
	if (ui_test.trace)
		printf("ui: battery %u%s\n", ui_status.battery, ui_status.charging ? " charging" : "");
	if (ui_status.charging != was && b->charge != POWERD_CHARGE_FAULT)
		ui_charger_changed();
	ui_status_changed();
	ui_sdk_status_events();
}

static void powerd_send(uint16_t type, int32_t id, int32_t value) {
	struct powerd_req req = {.id = id, .value = value};
	if (sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_POWERD, type, &req, sizeof(req));
}

int sdk_powerd_call(uint16_t type, struct powerd_req *req) {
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

/* While the screen is dark nothing is drawn and nothing moves; lit, all of it is drawn anew. The
   boot screen is drawn before powerd lights it: until the first event the UI draws. */
static bool undrawn;

static void set_dark(bool dark) {
	ui_power.dark = dark;
	trial_clock();
	if (dark == undrawn)
		return;
	undrawn = dark;
	lv_display_enable_invalidation(lv_display_get_default(), !dark);
	if (dark)
		return;
	lv_obj_invalidate(lv_screen_active());
	if (lv_anim_count_running())
		lv_timer_resume(lv_anim_get_timer());
}

void ui_power_rest(void) {
	if (undrawn)
		lv_timer_pause(lv_anim_get_timer());
}

static int sys_power_id(int id) {
	return id == FW89_SYSTEM_SETTING_BRIGHTNESS    ? POWERD_SET_BRIGHTNESS
	       : id == FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS ? POWERD_SET_BACKLIGHT_S
	                                    : POWERD_SET_AUTOLOCK_S;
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
			set_dark(m->data[0] == POWERD_SCREEN_OFF);
			if (ui_power.dark)
				ui_power_menu_close();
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
			if (m->data[0] == POWERD_MODE_NORMAL && (ui_power.charge_mode || ui_power.alarm_mode)) {
				ui_power_switched_on();
			} else if (m->data[0] == POWERD_MODE_CHARGE && ui_power.alarm_mode) {
				ui_power.alarm_mode = false;
				ui_power.charge_mode = true;
				ui_sysmodal_show(UI_SYS_CHARGING, 0);
			}
			return true;
		case POWERD_EVT_SHUTDOWN: {
			struct powerd_shutdown sd;
			memcpy(&sd, m->data, sizeof(sd));
			trial_leave();
			history_checkpoint(true);
			ui_power_shutdown_shown(sd.restart != 0);
			return true;
		}
		case POWERD_EVT_UNSAVED: {
			struct powerd_req r;
			memcpy(&r, m->data, sizeof(r));
			for (int id = FW89_SYSTEM_SETTING_BRIGHTNESS; id <= FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS; id++)
				if (sys_power_id(id) == r.id) {
					ui_setting_event(id);
					ui_error_show(ui_tr(
					        r.value == -ENOSPC ? "files.err_phone_full" : "settings.save_failed"));
				}
			return true;
		}
		default:
			return false;
	}
}

static bool key_clicks; /* FW89_SYSTEM_SETTING_KEY_CLICKS */

/* A key reached the UI: tell powerd, and say whether the UI acts on it. With the backlight off
   the first press of a key only lights the screen, except END's and one that plays or sets the
   volume, if the keypad lock lets it through. */
bool ui_power_key(const struct fw89_key *k) {
	if (ui_power.swallow && k->code == ui_power.swallow_code) {
		/* A new press: the release was lost in a full queue. */
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_RELEASE)
			ui_power.swallow = false;
		if (k->type != FW89_KEY_PRESS)
			return false;
	}
	if (k->type != FW89_KEY_PRESS)
		return true;
	bool volume = k->role == FW89_KEY_ROLE_VOLUME_UP || k->role == FW89_KEY_ROLE_VOLUME_DOWN;
	bool media = (volume && ui_call_live()) || ui_act_media(ui_keys_act(k->role, false, NULL));
	bool through = k->role == FW89_KEY_ROLE_END || (media && ui_appmgr_lock_passes(k));
	bool dark = ui_power.dark;
	set_dark(false);
	powerd_send(POWERD_REQ_ACTIVITY, 0, 0);
	if (!dark || through) {
		if (key_clicks)
			sdk_audio_click();
		return true;
	}
	ui_power.swallow = true;
	ui_power.swallow_code = k->code;
	if (ui_test.trace)
		printf("ui: key woke the screen\n");
	return false;
}

static bool ringing;

static void power_inhibit_update(void) {
	bool on = ui_power.core_inhibit || ui_power.keeper || ringing;
	if (on == ui_power.inhibit)
		return;
	ui_power.inhibit = on;
	powerd_send(POWERD_REQ_INHIBIT, 0, on);
}

void ui_power_inhibit(bool on) {
	ui_power.core_inhibit = on;
	power_inhibit_update();
}

void ui_power_ringing(bool on) {
	ringing = on;
	power_inhibit_update();
	if (on)
		ui_power_lit();
}

void fw89_app_set_keep_screen_on(fw89_app *app, bool on) {
	if (on)
		ui_power.keeper = app;
	else if (ui_power.keeper == app)
		ui_power.keeper = NULL;
	power_inhibit_update();
}

_Static_assert(FW89_VIBRATE_JAVA == POWERD_VIBRATE_JAVA, "the flag goes to powerd as it is");

int fw89_app_vibrate(fw89_app *app, unsigned strength, uint32_t ms) {
	unsigned level = strength & ~(unsigned)FW89_VIBRATE_JAVA;
	if (strength == FW89_VIBRATE_TEST)
		level = 100;
	if (!app || level > 100 || ms > INT32_MAX)
		return -EINVAL;
	bool cancel = !level || !ms;
	if (cancel && ui_power.vibrator != app)
		return 0;
	struct powerd_req req = {.id = (int32_t)strength, .value = (int32_t)ms};
	if (strength == FW89_VIBRATE_TEST)
		req.id = POWERD_VIBRATE_PATTERN | POWERD_PATTERN_TEST;
	int ret = sdk_powerd_call(POWERD_REQ_VIBRATE, &req);
	if (ret)
		return ret;
	ui_power.vibrator = cancel ? NULL : app;
	return cancel ? 0 : req.value;
}

int ui_power_update(void) {
	struct powerd_req req = {0};
	return sdk_powerd_call(POWERD_REQ_UPDATE, &req);
}

void fw89_device_restart(void) {
	ui_restart();
}

void ui_power_switch_on(void) {
	powerd_send(POWERD_REQ_SWITCH_ON, 0, 0);
}

void ui_power_alarm(bool rings) {
	powerd_send(POWERD_REQ_ALARM, 0, rings);
}

static int powerd_get(uint16_t type, void *out, size_t len) {
	struct bus_msg reply;
	if (!sdk_port_bus())
		return -ENOSYS;
	int ret = bus_call(sdk_port_bus(), BUS_EP_POWERD, type, NULL, 0, &reply, POWERD_TIMEOUT_MS);
	if (ret < 0)
		return ret;
	if (reply.h.status < 0)
		return reply.h.status;
	if (ret < (int)len)
		return -EPROTO;
	memcpy(out, reply.data, len);
	return 0;
}

int ui_power_charge_diag(struct powerd_charge_diag *d, struct powerd_charge_history *h) {
	int ret = powerd_get(POWERD_REQ_CHARGE_DIAG, d, sizeof(*d));
	if (ret == 0)
		ret = powerd_get(POWERD_REQ_CHARGE_HISTORY, h, sizeof(*h));
	return ret;
}

/* Before the battery history: on a full /data each takes seconds, and powerd, which asks again,
   doesn't wait long enough for both. */
#define MUSIC_SAVE_MS 5000
static void music_save(void) {
	struct mediad_msg stop = {.type = MEDIAD_REQ_STOP, .u.item.flag = MEDIAD_STOP_OFF};
	struct bus_msg reply;
	(void)bus_call(sdk_port_bus(), BUS_EP_MEDIAD, MEDIAD_REQ_STOP, &stop, sizeof(stop), &reply,
	        MUSIC_SAVE_MS);
}

bool ui_power_off(void) {
	if (!sdk_port_bus())
		return false;
	trial_leave();
	music_save();
	history_checkpoint(true);
	return bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_POWEROFF, NULL, 0) >= 0;
}

bool ui_power_restart(void) {
	if (!sdk_port_bus())
		return false;
	trial_leave();
	music_save();
	history_checkpoint(true);
	return bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_RESTART, NULL, 0) >= 0;
}

void ui_power_screen_off(uint32_t delay_ms) {
	if (ui_test.trace && !delay_ms)
		printf("ui: screen off\n");
	powerd_send(POWERD_REQ_SCREEN_OFF, 0, (int32_t)delay_ms);
}

void ui_power_slider(bool closed) {
	if (!closed)
		set_dark(false);
	powerd_send(POWERD_REQ_SLIDER, 0, closed);
}

void ui_power_main_screen(bool front) {
	static bool told;
	if (front == told || !sdk_port_bus())
		return;
	told = front;
	powerd_send(POWERD_REQ_MAIN, 0, front);
}

bool ui_power_lit(void) {
	struct powerd_req req = {0};
	set_dark(false);
	if (!sdk_port_bus())
		return false;
	return bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_ACTIVITY, &req, sizeof(req)) >= 0;
}

/* --- Playback (audiod) and the queue (mediad) ----------------------------------------------- */

static struct fw89_playback play_now;
static struct fw89_media_now_playing media_now = {.song_id = FW89_MEDIA_NONE, .queue_position = FW89_MEDIA_NONE};

const struct fw89_playback *ui_play_now(void) {
	return &play_now;
}

uint8_t ui_song_state(void) {
	return media_now.state != FW89_PLAYBACK_STOPPED ? play_now.state : FW89_PLAYBACK_STOPPED;
}

int ui_sender_state(void) {
	return sdk_sender_state(&play_now, media_now.state);
}

const struct fw89_media_now_playing *ui_media_now(void) {
	return &media_now;
}

int fw89_audio_get_playback(struct fw89_playback *out) {
	*out = play_now;
	out->error = sdk_audio_error_at(out->track_id);
	return 0;
}

int fw89_media_get_now_playing(struct fw89_media_now_playing *out) {
	*out = media_now;
	return 0;
}

static int sender_shown = -1; /* ui_sender_state() at the last update_playing() */

/* The status bar's play icon: playing, paused (something queued), or nothing. */
static bool update_playing(void) {
	uint8_t state = sdk_audio_player_state(&play_now, media_now.state);
	bool queued = media_now.song_id != FW89_MEDIA_NONE || state != FW89_PLAYBACK_STOPPED;
	int8_t playing = state == FW89_PLAYBACK_PLAYING ? 1 : queued ? 0 : -1;
	sender_shown = ui_sender_state();
	if (sender_shown >= 0)
		playing = (int8_t)sender_shown;
	if (playing == ui_status.playing)
		return false;
	ui_status.playing = playing;
	return true;
}

void sdk_media_now_heard(const struct mediad_msg *mm) {
	media_now.song_id = mm->u.now.track;
	media_now.queue_position = mm->u.now.pos;
	media_now.queue_length = mm->u.now.len;
	media_now.position_ms = mm->u.now.position_ms;
	media_now.library_version = mm->u.now.generation;
	media_now.state = mm->u.now.state;
	media_now.shuffle = mm->u.now.shuffle;
	media_now.repeat = mm->u.now.repeat;
}

/* mediad announces a song before audiod opens it, so the one in media_now failed. Not if the
   decoder is already in the next one. */
static void cant_play(const struct audiod_msg *a) {
	struct fw89_media_song song;
	char text[FW89_MEDIA_TEXT_SIZE + 64];
	bool next = a->u.error.where == AUDIOD_AT_DECODE && a->u.error.track != play_now.track_id;
	if (next || media_now.state != FW89_PLAYBACK_PLAYING || fw89_media_get_song(media_now.song_id, &song)) {
		ui_toast_show(ui_tr("ui.cant_play"), FW89_ICON_WARNING);
		return;
	}
	snprintf(text, sizeof(text), "%s: %s", ui_tr("ui.cant_play_song"), song.title);
	ui_toast_show(text, FW89_ICON_WARNING);
}

static bool playback_in(const struct bus_msg *m) {
	const struct audiod_msg *a = (const struct audiod_msg *)m->data;
	struct fw89_event ev;
	if (m->h.kind != BUS_K_EVENT)
		return false;
	memset(&ev, 0, sizeof(ev));
	ev.type = FW89_EVENT_PLAYBACK;
	switch (m->h.type) {
		case AUDIOD_EVT_STATE: {
			uint8_t was = play_now.state;
			uint32_t was_track = play_now.track_id;
			sdk_audio_from_status(&a->u.state, &play_now);
			if ((LAG_MARKED(LAG_MEDIAD) || LAG_MARKED(LAG_CALL)) && play_now.track_id != was_track &&
			        play_now.state == FW89_PLAYBACK_PLAYING)
				LAG_MARK(LAG_PLAYING);
			if (sdk_audio_volume_heard(play_now.volume))
				ui_setting_event(FW89_SYSTEM_SETTING_VOLUME);
			ev.data.playback = play_now;
			int sender = sender_shown;
			if (update_playing() || was != play_now.state)
				ui_status_changed();
			/* A song of the phone's took the keys: nothing else tells the apps. */
			if (sender != sender_shown)
				deliver(&(struct fw89_event){.type = FW89_EVENT_BLUETOOTH_SOURCE});
			break;
		}
		case AUDIOD_EVT_VOLUME:
			if (sdk_audio_volume_heard(sdk_audio_volume_from(a->u.value)))
				ui_setting_event(FW89_SYSTEM_SETTING_VOLUME);
			/* As the phone's own volume keys, which a call, an alarm or a dialog takes. */
			if (!ui_power.dark && !ui_status.locked && !ui_call_live() && ui_sysmodal_get() == UI_SYS_NONE)
				ui_hud_show(sdk_audio_volume_from(a->u.value), FW89_VOLUME_MAX);
			return true;
		case AUDIOD_EVT_SENDER:
			update_playing();
			if (ui_test.trace)
				printf("ui: sender %d, play icon %d\n", ui_sender_state(), ui_status.playing);
			ui_status_changed();
			ev.type = FW89_EVENT_BLUETOOTH_SOURCE;
			break;
		case AUDIOD_EVT_CALL:
			ui_call_audio(a->u.call.speaker, a->u.call.muted);
			return true;
		case AUDIOD_EVT_BUTTON:
			ui_appmgr_headset_button(a->u.value == AUDIOD_BUTTON_HOLD);
			return true;
		case AUDIOD_EVT_ERROR:
			ev.data.playback = play_now;
			ev.data.playback.error = a->u.error.error;
			if (a->u.error.source == AUDIOD_ERROR_FILE || a->u.error.source == AUDIOD_ERROR_OUTPUT)
				sdk_audio_error_heard(a->u.error.track, a->u.error.error);
#if FW89_DIAGNOSTICS
			printf("audio: error %ld source=%u where=%u track=%lu\n", (long)a->u.error.error,
			        (unsigned)a->u.error.source, (unsigned)a->u.error.where,
			        (unsigned long)a->u.error.track);
#endif
			/* A failed preload can still be retried at the end of the current song.
			   Video feeds and in-memory MIDI report errors to their own callers. */
			if (a->u.error.source == AUDIOD_ERROR_FILE) {
				bool out = ui_card_state == FW89_CARD_NONE &&
				           (a->u.error.error == -ENOENT || a->u.error.error == -EIO ||
				                   a->u.error.error == -ENODEV);
				if (out)
					ui_toast_show(ui_tr("ui.no_card"), FW89_ICON_WARNING);
				else
					cant_play(a);
			} else if (a->u.error.source == AUDIOD_ERROR_OUTPUT && a->u.error.error == -ENODEV &&
			           play_now.state == AUDIOD_PLAYING) {
				/* A song or a video's sound, not a key tone. */
				printf("ui: no known loudspeaker on this phone\n");
				ui_toast_show(ui_tr("ui.no_speaker"), FW89_ICON_WARNING);
			}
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
	ev.type = FW89_EVENT_MEDIA;
	if (m->h.type == MEDIAD_EVT_LIBRARY) {
		sdk_media_library_changed();
		ev.data.media.library_changed = true;
	} else if (m->h.type == MEDIAD_EVT_NOW) {
		LAG_MARK(LAG_NOW_IN);
		sdk_media_now_heard(&mm);
	} else {
		return true;
	}
	ev.data.media.now = media_now;
	update_playing();
	deliver(&ev);
	ui_status_changed();
	return true;
}

/* --- telephony (telephony/telephony.h) ------------------------------------------------------ */

static bool telephony_in(const struct bus_msg *m) {
	if (m->h.kind == BUS_K_EVENT &&
	        (m->h.type == TELEPHONY_EVT_PIN || m->h.type == TELEPHONY_EVT_PUK)) {
		bool puk = m->h.type == TELEPHONY_EVT_PUK;
		struct telephony_pin_result r;
		struct fw89_system_event ev = {.type = puk ? FW89_SYSTEM_EVENT_SIM_PUK : FW89_SYSTEM_EVENT_SIM_PIN};

		memcpy(&r, m->data, sizeof(r));
		if (ui_test.trace)
			printf("ui: %s %u (%u tries)\n", puk ? "puk" : "pin", r.result, r.tries);
		ev.result = r.result;
		ev.tries_left = r.tries;
		deliver_system(&ev);
		if (puk) {
			ui_puk_result(r.result, r.tries);
			ui_sim_code_puk_result(r.result, r.tries);
		} else {
			ui_pin_result(r.result, r.tries);
		}
		return true;
	}
	if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_SIM_CODE) {
		struct telephony_sim_code_result r;
		struct fw89_system_event ev = {.type = FW89_SYSTEM_EVENT_SIM_CODE};

		_Static_assert((int)FW89_SIM_FDN_WRITE == (int)TELEPHONY_SIM_FDN_WRITE &&
		                       (int)FW89_SIM_UNBLOCK_PIN2 == (int)TELEPHONY_SIM_UNBLOCK_PIN2,
		               "enum fw89_sim_code mirrors enum telephony_sim_code_op");
		memcpy(&r, m->data, sizeof(r));
		if (ui_test.trace)
			printf("ui: sim code %u result %u (%u tries)\n", r.op, r.result, r.tries);
		ev.action = r.op;
		ev.result = r.result;
		ev.tries_left = r.tries;
		deliver_system(&ev);
		ui_sim_code_result(r.op, r.result, r.tries);
		return true;
	}
	if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_CALL) {
		struct telephony_call c;
		struct ui_call_details call = {0};

		memcpy(&c, m->data, sizeof(c));
		if (ui_test.trace)
			printf("ui: call %u cause %u %s\n", c.state, c.cause, c.number);
		call.state = c.state;
		call.dir = c.dir;
		call.cause = c.cause;
		memcpy(call.number, c.number, sizeof(call.number));
		ui_call_event(&call);
		return true;
	}
	if (m->h.kind != BUS_K_EVENT || m->h.type != TELEPHONY_EVT_STATUS)
		return false;
	struct telephony_status st;
	memcpy(&st, m->data, sizeof(st));
	if (ui_test.trace)
		printf("ui: telephony %u %s signal %u limit %u%s%s\n", st.registration, st.operator,
		       st.signal, st.limit, st.msisdn[0] ? " number " : "", st.msisdn);
	_Static_assert((int)UI_LIMIT_NO_TRANSMIT == (int)TELEPHONY_LIMIT_NO_TRANSMIT &&
	                       (int)UI_LIMIT_FAILED == (int)TELEPHONY_LIMIT_FAILED,
	               "enum ui_limit mirrors enum telephony_limit");
	ui_status.gsm = true;
	ui_status.registration = st.registration;
	ui_status.signal = st.signal;
	ui_status.limit = st.limit;
	memcpy(ui_status.operator, st.operator, sizeof(ui_status.operator));
	memcpy(ui_status.msisdn, st.msisdn, sizeof(ui_status.msisdn));
	_Static_assert(sizeof(ui_status.network) == FW89_NETWORK_NAME, "names");
	if (fw89_network_name(ui_status.network, ui_status.provider)) {
		snprintf(ui_status.network, sizeof(ui_status.network), "%s", st.operator);
		ui_status.provider[0] = '\0';
	}
	return true;
}

/* javad's output and state: payload-less, the app reads with the fw89/java.h calls. */
static void java_event(uint16_t type) {
	sdk_java_event(type);
	deliver_system(&(struct fw89_system_event){.type = FW89_SYSTEM_EVENT_JAVA});
}

/* Show the newest frame. On compact screens a full send takes about 15 ms. Allow an
   earlier next frame there, but leave the VM a longer turn after two close sends. */
#define JAVA_FRAME_MS 30

static lv_timer_t *java_late; /* a frame came too soon after the last one shown */
static uint32_t java_shown;
static uint32_t java_interval = JAVA_FRAME_MS;

static void java_show(void) {
	uint32_t now = ui_ms();
	java_interval = UI_DENSITY_COMPACT && now - java_shown >= JAVA_FRAME_MS ? 20 : JAVA_FRAME_MS;
	java_shown = now;
	java_event(JAVA_EVT_FRAME);
}

static void java_late_cb(lv_timer_t *lt) {
	(void)lt; /* it ran once: LVGL deletes it */
	java_late = NULL;
	java_show();
}

static void java_in(const struct bus_msg *m) {
	uint32_t since = ui_ms() - java_shown;
	if (m->h.type == JAVA_EVT_FRAME) {
		if (java_late)
			return;
		if (since < java_interval) {
			java_late = lv_timer_create(java_late_cb, java_interval - since, NULL);
			if (java_late) {
				lv_timer_set_repeat_count(java_late, 1);
				return;
			}
		}
		java_show();
		return;
	} else if (m->h.type == JAVA_EVT_STATE && java_late) {
		/* The app shows the last frame with the run's end. */
		lv_timer_delete(java_late);
		java_late = NULL;
		sdk_java_event(JAVA_EVT_FRAME);
	}
	java_event(m->h.type);
}

/* The mailbox has no room for a message that came, or has some again. */
static void mailbox_room(bool held) {
	if (held && !ui_status.message_full) {
		ui_notice_replace(ui_tr("messages.full"), ui_tr("messages.full_hint"));
		ui_ring_message();
	}
	ui_status.message_full = held;
	ui_status_bar_changed();
}

/* A class 0 message is only shown, a later one in its place. */
static void flash_message(void) {
	static uint32_t shown;
	struct fw89_sms m;
	if (fw89_sms_get_flash_message(&m) || m.id == shown)
		return;
	shown = m.id;
	char name[97], text[sizeof(name) + sizeof(m.text) + 2];
	bool known = fw89_contact_find_by_number(m.number, NULL, name, sizeof(name)) > 0;
	snprintf(text, sizeof(text), "%s\n%s",
	        known         ? name
	        : m.number[0] ? m.number
	                      : ui_tr("ui.call_anonymous"),
	        m.text);
	ui_power_lit();
	ui_notice_replace(ui_tr("messages.flash"), text);
	ui_ring_message();
}

static void messages_show(void) {
	fw89_app_start("messages", NULL);
}

static void failure_read(void) {
}

/* The messages that were sent and whose end isn't known here. One is sent at a time, but the next
 * can start before the event of the last one's end is handled, or be told first. */
enum { SENDING = 4 };
static uint32_t sending[SENDING];

void sdk_ui_sms_queued(uint32_t id) {
	static unsigned next;
	for (unsigned i = 0; i < SENDING; i++)
		if (sending[i] == id)
			return;
	sending[next++ % SENDING] = id;
}

/* A message that was sent and now has failed. One that failed before the phone started was never
 * queued. */
static void send_result(const struct fw89_sms *m) {
	if (m->state == FW89_SMS_SENDING) {
		sdk_ui_sms_queued(m->id);
		return;
	}
	unsigned i = 0;
	while (i < SENDING && sending[i] != m->id)
		i++;
	if (i == SENDING)
		return;
	sending[i] = 0;
	const fw89_screen *front = ui_front();
	bool listed = front->app && !strcmp(front->app->def->id, "messages") &&
	              !strcmp(front->def->id, "messages") && !ui_call_shown;
	if (m->state != FW89_SMS_FAILED || listed)
		return;
	char name[97];
	bool known = fw89_contact_find_by_number(m->number, NULL, name, sizeof(name)) > 0;
	ui_notice_keep(ui_tr("messages.failed"), known ? name : m->number, ui_tr("calls.show"),
	        messages_show, failure_read);
	ui_ring_message();
}

/* One notice of what waits in the network's mailboxes, as long as the network says so. */
static void mailboxes(void) {
	static const char *const kinds[] = {
	        "messages.voicemail", "messages.fax", "messages.email", "messages.other_waiting"};
	static unsigned told;
	uint8_t count[FW89_SMS_WAITING_KINDS];
	unsigned now = fw89_sms_get_mailbox_counts(count);
	bool waits = count[0] || count[1] || count[2] || count[3];
	if (waits != ui_status.voicemail) {
		ui_status.voicemail = waits;
		ui_status_bar_changed();
	}
	if (now == told)
		return;
	told = now;
	char text[256] = "";
	size_t n = 0;
	for (unsigned i = 0; i < FW89_SMS_WAITING_KINDS; i++) {
		if (!count[i] || n >= sizeof(text))
			continue;
		n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", n ? "\n" : "", ui_tr(kinds[i]));
		if (count[i] != 0xff && n < sizeof(text))
			n += (size_t)snprintf(text + n, sizeof(text) - n, ": %u", count[i]);
	}
	const char *title = ui_tr("messages.waiting");
	if (!n) {
		ui_notice_close(title);
		return;
	}
	ui_notice_replace(title, text);
	ui_ring_message();
}

void ui_sdk_bus_in(const struct bus_msg *m) {
	if (powerd_in(m))
		return;
	uint16_t block = m->h.type & 0xFF00;
	if (block == 0x0900) {
		if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_USSD) {
			uint32_t id;
			memcpy(&id, m->data, sizeof(id));
			ui_ussd_changed(id);
			return;
		}
		if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_SMS) {
			struct fw89_event ev = {.type = FW89_EVENT_SMS};
			memcpy(&ev.data.sms.id, m->data, sizeof(ev.data.sms.id));
			deliver(&ev);
			if (!ev.data.sms.id) {
				mailbox_room(fw89_sms_is_waiting_for_space());
				mailboxes();
				flash_message();
				return;
			}
			struct fw89_sms msg;
			int err = fw89_sms_get_by_id(ev.data.sms.id, &msg);
			if (!err)
				send_result(&msg);
			if (!err && msg.unread) {
				ui_message_new(true);
				char name[97], text[192];
				bool known = fw89_contact_find_by_number(msg.number, NULL, name, sizeof(name)) > 0 &&
				             !msg.sender_is_name;
				/* A sender without a name in the contacts: the number, or the name it sent. */
				snprintf(text, sizeof(text), "%s\n%s", ui_tr("messages.received"),
				        known           ? name
				        : msg.number[0] ? msg.number
				                        : ui_tr("ui.call_anonymous"));
				ui_toast_show(text, FW89_ICON_ENVELOPE_SIMPLE);
				ui_ring_message();
			}
			return;
		}
		if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_SMS_LOST) {
			ui_notice_replace(ui_tr("messages.lost"), ui_tr("messages.lost_hint"));
			ui_ring_message();
			return;
		}
		if (m->h.type == TELEPHONY_EVT_PIN || m->h.type == TELEPHONY_EVT_PUK ||
		    m->h.type == TELEPHONY_EVT_SIM_CODE) {
			telephony_in(m);
			return;
		}
#ifndef FW89_NO_PHONE
		if (m->h.type == TELEPHONY_EVT_NETWORK) {
			struct fw89_event ev = {.type = FW89_EVENT_NETWORK};

			ev.data.network.registration = ui_status.registration;
			ev.data.network.signal_bars = ui_status.signal;


			ui_network_event();
			deliver(&ev);
			return;
		}
#endif
		if (m->h.kind == BUS_K_EVENT && m->h.type == TELEPHONY_EVT_TIME) {
			struct telephony_time t;
			memcpy(&t, m->data, sizeof(t));
			ui_clock_network(&t);
			return;
		}
		if (m->h.type == TELEPHONY_EVT_CALL) {
			telephony_in(m);
			ui_status_changed();
			return;
		}
		bool pin = ui_status.registration == FW89_REG_PIN_REQUIRED;
		if (telephony_in(m)) {
			if (pin != (ui_status.registration == FW89_REG_PIN_REQUIRED))
				ui_status_changed();
			else if (m->h.type != TELEPHONY_EVT_CALL)
				ui_status_bar_changed();
			ui_sdk_status_events();
		}
		return;
	}
	if (m->h.type == TIMED_EVT_CLOCK) {
		ui_status_changed();
		return;
	}
	if (block == 0x0A00) {
		java_in(m);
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
	if (m->h.type == STORAGED_EVT_USB) {
		ui_usb_in(m);
		return;
	}
	if (m->h.type == STORAGED_EVT_FILES) {
		jars_check();
		return;
	}
	if (m->h.type == STORAGED_REQ_SPACE) {
		ui_space_in(m);
		return;
	}
	if (!card_in(m))
		return;
	ui_status_changed();
	ui_sdk_status_events();
}

/* The state at start: mediad restored the queue (without playing), audiod may play already. */
static void playback_start(void) {
	struct fw89_media_now_playing now;
	if (fw89_audio_query_playback(&play_now) != 0)
		memset(&play_now, 0, sizeof(play_now));
	if (fw89_media_query_now_playing(&now) == 0)
		media_now = now;
	if (sdk_port_bus())
		update_playing();
}

/* --- The phone's settings ------------------------------------------------------------------- */

enum {
	SYS_LANGUAGE = 1,
	SYS_CLOCK_24H = 2,
	SYS_TIMEZONE = 3,
	SYS_KEY_TONES = 4,
	SYS_KEY_CLICKS = 5,
	SYS_SLIDER_LOCK = 6,
	SYS_CPU_WIDGET = 7,
	SYS_CPU_MAX = 8,
	SYS_RAM_WIDGET = 9,
	SYS_CPU_TRIAL = 10,
	SYS_T9,
	SYS_T9_LEARN,
	SYS_THEME,
	SYS_ICONS, /* one for each enum fw89_icon_group */
	SYS_ICONS_LAST = SYS_ICONS + FW89_ICON_GROUPS - 1,
	SYS_TIME_AUTO,
	SYS_MESSAGE_NEW,
	SYS_SLIDER_SOUNDS,
	SYS_REGION,
	SYS_REGION_AWAY,
	SYS_SPACE_LOW,
	SYS_AUTO_ANSWER,
	SYS_MENU_3X3,
	SYS_BATTERY_PERCENT,
	SYS_SWITCHER_LIST,
	SYS_RUSSIAN_KEYCAPS,
};

#define KEY_TONES_DEFAULT 8

static const struct settings_key sys_keys[] = {
        SETTINGS_KEY_INT(SYS_LANGUAGE, "language", 0, 0, UI_LANG_COUNT - 1),
        SETTINGS_KEY_BOOL(SYS_CLOCK_24H, "clock_24h", 1),
        SETTINGS_KEY_INT(SYS_TIMEZONE, "timezone_min", 0, -720, 840),
        SETTINGS_KEY_INT(SYS_KEY_TONES, "key_tones", KEY_TONES_DEFAULT, 0, FW89_VOLUME_MAX),
        SETTINGS_KEY_BOOL(SYS_KEY_CLICKS, "key_clicks", 0),
        /* An older version's record is a bool: it doesn't fit, and the default holds. */
        SETTINGS_KEY_INT(SYS_SLIDER_LOCK, "slider_lock", FW89_SLIDER_LOCK_ON_IDLE_SCREEN,
                FW89_SLIDER_LOCK_NEVER, FW89_SLIDER_LOCK_ALWAYS),
        SETTINGS_KEY_BOOL(SYS_CPU_WIDGET, "cpu_widget", 0),
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
        SETTINGS_KEY_INT(SYS_CPU_MAX, "cpu_max_mhz", 104, 26, 208),
#elif defined(FW89_SGOLD_FULL)
        SETTINGS_KEY_INT(SYS_CPU_MAX, "cpu_max_mhz", 208, 26, 208),
#else
        SETTINGS_KEY_INT(SYS_CPU_MAX, "cpu_max_mhz", 208, 52, 208),
#endif
        SETTINGS_KEY_BOOL(SYS_RAM_WIDGET, "ram_widget", 0),
        /* Set while 208 MHz hasn't yet run TRIAL_MS since it was applied (cpu_apply()). */
        SETTINGS_KEY_BOOL(SYS_CPU_TRIAL, "cpu_208_trial", 0),
        SETTINGS_KEY_BOOL(SYS_T9, "t9", 0),
        SETTINGS_KEY_BOOL(SYS_T9_LEARN, "t9_learn", 1),
        SETTINGS_KEY_STR(SYS_THEME, "theme", "", UI_THEME_VARIANT_MAX), /* "ID/dark", "ID/light" */
        SETTINGS_KEY_STR(SYS_ICONS + FW89_ICONS_APPS, "icons_apps", "", FW89_ICON_PACK_ID_MAX),
        SETTINGS_KEY_STR(SYS_ICONS + FW89_ICONS_SYSTEM, "icons_system", "", FW89_ICON_PACK_ID_MAX),
        SETTINGS_KEY_STR(SYS_ICONS + FW89_ICONS_STATUS, "icons_status", "", FW89_ICON_PACK_ID_MAX),
        SETTINGS_KEY_BOOL(SYS_TIME_AUTO, "time_auto", 1),
        SETTINGS_KEY_BOOL(SYS_MESSAGE_NEW, "message_new", 0), /* the envelope, over a restart */
        SETTINGS_KEY_BOOL(SYS_SLIDER_SOUNDS, "slider_sounds", 0),
        SETTINGS_KEY_INT(SYS_REGION, "time_region", 0, 0, UINT8_MAX),
        SETTINGS_KEY_BOOL(SYS_REGION_AWAY, "time_region_away", 0),
        SETTINGS_KEY_BOOL(SYS_SPACE_LOW, "space_low", 0),
        SETTINGS_KEY_BOOL(SYS_AUTO_ANSWER, "auto_answer", 0),
        SETTINGS_KEY_INT(SYS_MENU_3X3, "menu_3x3", -1, -1, 1), /* -1 follows the panel */
        SETTINGS_KEY_INT(SYS_BATTERY_PERCENT, "battery_percent", FW89_BATTERY_PERCENT_INSIDE_ICON, FW89_BATTERY_PERCENT_HIDDEN,
                FW89_BATTERY_PERCENT_INSIDE_ICON),
        SETTINGS_KEY_INT(SYS_SWITCHER_LIST, "switcher_list", -1, -1, 1), /* the same */
        SETTINGS_KEY_INT(SYS_RUSSIAN_KEYCAPS, "russian_keycaps", -1, -1, 1), /* -1: as the image says */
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
	if (!sys && (create || access(FW89_VAR_SETTINGS "/system", F_OK) == 0))
		sys = settings_open(&sys_ns, FW89_VAR_SETTINGS, sdk_port_bus());
	return sys;
}

static int32_t sys_int(uint16_t key) {
	if (!sys_open(false))
		return sys_keys[key - 1].def;
	return sys_keys[key - 1].type == SETTINGS_BOOL ? settings_get_bool(sys, key)
	                                               : settings_get_int(sys, key);
}

static int sys_store(uint16_t key, int32_t value) {
	if (!sys_open(true))
		return -errno;
	return sys_keys[key - 1].type == SETTINGS_BOOL ? settings_set_bool(sys, key, value)
	                                               : settings_set_int(sys, key, value);
}

static int zone_store(const struct ui_zone *z) {
	int ret = sys_store(SYS_TIMEZONE, z->min);
	if (ret >= 0)
		ret = sys_store(SYS_REGION, z->region);
	return ret < 0 ? ret : sys_store(SYS_REGION_AWAY, z->away);
}

static int zone_set(struct ui_zone z) {
	zone_follow(&z, ui_utc_min());
	int ret = zone_store(&z);
	if (ret < 0)
		return ret;
	bool moved = ui_status.zone.min != z.min;
	ui_status.zone = z;
	file_zone_set(&z);
	if (moved)
		ui_clock_zone_changed();
	ui_status_changed();
	return 0;
}

void ui_message_new(bool on) {
	if (ui_status.message == on)
		return;
	ui_status.message = on;
	ui_status_bar_changed();
	if (!UI_SHELL_ONLY)
		sys_store(SYS_MESSAGE_NEW, on);
}

/* In RAM too: the full disk may not take the setting. */
static int8_t space_low = -1;

bool ui_space_low(void) {
	if (space_low < 0)
		space_low = (int8_t)sys_int(SYS_SPACE_LOW);
	return space_low;
}

void ui_space_low_set(bool low) {
	space_low = low;
	sys_store(SYS_SPACE_LOW, low);
}

int ui_theme_store(const char *variant) {
	return sys_open(true) ? settings_set_str(sys, SYS_THEME, variant) : -errno;
}

int ui_icons_store(enum fw89_icon_group group, const char *id) {
	return sys_open(true) ? settings_set_str(sys, SYS_ICONS + (int)group, id) : -errno;
}

void ui_setting_event(int id) {
	if (id == FW89_SYSTEM_SETTING_LANGUAGE)
		ui_sdk_notify(FW89_EVENT_LAUNCHABLES);
	if (id == FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES || id == FW89_SYSTEM_SETTING_TIME_REGION)
		ui_sdk_notify(FW89_EVENT_CLOCK | FW89_EVENT_SCHEDULE);
	struct fw89_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = FW89_EVENT_SYSTEM_SETTING;
	ev.data.system_setting.id = id;
	deliver(&ev);
}

/* mediad's legacy encoding: 0 or 1 sets it, MEDIAD_LEGACY_GET reads it. */
static int legacy_call(uint8_t value, int32_t *out) {
	struct mediad_msg req, reply;
	memset(&req, 0, sizeof(req));
	req.u.item.flag = value;
	int ret = sdk_media_call(MEDIAD_REQ_LEGACY, &req, &reply);
	if (ret == 0 && out)
		*out = reply.u.item.flag;
	return ret;
}

static bool speed_held; /* fw89_system_speed_held() */
#if defined(FW89_SGOLD_FULL)
/* 208 MHz is outside the PMB8875's rating (doc/hw/sgold-s66-clocks.md "208 MHz"): a phone that
   stops within TRIAL_MS of applying it starts the next time at 104 MHz, the cap set back, instead
   of stopping again. */
#define TRIAL_MS 30000
static lv_timer_t *trial_timer;
static uint32_t trial_left, trial_from; /* ms of 208 MHz still to run, and the tick they count from */

static void trial_run(uint32_t left) {
	trial_left = left;
	trial_from = lv_tick_get();
	lv_timer_set_period(trial_timer, left);
	lv_timer_reset(trial_timer);
	lv_timer_resume(trial_timer);
}

/* A dark screen puts the clock to 104 MHz (cpu_screen_dark()): that time doesn't count, and a stop
   in it isn't the trial's. */
static void trial_clock(void) {
	if (!trial_timer)
		return;
	struct cpu_stats s;
	cpu_stats(&s);
	bool waits = lv_timer_get_paused(trial_timer);
	if (s.max == CPU_LEVEL_208M && waits) {
		sys_store(SYS_CPU_TRIAL, 1);
		trial_run(trial_left);
	} else if (s.max != CPU_LEVEL_208M && !waits) {
		uint32_t ran = lv_tick_elaps(trial_from);
		trial_left = ran < trial_left ? trial_left - ran : 1;
		lv_timer_pause(trial_timer);
		sys_store(SYS_CPU_TRIAL, 0);
	}
}

static void trial_done(lv_timer_t *t) {
	trial_clock();
	if (lv_timer_get_paused(t))
		return;
	lv_timer_delete(t);
	trial_timer = NULL;
	if (sys_store(SYS_CPU_TRIAL, 0) == 0)
		printf("cpu: 208 MHz ran %d s, kept\n", TRIAL_MS / 1000);
}

/* A switch-off or a restart that was asked for is no crash at 208 MHz. */
static void trial_leave(void) {
	if (!trial_timer)
		return;
	lv_timer_delete(trial_timer);
	trial_timer = NULL;
	sys_store(SYS_CPU_TRIAL, 0);
}

/* 208 MHz at a start needs a mark that outlives a crash, or a phone that can't run it would stop
   at every start. */
static bool trial_kept(void) {
#ifndef FW89_RAMBOOT
	if (fw89_storage_state() == FW89_STORAGE_RAM)
		return false;
#endif
	int ret = sys_store(SYS_CPU_TRIAL, 1);
	speed_held = ret == -ENOSPC;
	/* lib/settings reports a value it couldn't write to a read-only /data as stored. */
	struct statfs st;
	return ret == 0 && statfs(FW89_VAR_SETTINGS, &st) == 0 && st.f_fsid.val[1] != 1;
}

static int cpu_apply(enum cpu_level cap) {
	if (trial_timer) {
		lv_timer_delete(trial_timer);
		trial_timer = NULL;
	}
	if (cap != CPU_LEVEL_208M) {
		if (sys_int(SYS_CPU_TRIAL))
			sys_store(SYS_CPU_TRIAL, 0);
		return cpu_max_set(cap);
	}
	/* Without a settings file the cap isn't kept either, so there is no next start to protect. */
	sys_store(SYS_CPU_TRIAL, 1);
	int ret = cpu_max_set(cap);
	if (ret < 0) {
		sys_store(SYS_CPU_TRIAL, 0);
	} else {
		trial_timer = lv_timer_create(trial_done, TRIAL_MS, NULL);
		trial_run(TRIAL_MS);
	}
	return ret;
}
#else
#define cpu_apply cpu_max_set
static void trial_leave(void) {}
static void trial_clock(void) {}
#endif

/* The running clock's cap (D65) in MHz, as Settings offers it: CPU_LEVELS for another value. */
static enum cpu_level cpu_cap(int32_t mhz) {
	switch (mhz) {
#if defined(FW89_SGOLD_FULL)
		case 26:
			return CPU_LEVEL_26M;
		case 208:
			return CPU_LEVEL_208M;
#else
		case 208:
			return CPU_LEVEL_208M;
#endif
		case 104:
			return CPU_LEVEL_104M;
		case 52:
			return CPU_LEVEL_52M;
		default:
			return CPU_LEVELS;
	}
}

static int32_t cpu_cap_mhz(enum cpu_level level) {
#if defined(FW89_SGOLD_FULL)
	return level == CPU_LEVEL_26M ? 26 : level == CPU_LEVEL_52M ? 52 : level == CPU_LEVEL_208M ? 208 : 104;
#else
	return level == CPU_LEVEL_104M ? 104 : level == CPU_LEVEL_52M ? 52 : 208;
#endif
}

int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	switch (id) {
		case FW89_SYSTEM_SETTING_T9:
			*value = sys_int(SYS_T9);
			return 0;
		case FW89_SYSTEM_SETTING_T9_LEARNING:
			*value = sys_int(SYS_T9_LEARN);
			return 0;
		case FW89_SYSTEM_SETTING_LOGGING:
			*value = platform_log_enabled();
			return 0;
		case FW89_SYSTEM_SETTING_LANGUAGE:
			*value = ui_lang_get();
			return 0;
		case FW89_SYSTEM_SETTING_CLOCK_24H:
			*value = ui_status.h24;
			return 0;
		case FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES:
			*value = ui_zone_offset(ui_utc_min());
			return 0;
		case FW89_SYSTEM_SETTING_TIME_REGION:
			*value = zone_by_region(&ui_status.zone) ? ui_status.zone.region : 0;
			return 0;
		case FW89_SYSTEM_SETTING_AUTOMATIC_TIME:
			*value = sys_int(SYS_TIME_AUTO);
			return 0;
		case FW89_SYSTEM_SETTING_VOLUME:
			*value = (int32_t)fw89_audio_volume();
			return 0;
		case FW89_SYSTEM_SETTING_KEY_TONE_VOLUME:
			*value = sys_int(SYS_KEY_TONES);
			return 0;
		case FW89_SYSTEM_SETTING_KEY_CLICKS:
			*value = sys_int(SYS_KEY_CLICKS);
			return 0;
		case FW89_SYSTEM_SETTING_SLIDER_LOCK:
		case FW89_SYSTEM_SETTING_SLIDER_SOUNDS:
			if (!ui_has_slider())
				return -ENOSYS;
			*value = sys_int(id == FW89_SYSTEM_SETTING_SLIDER_LOCK ? SYS_SLIDER_LOCK : SYS_SLIDER_SOUNDS);
			return 0;
		case FW89_SYSTEM_SETTING_AUTO_ANSWER:
			*value = sys_int(SYS_AUTO_ANSWER);
			return 0;
		case FW89_SYSTEM_SETTING_MENU_THREE_ROWS:
			*value = sys_int(SYS_MENU_3X3);
			if (*value < 0)
				*value = UI_SQUARE;
			return 0;
		case FW89_SYSTEM_SETTING_SWITCHER_LIST:
			*value = sys_int(SYS_SWITCHER_LIST);
			if (*value < 0)
				*value = UI_DENSITY_COMPACT;
			return 0;
		case FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS:
			if (!input_has_letters())
				return -ENOSYS;
			*value = input_letters_ru();
			return 0;
		case FW89_SYSTEM_SETTING_MEMORY_WIDGET:
			*value = ui_status.ram;
			return 0;
		case FW89_SYSTEM_SETTING_BATTERY_PERCENT:
			*value = ui_status.battery_percent;
			return 0;
		case FW89_SYSTEM_SETTING_CPU_WIDGET:
			*value = ui_status.cpu;
			return 0;
		case FW89_SYSTEM_SETTING_CPU_MAX_MHZ:
			*value = cpu_cap_mhz(cpu_max());
			return 0;
		case FW89_SYSTEM_SETTING_EQUALIZER: {
			struct fw89_playback pb;
			int ret = fw89_audio_query_playback(&pb);
			if (ret == 0)
				*value = pb.equalizer;
			return ret;
		}
		case FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG: {
			struct audiod_status st;
			int ret = sdk_audio_call(AUDIOD_REQ_STATUS, NULL, 0, &st);
			if (ret == 0)
				*value = (st.flags & AUDIOD_FLAG_PAUSE_ON_UNPLUG) != 0;
			return ret;
		}
		case FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING:
			return legacy_call(MEDIAD_LEGACY_GET, value);
		case FW89_SYSTEM_SETTING_BRIGHTNESS:
		case FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS:
		case FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS: {
			struct powerd_req req = {.id = sys_power_id(id)};
			int ret = sdk_powerd_call(POWERD_REQ_GET, &req);
			if (ret == 0)
				*value = req.value;
			return ret;
		}
		default:
			return -ENOSYS;
	}
}

static bool is_bool(int32_t value) {
	return value == 0 || value == 1;
}

int fw89_system_setting_set(enum fw89_system_setting id, int32_t value) {
	int ret = 0;
	switch (id) {
		case FW89_SYSTEM_SETTING_T9:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_T9, value);
			break;
		case FW89_SYSTEM_SETTING_T9_LEARNING:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_T9_LEARN, value);
			break;
		case FW89_SYSTEM_SETTING_LANGUAGE:
			if (value < 0 || value >= UI_LANG_COUNT)
				return -ERANGE;
			ret = sys_store(SYS_LANGUAGE, value);
			if (ret < 0)
				return ret;
			ui_lang_set((enum ui_lang)value);
			ui_rebuild_all();
			break;
		case FW89_SYSTEM_SETTING_CLOCK_24H:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_CLOCK_24H, value);
			if (ret < 0)
				return ret;
			ui_status.h24 = value;
			ui_status_changed();
			break;
		case FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES:
			if (value < -720 || value > 840)
				return -ERANGE;
			ret = zone_set((struct ui_zone){.min = (int16_t)value});
			ui_setting_event(FW89_SYSTEM_SETTING_TIME_REGION);
			break;
		case FW89_SYSTEM_SETTING_TIME_REGION:
			if (value < 0 || value > (int32_t)zones_count())
				return -ERANGE;
			ret = zone_set((struct ui_zone){
			        .min = (int16_t)ui_zone_offset(ui_utc_min()), .region = (uint8_t)value});
			if (ret >= 0 && value)
				ui_clock_region_chosen();
			ui_setting_event(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES);
			break;
		case FW89_SYSTEM_SETTING_AUTOMATIC_TIME:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_TIME_AUTO, value);
			if (ret >= 0 && value)
				ui_clock_auto_on();
			break;
		case FW89_SYSTEM_SETTING_VOLUME:
			ret = fw89_audio_set_volume((unsigned)value);
			break;
		case FW89_SYSTEM_SETTING_KEY_TONE_VOLUME:
			if (value < 0 || value > FW89_VOLUME_MAX)
				return -ERANGE;
			ret = sys_store(SYS_KEY_TONES, value);
			if (ret < 0)
				return ret;
			sdk_audio_set_tones((unsigned)value);
			break;
		case FW89_SYSTEM_SETTING_KEY_CLICKS:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_KEY_CLICKS, value);
			if (ret < 0)
				return ret;
			key_clicks = value;
			break;
		case FW89_SYSTEM_SETTING_SLIDER_LOCK:
		case FW89_SYSTEM_SETTING_SLIDER_SOUNDS:
			if (!ui_has_slider())
				return -ENOSYS;
			if (id == FW89_SYSTEM_SETTING_SLIDER_LOCK
			                ? value < FW89_SLIDER_LOCK_NEVER || value > FW89_SLIDER_LOCK_ALWAYS
			                : !is_bool(value))
				return -ERANGE;
			ret = sys_store(id == FW89_SYSTEM_SETTING_SLIDER_LOCK ? SYS_SLIDER_LOCK : SYS_SLIDER_SOUNDS, value);
			break;
		case FW89_SYSTEM_SETTING_AUTO_ANSWER:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_AUTO_ANSWER, value);
			break;
		case FW89_SYSTEM_SETTING_LOGGING:
			if (!is_bool(value))
				return -ERANGE;
			ret = platform_log_set(value);
			break;
		case FW89_SYSTEM_SETTING_MENU_THREE_ROWS:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_MENU_3X3, value == UI_SQUARE ? -1 : value);
			break;
		case FW89_SYSTEM_SETTING_BATTERY_PERCENT:
			if (value < FW89_BATTERY_PERCENT_HIDDEN || value > FW89_BATTERY_PERCENT_INSIDE_ICON)
				return -ERANGE;
			ret = sys_store(SYS_BATTERY_PERCENT, value);
			if (ret < 0)
				return ret;
			ui_status.battery_percent = (uint8_t)value;
			ui_status_changed();
			break;
		case FW89_SYSTEM_SETTING_SWITCHER_LIST:
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_SWITCHER_LIST, value == UI_DENSITY_COMPACT ? -1 : value);
			break;
		case FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS:
			if (!input_has_letters())
				return -ENOSYS;
			if (!is_bool(value))
				return -ERANGE;
			ret = sys_store(SYS_RUSSIAN_KEYCAPS, value);
			if (ret < 0)
				return ret;
			input_letters_set_ru(value);
			break;
		case FW89_SYSTEM_SETTING_CPU_WIDGET:
		case FW89_SYSTEM_SETTING_MEMORY_WIDGET: {
			if (!is_bool(value))
				return -ERANGE;
			bool cpu = id == FW89_SYSTEM_SETTING_CPU_WIDGET;
			bool *flag = cpu ? &ui_status.cpu : &ui_status.ram;
			ret = sys_store(cpu ? SYS_CPU_WIDGET : SYS_RAM_WIDGET, value);
			if (ret < 0)
				return ret;
			if (*flag != (bool)value) {
				*flag = value;
				ui_status_changed();
			}
			break;
		}
		case FW89_SYSTEM_SETTING_CPU_MAX_MHZ: {
			enum cpu_level cap = cpu_cap(value);
			if (cap == CPU_LEVELS)
				return -ERANGE;
			int32_t was = sys_int(SYS_CPU_MAX);
			ret = sys_store(SYS_CPU_MAX, value);
			if (ret < 0)
				return ret;
			ret = cpu_apply(cap);
			if (ret < 0) {
				sys_store(SYS_CPU_MAX, was);
				return ret;
			}
			speed_held = false;
			break;
		}
		case FW89_SYSTEM_SETTING_EQUALIZER:
			if (value < 0 || value >= FW89_EQUALIZER_COUNT)
				return -ERANGE;
			ret = fw89_audio_set_equalizer(value);
			break;
		case FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG: {
			if (!is_bool(value))
				return -ERANGE;
			struct audiod_msg m = {.u.options.pause_on_unplug = (uint8_t)value};
			ret = sdk_audio_call(AUDIOD_REQ_OPTIONS, &m, sizeof(m.u.options), NULL);
			break;
		}
		case FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING:
			if (!is_bool(value))
				return -ERANGE;
			ret = legacy_call((uint8_t)value, NULL);
			break;
		case FW89_SYSTEM_SETTING_BRIGHTNESS:
		case FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS:
		case FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS: {
			struct powerd_req req = {.id = sys_power_id(id), .value = value};
			ret = sdk_powerd_call(POWERD_REQ_SET, &req);
			break;
		}
		default:
			return -ENOSYS;
	}
	if (ret >= 0)
		ui_setting_event(id);
	return ret;
}

void ui_zone_network(int min, int64_t utc_min) {
	struct ui_zone z = ui_status.zone;
	zone_network(&z, min, utc_min);
	if (z.min == ui_status.zone.min && z.away == ui_status.zone.away)
		return;
	printf("clock: zone %d by the network%s\n", min, z.away ? ", not its region's" : "");
	zone_set(z);
	ui_setting_event(FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES);
	ui_setting_event(FW89_SYSTEM_SETTING_TIME_REGION);
}

bool fw89_system_speed_held(void) {
	return speed_held;
}

int fw89_system_setting_reset_all(void) {
	const int32_t power_default = POWERD_VALUE_DEFAULT;
	const struct {
		int id;
		int32_t value;
	} defaults[] = {
	        {FW89_SYSTEM_SETTING_CLOCK_24H, sys_keys[SYS_CLOCK_24H - 1].def},
	        {FW89_SYSTEM_SETTING_AUTOMATIC_TIME, sys_keys[SYS_TIME_AUTO - 1].def},
	        {FW89_SYSTEM_SETTING_VOLUME, (int32_t)sdk_audio_volume_from(AUDIOD_VOLUME_DEFAULT)},
	        {FW89_SYSTEM_SETTING_KEY_TONE_VOLUME, sys_keys[SYS_KEY_TONES - 1].def},
	        {FW89_SYSTEM_SETTING_KEY_CLICKS, sys_keys[SYS_KEY_CLICKS - 1].def},
	        {FW89_SYSTEM_SETTING_SLIDER_LOCK, sys_keys[SYS_SLIDER_LOCK - 1].def},
	        {FW89_SYSTEM_SETTING_SLIDER_SOUNDS, sys_keys[SYS_SLIDER_SOUNDS - 1].def},
	        {FW89_SYSTEM_SETTING_AUTO_ANSWER, sys_keys[SYS_AUTO_ANSWER - 1].def},
	        {FW89_SYSTEM_SETTING_CPU_WIDGET, sys_keys[SYS_CPU_WIDGET - 1].def},
	        {FW89_SYSTEM_SETTING_MENU_THREE_ROWS, UI_SQUARE},
	        {FW89_SYSTEM_SETTING_SWITCHER_LIST, UI_DENSITY_COMPACT},
	        {FW89_SYSTEM_SETTING_MEMORY_WIDGET, sys_keys[SYS_RAM_WIDGET - 1].def},
	        {FW89_SYSTEM_SETTING_BATTERY_PERCENT, sys_keys[SYS_BATTERY_PERCENT - 1].def},
	        {FW89_SYSTEM_SETTING_T9, sys_keys[SYS_T9 - 1].def},
	        {FW89_SYSTEM_SETTING_T9_LEARNING, sys_keys[SYS_T9_LEARN - 1].def},
	        {FW89_SYSTEM_SETTING_CPU_MAX_MHZ, sys_keys[SYS_CPU_MAX - 1].def},
	        {FW89_SYSTEM_SETTING_EQUALIZER, AUDIOD_EQ_FLAT},
	        {FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG, AUDIOD_PAUSE_ON_UNPLUG_DEFAULT},
	        {FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING, 0},
	        {FW89_SYSTEM_SETTING_BRIGHTNESS, power_default},
	        {FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS, power_default},
	        {FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS, power_default},
	        {FW89_SYSTEM_SETTING_LOGGING, 1},
	        {FW89_SYSTEM_SETTING_LANGUAGE, sys_keys[SYS_LANGUAGE - 1].def},
	};
	int first = 0;
	for (unsigned i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
		int ret = fw89_system_setting_set(defaults[i].id, defaults[i].value);
		if (ret < 0 && ret != -ENOSYS && !first)
			first = ret;
	}
	const int places[] = {fw89_places_reset(), speed_reset(), fw89_keys_reset(), ui_idle_reset()};
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++)
		if (places[i] < 0 && !first)
			first = places[i];
	char variant[UI_THEME_VARIANT_MAX];
	if (sys_open(false) && settings_get_str(sys, SYS_THEME, variant, sizeof(variant))) {
		int ret = fw89_theme_reset();
		if (ret < 0 && !first)
			first = ret;
	}
	int icons = fw89_icon_pack_reset();
	if (icons < 0 && !first)
		first = icons;
	int call = sdk_audio_call_volume_reset();
	if (call < 0 && !first)
		first = call;
	if (fw89_font_reset() < 0 && !first)
		first = -EIO;
	int shots = fw89_screenshot_set_folder(NULL);
	if (shots < 0 && !first)
		first = shots;
	int launcher = *fw89_launcher_selected() ? fw89_launcher_select("") : 0;
	if (launcher < 0 && !first)
		first = launcher;
	int ret = ui_sounds_reset();
	return first ? first : ret;
}

bool fw89_device_has_card_slot(void) {
	struct platform_board_device dev;
	platform_board_device(&dev);
	return dev.has_card;
}

struct log_tail {
	char *buf;
	size_t cap, len;
};

/* Keeps the newest cap - 1 bytes handed out. */
static void log_tail_emit(const char *text, size_t n, void *ctx) {
	struct log_tail *t = ctx;
	size_t room = t->cap - 1;
	if (n >= room) {
		memcpy(t->buf, text + n - room, room);
		t->len = room;
		return;
	}
	if (t->len + n > room) {
		size_t drop = t->len + n - room;
		memmove(t->buf, t->buf + drop, t->len - drop);
		t->len -= drop;
	}
	memcpy(t->buf + t->len, text, n);
	t->len += n;
}

size_t fw89_system_log_read(char *buf, size_t cap) {
	struct log_tail t = {buf, cap, 0};
	if (!buf || cap < 2)
		return 0;
	if (platform_log_text(log_tail_emit, &t) < 0)
		t.len = 0;
	buf[t.len] = 0;
	/* A tail cut mid-line starts at the next whole one. */
	if (t.len == cap - 1) {
		char *nl = memchr(buf, '\n', t.len);
		if (nl) {
			t.len -= (size_t)(nl + 1 - buf);
			memmove(buf, nl + 1, t.len + 1);
		}
	}
	return t.len;
}

int fw89_exit_log_get_ids(uint32_t *ids, unsigned max) {
	return ids ? platform_exit_newest(ids, max) : -EINVAL;
}

int fw89_exit_log_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size) {
	if ((name && !name_size) || (text && !text_size))
		return -EINVAL;
	return platform_exit_read(id, time, name, name_size, text, text_size);
}

unsigned fw89_drive_count_interrupted_formats(void) {
	const char *points[FW89_STORAGE_CUT_MAX];
	return fw89_storage_cut(points, FW89_STORAGE_CUT_MAX);
}

static struct platform_board_device board_device(void) {
	struct platform_board_device dev;
	platform_board_device(&dev);
	return dev;
}

const char *fw89_device_model(void) {
	return board_device().model;
}

const char *fw89_device_chip(void) {
	return board_device().chip;
}

unsigned fw89_device_hardware_id(void) {
	return board_device().hardware_id;
}

bool fw89_device_has_slider(void) {
	return board_device().slider;
}

const char *fw89_build_version(void) {
	return fw89_build_commit();
}

const char *fw89_build_commit(void) {
	return ui_test.build_fixed ? "0000000" : ui_build_commit;
}

const char *fw89_build_date(void) {
	return ui_test.build_fixed ? "2026-12-06" : ui_build_date;
}

void fw89_device_get_imei(char *buf, size_t len) {
	char imei[16];
	bool ok = platform_imei(imei) == PLATFORM_IMEI_OK;
	snprintf(buf, len, "%s", ok ? imei : "");
}

void fw89_device_get_imei_source(char *buf, size_t len) {
	char imei[16];
	enum platform_imei_source from;
	bool ok = platform_imei_from(imei, &from) == PLATFORM_IMEI_OK;
	snprintf(buf, len, "%s", ok ? platform_imei_source_name(from) : "");
}

/* fw89 sys [reset]: every phone setting as fw89_system_setting_get gives it ("-" for none), or the reset. */
int ui_sys_command(int argc, char *argv[]) {
	static const char *const names[] = {
	        [FW89_SYSTEM_SETTING_LANGUAGE] = "language",
	        [FW89_SYSTEM_SETTING_CLOCK_24H] = "clock_24h",
	        [FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES] = "timezone_min",
	        [FW89_SYSTEM_SETTING_VOLUME] = "volume",
	        [FW89_SYSTEM_SETTING_KEY_TONE_VOLUME] = "key_tones",
	        [FW89_SYSTEM_SETTING_EQUALIZER] = "eq",
	        [FW89_SYSTEM_SETTING_PAUSE_ON_UNPLUG] = "pause_on_unplug",
	        [FW89_SYSTEM_SETTING_BRIGHTNESS] = "brightness",
	        [FW89_SYSTEM_SETTING_BACKLIGHT_SECONDS] = "backlight_s",
	        [FW89_SYSTEM_SETTING_AUTO_LOCK_SECONDS] = "autolock_s",
	        [FW89_SYSTEM_SETTING_LEGACY_TAG_ENCODING] = "legacy_cp1251",
	        [FW89_SYSTEM_SETTING_KEY_CLICKS] = "key_clicks",
	        [FW89_SYSTEM_SETTING_SLIDER_LOCK] = "slider_lock",
	        [FW89_SYSTEM_SETTING_CPU_WIDGET] = "cpu_widget",
	        [FW89_SYSTEM_SETTING_CPU_MAX_MHZ] = "cpu_max_mhz",
	        [FW89_SYSTEM_SETTING_MEMORY_WIDGET] = "ram_widget",
	        [FW89_SYSTEM_SETTING_T9] = "t9",
	        [FW89_SYSTEM_SETTING_T9_LEARNING] = "t9_learn",
	        [FW89_SYSTEM_SETTING_LOGGING] = "logging",
	        [FW89_SYSTEM_SETTING_AUTOMATIC_TIME] = "time_auto",
	        [FW89_SYSTEM_SETTING_SLIDER_SOUNDS] = "slider_sounds",
	        [FW89_SYSTEM_SETTING_TIME_REGION] = "time_region",
	        [FW89_SYSTEM_SETTING_AUTO_ANSWER] = "auto_answer",
	        [FW89_SYSTEM_SETTING_MENU_THREE_ROWS] = "menu_3x3",
	        [FW89_SYSTEM_SETTING_BATTERY_PERCENT] = "battery_percent",
	        [FW89_SYSTEM_SETTING_SWITCHER_LIST] = "switcher_list",
	        [FW89_SYSTEM_SETTING_RUSSIAN_KEYCAPS] = "russian_keycaps",
	};
	if (argc == 2 && !strcmp(argv[1], "reset")) {
		int ret = fw89_system_setting_reset_all();
		if (ret < 0) {
			printf("sys: FAIL %d\n", ret);
			return -1;
		}
		printf("sys: OK\n");
		return 0;
	}
	if (argc != 1) {
		printf("sys: FAIL usage: sys [reset]\n");
		return -1;
	}
	/* One printf for the whole line, so that other threads' console lines don't land inside it. */
	char line[512];
	size_t n = (size_t)snprintf(line, sizeof(line), "sys:");
	for (int id = 1; id < (int)(sizeof(names) / sizeof(names[0])) && n < sizeof(line); id++) {
		int32_t v;
		if (!names[id])
			continue;
		if (fw89_system_setting_get(id, &v) == 0)
			n += (size_t)snprintf(line + n, sizeof(line) - n, " %s=%ld", names[id], (long)v);
		else
			n += (size_t)snprintf(line + n, sizeof(line) - n, " %s=-", names[id]);
	}
	printf("%s\nsys: OK\n", line);
	return 0;
}

void ui_sdk_start(struct bus *bus) {
	sdk_port_init(bus);
	if (bus && !UI_SHELL_ONLY)
		clean_downloads(FW89_FOLDER_PHONE);
	if (!UI_SHELL_ONLY && bus) {
		checkpoint_ms = ui_ms();
		history_enabled = true;
		if (battery_restore(&history, HISTORY_FILE, time(NULL), checkpoint_ms)) {
#if FW89_DIAGNOSTICS
			printf("ui: battery history restored %u samples\n", history.data.count);
#endif
		}
	}
	if (bus) {
		struct bus_msg reply;
		if (bus_call(bus, BUS_EP_STORAGED, STORAGED_REQ_STATUS, NULL, 0, &reply, 2000) >= 0 &&
		        reply.h.status == 0)
			card_in(&reply);
		if (!UI_SHELL_ONLY)
			jars_check();
		if (bus_call(bus, BUS_EP_POWERD, POWERD_REQ_STATUS, NULL, 0, &reply, 2000) >=
		                (int)sizeof(struct powerd_status) &&
		        reply.h.status == 0) {
			struct powerd_status st;
			memcpy(&st, reply.data, sizeof(st));
			ui_power.charge_mode = st.mode == POWERD_MODE_CHARGE;
			ui_power.alarm_mode = st.mode == POWERD_MODE_ALARM;
			ui_power.dark = st.screen.state == POWERD_SCREEN_OFF;
			battery_in(&st.battery, false);
			/* An alert powerd sent before the UI was up: shown after the boot screen. */
			if (st.battery.alert != POWERD_ALERT_NONE && !st.battery.charging) {
				ui_power.pending_alert = st.battery.alert;
				ui_power.pending_value = st.battery.alert == POWERD_ALERT_EMPTY
				                                 ? POWERD_EMPTY_COUNTDOWN_S
				                                 : st.battery.percent;
			}
		} else if (!ui_power.batt_override) {
			/* A phone whose battery powerd can't read. */
			ui_status.battery = FW89_BATTERY_UNKNOWN;
		}
	}
	/* The default cap without a settings file, so that the log has the clock from the start
	   ("cpu: run=..."). * held at power-on: 104 MHz for this boot, the saved cap kept. */
	enum cpu_level cap = cpu_cap(sys_keys[SYS_CPU_MAX - 1].def);
	uint8_t region;
	int8_t quarters;
	struct ui_zone stock;
	/* FW89's first start: no settings yet. */
	if (!sys_open(false) && errno == ENOENT && !ui_port_stock_zone(&region, &quarters) &&
	        stock_zone(region, quarters, &stock)) {
		zone_follow(&stock, ui_utc_min());
		ui_status.zone = stock;
		int err = zone_store(&stock);
		printf("clock: the stock's time zone %u, %s, taken over: %d\n", region,
		        stock.region ? zones_id(stock.region) : "an offset", err);
	}
	if (sys_open(false)) {
		ui_lang_set((enum ui_lang)settings_get_int(sys, SYS_LANGUAGE));
		ui_status.h24 = settings_get_bool(sys, SYS_CLOCK_24H);
		ui_status.message = settings_get_bool(sys, SYS_MESSAGE_NEW);
		ui_status.zone = (struct ui_zone){.min = (int16_t)settings_get_int(sys, SYS_TIMEZONE),
		        .region = (uint8_t)settings_get_int(sys, SYS_REGION),
		        .away = settings_get_bool(sys, SYS_REGION_AWAY)};
		if (ui_status.zone.region > zones_count())
			ui_status.zone.region = 0; /* a newer firmware's */
		zone_follow(&ui_status.zone, time(NULL) / 60);
		ui_status.cpu = settings_get_bool(sys, SYS_CPU_WIDGET);
		ui_status.ram = settings_get_bool(sys, SYS_RAM_WIDGET);
		ui_status.battery_percent = (uint8_t)settings_get_int(sys, SYS_BATTERY_PERCENT);
		cap = cpu_cap(settings_get_int(sys, SYS_CPU_MAX));
		char variant[UI_THEME_VARIANT_MAX];
		if (settings_get_str(sys, SYS_THEME, variant, sizeof(variant)))
			ui_theme_load(variant);
		for (int g = 0; g < FW89_ICON_GROUPS; g++) {
			char id[FW89_ICON_PACK_ID_MAX];
			if (settings_get_str(sys, SYS_ICONS + g, id, sizeof(id)))
				ui_icons_load((enum fw89_icon_group)g, id);
		}
	}
	file_zone_set(&ui_status.zone);
	if (input_held_at_start(FW89_KEY_CODE_STAR)) { /* the key codes are enum fw89_key */
		printf("cpu: * held at power-on, 104 MHz this boot\n");
		cap = CPU_LEVEL_104M;
	}
#if defined(FW89_SGOLD_FULL)
	if (cap == CPU_LEVEL_208M && sys_int(SYS_CPU_TRIAL)) {
		printf("cpu: 208 MHz stopped within %d s last time, 104 MHz; Settings > Processor to "
		       "try again\n",
		        TRIAL_MS / 1000);
		cap = CPU_LEVEL_104M;
		sys_store(SYS_CPU_MAX, 104);
		sys_store(SYS_CPU_TRIAL, 0);
	}
	if (cap == CPU_LEVEL_208M && !trial_kept()) {
		printf("cpu: no lasting settings, 104 MHz\n");
		cap = CPU_LEVEL_104M;
	}
#endif
	if (cap != CPU_LEVELS)
		cpu_apply(cap);
	sdk_audio_set_tones((unsigned)sys_int(SYS_KEY_TONES));
	key_clicks = sys_int(SYS_KEY_CLICKS);
	if (input_has_letters() && sys_int(SYS_RUSSIAN_KEYCAPS) >= 0)
		input_letters_set_ru(sys_int(SYS_RUSSIAN_KEYCAPS));
	ui_wallpaper_load();
	playback_start();
}

void ui_sdk_started(void) {
	playback_start();
	ui_status_changed();
}

void ui_cover_sizes(uint16_t sizes[3], uint32_t *bg) {
	sizes[0] = UI_COVER_THUMB;
	sizes[1] = UI_COVER_WIDGET;
	sizes[2] = UI_COVER_PLAYER;
	lv_color_t c = ui_color(UI_C_RAISED);
	*bg = (uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue;
}

int fw89_display_width(void) {
	return UI_SCREEN_W;
}

int fw89_display_height(void) {
	return UI_SCREEN_H;
}

int fw89_battery_percent(void) {
	return ui_status.battery <= 100 ? ui_status.battery : FW89_BATTERY_PERCENT_UNKNOWN;
}

bool fw89_battery_is_charging(void) {
	return ui_status.charging;
}

unsigned fw89_battery_millivolts(void) {
	return ui_power.mv;
}

bool fw89_keypad_is_locked(void) {
	return ui_status.locked;
}

enum fw89_card_state fw89_card_get_state(void) {
	return ui_card_state;
}

int fw89_drive_get_space(const char *path, uint64_t *avail, uint64_t *total) {
	if (!path || !avail || !total)
		return -EINVAL;
	errno = 0;
	if (fw89_fs_space(path, avail, total, NULL))
		return 0;
	return errno ? -errno : -ENODEV;
}

enum fw89_network_registration fw89_network_get_registration(void) {
	return (enum fw89_network_registration)ui_status.registration;
}

unsigned fw89_network_signal_bars(void) {
	return ui_status.signal;
}

static int network_text(const char *text, char *buffer, size_t size) {
	if (!buffer || !size)
		return -EINVAL;
	if (strlen(text) >= size) {
		buffer[0] = 0;
		return -ENOSPC;
	}
	strcpy(buffer, text);
	return 0;
}

int fw89_network_get_name(char *buffer, size_t size) {
	return network_text(ui_status.network, buffer, size);
}

int fw89_network_get_provider_name(char *buffer, size_t size) {
	return network_text(ui_status.provider, buffer, size);
}

void fw89_app_stop_vibrating(fw89_app *app) {
	if (app && ui_power.vibrator == app)
		fw89_app_vibrate(app, 0, 0);
}

int fw89_app_vibrate_like_midlet(fw89_app *app, uint32_t duration_ms) {
	return fw89_app_vibrate(app, 100 | FW89_VIBRATE_JAVA, duration_ms);
}

int fw89_audio_step_volume(int steps) {
	int level = (int)fw89_audio_volume();
	level = steps > FW89_VOLUME_MAX - level ? FW89_VOLUME_MAX : steps < -level ? 0 : level + steps;
	int err = fw89_audio_set_volume((unsigned)level);
	if (err)
		return err;
	fw89_volume_overlay_show((unsigned)level, FW89_VOLUME_MAX);
	return level;
}
