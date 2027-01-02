/* SPDX-License-Identifier: MIT */
/*
 * Ringing (doc/ui/README.md, "Sound profiles"): the profiles and ringtones (fw89/sound.h), and the
 * sound, vibration and lit screen of a call, a message or an alarm. audiod pauses the music and
 * goes on with it (doc/audiod.md, "Ringing"). powerd plays the vibration (doc/hw/vibra.md).
 */
#include <fw89/system/sound.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <audiod/audiod.h>
#include <bus/bus.h>
#include <fw89/audio.h>
#include <fw89/fs.h>
#include <fw89/settings.h>
#include <fw89/sound.h>
#include <powerd/powerd.h>

#include "clock.h"
#include "sdk_port.h"
#include "ui/core.h"
#include "ui/sounds.h"

#define RING_CALL_MS 3000
/* What rings vibrates until it is told to stop. It is asked for anew, so that a UI that hangs
   doesn't leave the motor on. */
#define VIBRATE_MS       5000
#define VIBRATE_RENEW_MS 2000
#define ONCE_MS      10000 /* a message's or a trial's file is no longer */
/* How long the stocks vibrate for a message (doc/hw/vibra.md). */
#define MESSAGE_MS       5000
#define MESSAGE_SGOLD_MS 2300
#define PROFILE_MAX_MIN (7 * 1440)

_Static_assert(FW89_RINGTONE_BUILT_IN_COUNT == AUDIOD_RINGS, "the built-in ringtones");

/* --- Profiles ------------------------------------------------------------------------------- */

enum {
	K_CURRENT = 1,
	K_BACK,  /* the profile that returns at K_UNTIL */
	K_UNTIL, /* Unix minutes, 0: never */
	K_TONE,
	K_PROFILE = K_TONE + FW89_RINGTONE_USE_COUNT,
	K_VIBRATION = K_PROFILE + FW89_SOUND_PROFILE_COUNT,
};

#define PACK(ring, message, vibrate, rising) \
	((ring) | (message) << 4 | (vibrate) << 8 | (rising) << 9)

static const struct fw89_setting keys[] = {
        {K_CURRENT, FW89_SETTING_INT, "current", 0, FW89_SOUND_PROFILE_COUNT - 1, 0, 0, NULL},
        {K_BACK, FW89_SETTING_INT, "back", 0, FW89_SOUND_PROFILE_COUNT - 1, 0, 0, NULL},
        {K_UNTIL, FW89_SETTING_INT, "until", 0, INT32_MAX, 0, 0, NULL},
        {K_TONE, FW89_SETTING_STRING, "call", 0, 0, 0, FW89_RINGTONE_SIZE, ""},
        {K_TONE + 1, FW89_SETTING_STRING, "message", 0, 0, 0, FW89_RINGTONE_SIZE, ""},
        {K_TONE + 2, FW89_SETTING_STRING, "alarm", 0, 0, 0, FW89_RINGTONE_SIZE, ""},
        {K_PROFILE, FW89_SETTING_INT, "normal", 0, 0x3FF, PACK(11, 9, 1, 0), 0, NULL},
        {K_PROFILE + 1, FW89_SETTING_INT, "meeting", 0, 0x3FF, PACK(0, 0, 1, 0), 0, NULL},
        {K_PROFILE + 2, FW89_SETTING_INT, "outdoors", 0, 0x3FF, PACK(15, 15, 1, 0), 0, NULL},
        {K_PROFILE + 3, FW89_SETTING_INT, "silent", 0, 0x3FF, PACK(0, 0, 0, 0), 0, NULL},
        {K_VIBRATION, FW89_SETTING_INT, "vibration-call", 0, 31, 0, 0, NULL},
        {K_VIBRATION + 1, FW89_SETTING_INT, "vibration-message", 0, 31, 0, 0, NULL},
        {K_VIBRATION + 2, FW89_SETTING_INT, "vibration-alarm", 0, 31, 0, 0, NULL},
};
static const struct fw89_settings_definition def = {
        "sounds", 1, keys, sizeof(keys) / sizeof(keys[0])};
static const uint8_t default_tone[FW89_RINGTONE_USE_COUNT] = {
        AUDIOD_RING_CLASSIC, AUDIOD_RING_PING, AUDIOD_RING_ALARM};

static fw89_settings *st;
static bool tones_off; /* ui_ringtones_toggle() */

static fw89_settings *store(void) {
	if (UI_SHELL_ONLY) {
		errno = ENOSYS;
		return NULL;
	}
	if (!st && ui_power.starting && !ui_power.charge_mode && !ui_power.alarm_mode)
		errno = EAGAIN; /* /data may not be there yet */
	else if (!st)
		fw89_settings_open(&def, &st);
	return st;
}

static int32_t get(uint16_t id) {
	int32_t value;
	if (store() && !fw89_settings_get_int(st, id, &value))
		return value;
	return keys[id - 1].default_value;
}

static int put(uint16_t id, int32_t value) {
	return store() ? fw89_settings_set_int(st, id, value) : -errno;
}

/* The time, with K_UNTIL moved as the clock was: a profile for some hours ends as many hours later
 * as before. So it is called before K_UNTIL is read. */
static int32_t unix_minutes(void) {
	static int64_t settled_s; /* of the clock's moves, whole minutes */
	int64_t moved_s;
	int32_t now = (int32_t)(ui_clock_now(&moved_s) / 60);
	int64_t by = (moved_s - settled_s) / 60;
	if (!by || !store())
		return now;
	int64_t until = get(K_UNTIL);
	if (until) {
		until += by;
		if (put(K_UNTIL, until < 1 ? 1 : until > INT32_MAX ? INT32_MAX : (int32_t)until) < 0)
			return now;
	}
	settled_s += by * 60;
	return now;
}

enum fw89_sound_profile_id fw89_sound_profile_current(void) {
	return get(K_CURRENT);
}

unsigned fw89_sound_profile_minutes_left(void) {
	int32_t now = unix_minutes(), until = get(K_UNTIL);
	/* The clock was set back. */
	if (until - now > PROFILE_MAX_MIN)
		return 0;
	return until > now ? (unsigned)(until - now) : 0;
}

static void tones_switch(bool off) {
	int32_t keys_level = 0;
	tones_off = off;
	if (!off)
		(void)fw89_system_setting_get(FW89_SYSTEM_SETTING_KEY_TONE_VOLUME, &keys_level);
	sdk_audio_set_tones((unsigned)keys_level);
}

void ui_ringtones_toggle(void) {
	char text[UI_STR_LONGEST + 1];
	struct fw89_sound_profile p;
	int id = fw89_sound_profile_current();
	tones_switch(!tones_off);
	fw89_sound_profile_get(id, &p);
	if (tones_off || p.ring_volume || p.message_volume) {
		ui_toast_show(ui_tr(tones_off ? "sound.tones_off" : "sound.tones_on"),
		        tones_off ? FW89_ICON_BELL_SLASH : FW89_ICON_BELL);
	} else {
		/* This profile has no ringtones to come back. */
		ui_profile_label(id, text, sizeof(text));
		if (p.vibrate)
			snprintf(text, sizeof(text), "%s, %s", fw89_sound_profile_name(id), ui_tr("sound.only_vibrates"));
		ui_toast_show(text, ui_profile_icon());
	}
	ui_status_changed();
}

static int use(int id, unsigned minutes) {
	if ((unsigned)id >= FW89_SOUND_PROFILE_COUNT || minutes > PROFILE_MAX_MIN)
		return -EINVAL;
	int err = 0;
	if (minutes) {
		/* One time after another returns to the profile before the first. */
		if (!get(K_UNTIL))
			err = put(K_BACK, get(K_CURRENT));
		if (!err)
			err = put(K_UNTIL, unix_minutes() + (int32_t)minutes);
	} else if (get(K_UNTIL)) {
		err = put(K_UNTIL, 0);
	}
	if (!err)
		err = put(K_CURRENT, id);
	ui_status_changed();
	return err;
}

int fw89_sound_profile_activate(enum fw89_sound_profile_id id, unsigned minutes) {
	int err = use(id, minutes);
	if (!err && tones_off) {
		tones_switch(false);
		ui_status_changed();
	}
	return err;
}

int fw89_sound_profile_get(enum fw89_sound_profile_id id, struct fw89_sound_profile *out) {
	if ((unsigned)id >= FW89_SOUND_PROFILE_COUNT)
		return -EINVAL;
	int32_t v = get((uint16_t)(K_PROFILE + id));
	*out = (struct fw89_sound_profile){.ring_volume = v & 15, .message_volume = v >> 4 & 15, .vibrate = v >> 8 & 1,
	        .rising_volume = v >> 9 & 1};
	return 0;
}

int fw89_sound_profile_set(int id, const struct fw89_sound_profile *p) {
	if ((unsigned)id >= FW89_SOUND_PROFILE_COUNT || p->ring_volume > FW89_VOLUME_MAX || p->message_volume > FW89_VOLUME_MAX)
		return -EINVAL;
	int err = put((uint16_t)(K_PROFILE + id), PACK(p->ring_volume, p->message_volume, p->vibrate, p->rising_volume));
	ui_status_changed();
	return err;
}

const char *fw89_sound_profile_name(enum fw89_sound_profile_id id) {
	static const char *const names[] = {
	        "sound.normal", "sound.meeting", "sound.outdoors", "sound.silent"};
	return (unsigned)id < FW89_SOUND_PROFILE_COUNT ? ui_tr(names[id]) : "";
}

int ui_sounds_reset(void) {
	int err = store() ? fw89_settings_reset(st) : -errno;
	ui_status_changed();
	return err;
}

void ui_profile_label(int id, char *buf, size_t len) {
	struct fw89_sound_profile p;
	bool quiet = !fw89_sound_profile_get(id, &p) && !p.ring_volume && !p.message_volume && !p.vibrate;
	snprintf(buf, len, "%s%s%s", fw89_sound_profile_name(id), quiet ? ", " : "",
	        quiet ? ui_tr("sound.no_vibration") : "");
}

/* The profile as it is heard now. */
static struct fw89_sound_profile heard(void) {
	struct fw89_sound_profile p;
	fw89_sound_profile_get(fw89_sound_profile_current(), &p);
	if (tones_off)
		p.ring_volume = p.message_volume = 0;
	return p;
}

uint16_t ui_profile_icon(void) {
	struct fw89_sound_profile p = heard();
	return p.ring_volume || p.message_volume ? FW89_ICON_NONE
	       : p.vibrate         ? FW89_ICON_VIBRATE
	                           : FW89_ICON_BELL_SLASH;
}

/* --- Ringtones ------------------------------------------------------------------------------ */

static int builtin(const char *tone) {
	return !strncmp(tone, "tone:", 5) && tone[5] >= '0' && tone[5] < '0' + FW89_RINGTONE_BUILT_IN_COUNT &&
	                       !tone[6]
	               ? tone[5] - '0'
	               : -1;
}

/* One of the stock's own, "stock:N" from 1; 0 for anything else. */
static unsigned stock_tone(const char *tone) {
	const size_t n = sizeof(AUDIOD_STOCK_TONE) - 1;
	return strncmp(tone, AUDIOD_STOCK_TONE, n) ? 0 : (unsigned)strtoul(tone + n, NULL, 10);
}

int fw89_ringtone_get(enum fw89_ringtone_use use, char *buf, size_t len) {
	if (!buf || !len || (unsigned)use >= FW89_RINGTONE_USE_COUNT)
		return -EINVAL;
	buf[0] = 0;
	if (store()) {
		int err = fw89_settings_get_string(st, (uint16_t)(K_TONE + use), buf, len);
		if (err)
			return err;
	}
	if (!buf[0] && (size_t)snprintf(buf, len, "tone:%u", default_tone[use]) >= len)
		return -ENOSPC;
	return 0;
}

int fw89_ringtone_set(enum fw89_ringtone_use use, const char *tone) {
	if ((unsigned)use >= FW89_RINGTONE_USE_COUNT ||
	        (tone && builtin(tone) < 0 && !stock_tone(tone) && tone[0] != '/'))
		return -EINVAL;
	return store() ? fw89_settings_set_string(st, (uint16_t)(K_TONE + use), tone ? tone : "") : -errno;
}

int fw89_ringtone_get_name(const char *tone, char *buf, size_t len) {
	static const char *const names[FW89_RINGTONE_BUILT_IN_COUNT] = {"sound.tone_classic", "sound.tone_rise",
	        "sound.tone_waltz", "sound.tone_ping", "sound.tone_notes", "sound.tone_alarm"};
	int n = builtin(tone), written;
	if (stock_tone(tone))
		written = snprintf(buf, len, "%s %u", ui_tr("sound.tone_stock"), stock_tone(tone));
	else
		written = snprintf(buf, len, "%s", n < 0 ? fw89_path_file_name(tone) : ui_tr(names[n]));
	return written < 0 || (size_t)written >= len ? -ENOSPC : 0;
}

/* --- Vibration patterns --------------------------------------------------------------------- */

uint32_t ui_vibrations(int *ring) {
	static struct powerd_req offered; /* .id and .value as powerd answers */
	static bool asked;
	if (!asked)
		asked = !sdk_powerd_call(POWERD_REQ_PATTERNS, &offered);
	*ring = asked ? offered.id : POWERD_PATTERN_STANDARD;
	return asked ? (uint32_t)offered.value : 0;
}

int ui_vibration_get(int use) {
	/* The stock's own choice of each on the EL71, E71, S75 and S68 (doc/hw/vibra.md). */
	static const uint8_t defaults[FW89_RINGTONE_USE_COUNT] = {
	        POWERD_PATTERN_STANDARD, POWERD_PATTERN_CHOPPER, POWERD_PATTERN_MOSQUITO};
	int ring, set = get((uint16_t)(K_VIBRATION + use));
	uint32_t offered = ui_vibrations(&ring);
	/* Not this phone's: from another phone's backup. */
	if (set && offered >> set & 1)
		return set;
	set = defaults[use];
	return ring == POWERD_PATTERN_STANDARD && offered >> set & 1 ? set : ring;
}

int ui_vibration_set(int use, int number) {
	return put((uint16_t)(K_VIBRATION + use), number);
}

const char *ui_vibration_name(int number) {
	static const char *const names[POWERD_PATTERN_END] = {
	        [POWERD_PATTERN_STANDARD] = "sound.vibration_standard",
	        [POWERD_PATTERN_CHOPPER] = "sound.vibration_helicopter",
	        [POWERD_PATTERN_UFO] = "sound.vibration_ufo",
	        [POWERD_PATTERN_SHOCK] = "sound.vibration_shock",
	        [POWERD_PATTERN_MOSQUITO] = "sound.vibration_mosquito",
	        [POWERD_PATTERN_TRAIN] = "sound.vibration_train",
	        [POWERD_PATTERN_PULSE] = "sound.vibration_pulse",
	        [POWERD_PATTERN_SWELL] = "sound.vibration_swell",
	        [POWERD_PATTERN_QUICK] = "sound.vibration_quick",
	};
	int ring;
	/* An image without the stock's patterns has one rhythm for all. */
	if (!ui_vibrations(&ring) || number <= 0 || number >= POWERD_PATTERN_END || !names[number])
		return ui_tr("sound.vibration_plain");
	return ui_tr(names[number]);
}

const char *fw89_vibration_pattern_name(int use) {
	return use >= 0 && use < FW89_RINGTONE_USE_COUNT ? ui_vibration_name(ui_vibration_get(use)) : "";
}

/* --- Ringing -------------------------------------------------------------------------------- */

/* What rings, the more important last. */
enum { R_NONE, R_TRY, R_MESSAGE, R_ALARM, R_CALL };

static struct {
	uint8_t what;
	bool sounds;
	bool refused; /* a recording has the sound, or audiod still starts: tried again */
	uint8_t use, level, flags;
	bool vibrate, vibrates; /* now, and as the user set it */
	bool vibrating;
	bool tries; /* a pattern plays once, chosen in the list */
	uint32_t vibrate_ms; /* when to ask for it again */
	uint32_t once_ms; /* a message or a trial began */
} ring;

static void vibrate(unsigned ms) {
	struct powerd_req req = {.id = ms ? 100 | POWERD_VIBRATE_NOTE : 0, .value = (int32_t)ms};
	if (sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_VIBRATE, &req, sizeof(req));
	ring.vibrating = ms != 0;
	ring.tries = false;
}

static void vibrate_as(int use, int ms) {
	struct powerd_req req = {.id = ui_vibration_get(use) | POWERD_VIBRATE_PATTERN, .value = ms};
	if (sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_POWERD, POWERD_REQ_VIBRATE, &req, sizeof(req));
	ring.vibrating = true;
	ring.tries = false;
}

int ui_vibration_try(int number) {
	struct powerd_req req = {
	        .id = number | POWERD_VIBRATE_PATTERN, .value = POWERD_VIBRATE_ONCE};
	if (ring.what > R_MESSAGE)
		return -EBUSY;
	int ret = sdk_powerd_call(POWERD_REQ_VIBRATE, &req);
	ring.vibrating = ring.tries = !ret;
	return ret ? ret : req.value;
}

void ui_vibration_stop(void) {
	if (ring.tries)
		vibrate(0);
}

static int sound(const char *tone, int fallback, unsigned level, int loops, unsigned flags) {
	int n = builtin(tone);
	if (!sdk_port_bus())
		return -ENOSYS;
	return audiod_client_ring(sdk_port_bus(), n < 0 ? tone : NULL, (unsigned)(n < 0 ? fallback : n),
	        sdk_audio_volume_to(level), loops, flags, RING_CALL_MS);
}

static void stop(bool resume) {
	if (ring.vibrating)
		vibrate(0);
	ring.what = R_NONE;
	ring.vibrate = ring.refused = false;
	if (sdk_port_bus()) {
		struct audiod_msg m = {.u.ring.flags = resume ? AUDIOD_RING_RESUME : 0};
		bus_send(sdk_port_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_RING, &m, sizeof(m.u.ring));
	}
	ring.sounds = false;
	ui_power_ringing(false);
}

static int sound_use(int loops) {
	char tone[FW89_RINGTONE_SIZE];
	fw89_ringtone_get(ring.use, tone, sizeof(tone));
	int err = sound(tone, default_tone[ring.use], ring.level, loops, ring.flags);
	ring.sounds = !err || err == -ETIMEDOUT; /* late, it may still begin */
	ring.refused = err && loops < 0 && (err == -EBUSY || ui_power.starting);
	return err;
}

/* loops -1: until stop(). */
static void start(uint8_t what, int use, unsigned level, bool rising, bool vibrates, int loops) {
	int err = -ENOENT;

	if (ring.vibrating)
		vibrate(0);
	ring.use = (uint8_t)use;
	ring.level = (uint8_t)level;
	ring.flags = (rising ? AUDIOD_RING_RISING : 0) | (what == R_ALARM ? AUDIOD_RING_SPEAKER : 0);
	ring.sounds = ring.refused = false;
	if (level)
		err = sound_use(loops);
	ring.what = what;
	/* The microphone or a call has the sound: the phone still calls for attention. */
	ring.vibrates = vibrates;
	ring.vibrate = vibrates || (level && err);
	ring.vibrate_ms = ui_ms();
	if (ui_test.trace)
		printf("ui: ring %u level %u vibrate %d: %d\n", what, level, ring.vibrate, err);
}

void ui_ring_call(bool ringing, bool answered) {
	if (!ringing) {
		if (ring.what == R_CALL)
			stop(!answered);
		return;
	}
	if (ring.what == R_CALL)
		return;
	if (ring.what == R_ALARM)
		ui_alarm_interrupted();
	struct fw89_sound_profile p = heard();
	start(R_CALL, FW89_RINGTONE_CALL, p.ring_volume, p.rising_volume, p.vibrate, -1);
	ui_power_ringing(true);
}

/* A second call while one is connected: its sound has the output. */
void ui_ring_waiting(void) {
	struct fw89_sound_profile p = heard();
	if (p.vibrate || p.ring_volume)
		vibrate(400);
}

void ui_ring_call_lost(void) {
	struct fw89_sound_profile p;
	fw89_sound_profile_get(fw89_sound_profile_current(), &p);
	struct audiod_msg m = {.u.value = AUDIOD_BEEP_CALL_LOST | (uint32_t)p.ring_volume << 8};
	if (p.ring_volume && sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value));
	if (p.vibrate || p.ring_volume)
		vibrate(400);
}

void ui_ring_message(void) {
	/* Messages kept by the network while the phone was off arrive together. */
	if (ring.what > R_MESSAGE || (ring.what == R_MESSAGE && ui_ms() - ring.once_ms < 5000))
		return;
	struct fw89_sound_profile p = heard();
	start(R_MESSAGE, FW89_RINGTONE_MESSAGE, p.message_volume, false, p.vibrate, 1);
	int pattern;
	(void)ui_vibrations(&pattern);
	if (ring.vibrate)
		vibrate_as(FW89_RINGTONE_MESSAGE,
		        pattern == POWERD_PATTERN_STANDARD ? MESSAGE_MS : MESSAGE_SGOLD_MS);
	ring.vibrate = false;
	ring.once_ms = ui_ms();
	ui_power_lit();
}

void ui_ring_alarm(bool on) {
	if (!on) {
		if (ring.what == R_ALARM)
			stop(true);
		return;
	}
	struct fw89_alarm_options o;
	fw89_alarm_get_options(&o);
	start(R_ALARM, FW89_RINGTONE_ALARM, o.volume, o.rising_volume, o.vibrate, -1);
	ui_power_ringing(true);
}

void ui_ring_reminder(void) {
	struct fw89_sound_profile p = heard();
	start(R_ALARM, FW89_RINGTONE_ALARM, p.ring_volume, p.rising_volume, p.vibrate, -1);
	ui_power_ringing(true);
}

/* audiod plays the tone only when the call is connected. */
void ui_ring_alarm_in_call(void) {
	struct audiod_msg m = {.u.value = AUDIOD_BEEP_CALL_ALARM};

	if (sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value));
	vibrate(400);
	ui_power_lit();
}

bool ui_ring_on(void) {
	return ring.what == R_CALL && (ring.sounds || ring.vibrate);
}

/* The call still waits for its answer, and its music with it. */
void ui_ring_silence(void) {
	struct audiod_msg m = {0};
	if (ring.what != R_CALL)
		return;
	if (ring.vibrating)
		vibrate(0);
	ring.vibrate = ring.refused = false;
	if (ring.sounds && sdk_port_bus())
		bus_send(sdk_port_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_RING, &m, sizeof(m.u.ring));
	ring.sounds = false;
}

void ui_ring_key(void) {
	if (ring.what == R_MESSAGE && ring.sounds)
		stop(true);
	else if (ring.what == R_MESSAGE && ring.vibrating)
		vibrate(0);
}

static const fw89_screen *tried; /* the screen with a tone on trial, also after it ended */

int fw89_ringtone_start_preview(const char *tone, unsigned level) {
	if (!level || level > FW89_VOLUME_MAX)
		return -EINVAL;
	if (ring.what > R_MESSAGE)
		return -EBUSY;
	int err = sound(tone, AUDIOD_RING_CLASSIC, level, 1, 0);
	ring.what = err ? R_NONE : R_TRY;
	ring.sounds = !err;
	ring.once_ms = ui_ms();
	tried = err ? NULL : ui_front();
	return err;
}

void fw89_ringtone_stop_preview(void) {
	tried = NULL;
	if (ring.what == R_TRY)
		stop(true);
}

bool ui_ring_tried(void) {
	return tried && tried == ui_front();
}

uint32_t ui_ring_tick(void) {
	uint32_t next = UI_TICK_NONE;
	unsigned left = fw89_sound_profile_minutes_left();

	if (get(K_UNTIL)) {
		if (!left)
			use(get(K_BACK), 0); /* by itself: ringtones that are off stay so */
		else
			next = 60000;
	}
	if ((ring.what == R_MESSAGE || ring.what == R_TRY) && ring.sounds) {
		uint32_t rest = ui_tick_until(ring.once_ms + ONCE_MS);
		if (rest)
			next = ui_tick_min(next, rest);
		else
			stop(true);
	}
	if (ring.vibrate) {
		if ((int32_t)(ui_ms() - ring.vibrate_ms) >= 0) {
			vibrate_as(ring.use, VIBRATE_MS);
			if (ring.refused && !sound_use(-1))
				ring.vibrate = ring.vibrates;
			ring.vibrate_ms = ui_ms() + VIBRATE_RENEW_MS;
		}
		next = ui_tick_min(next, ring.vibrate_ms - ui_ms());
	}
	return next;
}
