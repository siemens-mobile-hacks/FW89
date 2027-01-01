/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audiod/service.h"
#include "bus/bus.h"
#include "call_tone.h"
#include "powerd/powerd.h"
#include "platform/paths.h"
#include "player.h"
#include "client_claim.h"
#include "settings/settings.h"
#include "srt/srt.h"
#include "telephony/telephony.h"
#include "thread.h"

enum {
	KEY_VOLUME = 1,
	KEY_EQ = 2,
	KEY_EQ_CUSTOM = 3,
	KEY_PAUSE_ON_UNPLUG = 4,
	/* 5 and 6 were the place in the last track, which mediad keeps. */
	KEY_CALL_VOLUME = 7, /* 0: the phone's default */
};

static const int8_t eq_custom_default[AUDIOD_EQ_BANDS];

static const struct settings_key audio_keys[] = {
        SETTINGS_KEY_INT(KEY_VOLUME, "volume", AUDIOD_VOLUME_DEFAULT, 0, AUDIOD_VOLUME_MAX),
        SETTINGS_KEY_INT(KEY_EQ, "eq", AUDIOD_EQ_FLAT, 0, AUDIOD_EQ_PRESETS - 1),
        SETTINGS_KEY_BLOB(
                KEY_EQ_CUSTOM, "eq_custom", eq_custom_default, AUDIOD_EQ_BANDS, AUDIOD_EQ_BANDS),
        SETTINGS_KEY_BOOL(KEY_PAUSE_ON_UNPLUG, "pause_on_unplug", AUDIOD_PAUSE_ON_UNPLUG_DEFAULT),
        SETTINGS_KEY_INT(KEY_CALL_VOLUME, "call_volume", 0, 0, AUDIOD_CALL_VOLUME_MAX),
};

static const struct settings_ns audio_ns = {
        .name = "audio",
        .id = SETTINGS_NS_AUDIO,
        .version = 1,
        .keys = audio_keys,
        .n_keys = sizeof(audio_keys) / sizeof(audio_keys[0]),
};

struct pending_path {
	char path[AUDIOD_PATH_MAX];
	uint16_t len, instance;
	uint8_t sender;
};

static bool owns_path(const struct pending_path *p, const struct bus_msg *req) {
	return p->len && p->sender == req->h.sender && p->instance == req->h.instance;
}

/* The ringtone plays on a player of its own, made for it: the paused one keeps its track, its
 * position and its successor. */
struct ring {
	struct player *pl; /* NULL while ringing: no memory for one, the tone is the paused one's */
	uint8_t volume;    /* the paused one's own meanwhile */
	bool on;
	bool file; /* pl plays the file; otherwise the built-in tone */
	bool paused; /* playback to go on with after the ringing */
	bool wireless; /* it played on a wireless sink */
	uint8_t tone, level, level_now, flags;
	int16_t loops; /* left; -1 for ever */
	uint32_t next_ms, rise_ms, round_ms;
	atomic_bool ended, failed; /* set by the player's threads */
};

#define RING_RING_MS  500  /* PCM kept decoded */
#define RING_RISE_MS  816  /* between two levels of a rising ringtone: 20 in the stock's 15.5 s */
#define RING_REST_MS  300  /* a round starts this long before the last one's rest ends */
#define RING_FILE_MS  150  /* a file that ends sooner has nothing to hear */

struct service {
	struct audiod_config cfg;
	struct bus *bus;
	struct settings *set;
	struct player *pl;
	pthread_t thread;
	pthread_mutex_t start_mu;
	pthread_cond_t start_cv;
	int start_err;
	bool started;
	volatile bool quit;
	struct pending_path pending[3];
	struct player_config pc;
	struct ring ring;
	struct player_out_ops ring_out;
	bool pause_on_unplug;
	bool in_call;
	bool call_speaker, call_muted; /* the user's, until there is no call any more */
	struct telephony_call call;    /* the last one reported */
	uint8_t call_tone;             /* enum call_tone, the last one started */
	uint8_t call_out;      /* the call's output, or the last one's, whose end may have a tone */
	int acc_last, acc_now; /* the last reading, and the output it settled on */
	uint32_t acc_changes;
	struct {
		bool level, down; /* pressed: the last sample, and two in a row */
		bool released;    /* it was seen up since the headset came: a line that stays low is
		                     no button */
		bool held;
		uint32_t since_ms;
	} button;
	uint32_t last_state_ms, last_poll_ms, last_busy_ms;
};

static struct service *svc;

int audiod_vibrate(uint32_t ms) {
	struct powerd_req req = {.id = 100 | POWERD_VIBRATE_NOTE, .value = (int32_t)ms};
	return svc ? bus_send(svc->bus, BUS_EP_POWERD, POWERD_REQ_VIBRATE, &req, sizeof(req))
	           : -ENODEV;
}

#define FOLLOW_MS 1000 /* the longest gap between two looks at a headset that is followed */
#define BUTTON_MS 50   /* between two samples of the button; two equal ones count */
#define HOLD_MS   700  /* platform/input.h's long press */
#define WATCH_MS  (10 * 60 * 1000) /* a headset is followed this long after the last sound */

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void on_event(void *arg, uint16_t type, const struct audiod_msg *m, size_t len) {
	struct service *s = arg;

	bus_publish(s->bus, BUS_TOPIC_PLAYBACK, type, m, len);
	if (type == AUDIOD_EVT_STATE && s->cfg.state)
		s->cfg.state(m->u.state.track, m->u.state.state);
}

static void set_int(struct service *s, uint16_t key, int32_t v) {
	if (s->set)
		settings_set_int(s->set, key, v);
}

static void button_sample(struct service *s, bool down, uint32_t t) {
	struct audiod_msg m = {0};

	if (down != s->button.level) {
		s->button.level = down;
		return;
	}
	if (!s->button.released) {
		s->button.released = !down;
		return;
	}
	if (down != s->button.down) {
		s->button.down = down;
		s->last_busy_ms = t;
		if (down) {
			s->button.since_ms = t;
			s->button.held = false;
			return;
		}
		if (s->button.held)
			return;
		m.u.value = AUDIOD_BUTTON_SHORT;
	} else if (down && !s->button.held && t - s->button.since_ms >= HOLD_MS) {
		s->button.held = true;
		m.u.value = AUDIOD_BUTTON_HOLD;
	} else {
		return;
	}
	bus_publish(s->bus, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_BUTTON, &m, sizeof(m.u.value));
}

/* followed: read less than FOLLOW_MS ago, so the headset known then can't have been swapped. */
static int read_accessory(struct service *s, bool followed) {
	if (followed && s->acc_now == AUDIOD_OUT_HEADSET && s->cfg.headset) {
		enum audiod_headset h = s->cfg.headset(s->cfg.accessory_ctx);

		if (h != AUDIOD_HEADSET_GONE) {
			button_sample(s, h == AUDIOD_HEADSET_PRESSED, now_ms());
			return AUDIOD_OUT_HEADSET;
		}
	}
	return s->cfg.accessory ? s->cfg.accessory(s->cfg.accessory_ctx) : AUDIOD_OUT_SPEAKER;
}

/* The connected call's route: the loudspeaker if the user chose it, else the headset that is
 * plugged in, else the earpiece. */
static unsigned int call_output(const struct service *s) {
	return s->call_speaker                    ? AUDIOD_OUT_SPEAKER
	       : s->acc_now == AUDIOD_OUT_HEADSET ? AUDIOD_OUT_HEADSET
	                                          : AUDIOD_OUT_EARPIECE;
}

static void call_route(struct service *s) {
	if (s->in_call)
		player_voice(s->pl, true, call_output(s), s->call_muted);
}

static int start_call_tone(struct service *s, enum call_tone tone) {
	const struct call_tone_def *d = call_tone_def(tone);
	struct audiod_status st;

	player_status(s->pl, &st);
	const struct player_tone t = {.words = d->words,
	        .n = d->n,
	        .target = SRT_TARGET_DSP,
	        .output = s->call_out,
	        .step = s->cfg.call_tone_level              ? (uint8_t)s->cfg.call_tone_level
	                : s->call_out == AUDIOD_OUT_SPEAKER ? d->level
	                                                    : (uint8_t)st.call_volume,
	        .call = true,
	        .endless = d->endless};
	int err = player_call_tone(s->pl, &t);

	if (err == 0)
		printf("audiod: call tone %s\n", d->name);
	return err;
}

/* An alarm or a reminder that comes due in a call. A second caller's tone goes on instead. */
static int call_alarm(struct service *s) {
	if (!s->in_call || s->call.state == TELEPHONY_CALL_ALERTING ||
	        s->call.state == TELEPHONY_CALL_ALERTING_HELD || call_tone_def(s->call_tone)->endless)
		return -EBUSY;
	s->call_out = (uint8_t)call_output(s);
	return start_call_tone(s, CALL_TONE_ALARM);
}

/* What the call has become, for the tones the phone makes itself. */
static void call_changed(struct service *s, const struct telephony_call *call) {
	const enum call_tone tone = call_tone_for(&s->call, call);

	s->call = *call;
	if (tone == s->call_tone && call_tone_def(tone)->endless)
		return;
	/* A tone that says why a call ended is heard to its end. */
	if (tone == CALL_TONE_NONE && !call_tone_def(s->call_tone)->endless &&
	        (call->state == TELEPHONY_CALL_NONE || call->state == TELEPHONY_CALL_ENDED))
		return;
	if (tone == CALL_TONE_NONE) {
		if (s->call_tone != CALL_TONE_NONE)
			player_call_tone(s->pl, NULL);
	} else {
		start_call_tone(s, tone);
	}
	s->call_tone = tone;
}

static void call_set(struct service *s, bool speaker, bool muted) {
	struct audiod_msg m = {.u.call = {speaker, muted}};

	if (speaker == s->call_speaker && muted == s->call_muted)
		return;
	s->call_speaker = speaker;
	s->call_muted = muted;
	call_route(s);
	bus_publish(s->bus, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_CALL, &m, sizeof(m.u.call));
}

static bool call_live(const struct service *s) {
	return s->in_call || (s->cfg.call_live && s->cfg.call_live());
}

static void poll_accessory(struct service *s, bool followed) {
	int out = read_accessory(s, followed);
	struct audiod_status st;

	if (out < 0 || out != s->acc_last) {
		s->acc_last = out;
		return;
	}
	if (out == s->acc_now)
		return;
	s->acc_changes++;
	memset(&s->button, 0, sizeof(s->button));
	s->button.level = true;
	player_status(s->pl, &st);
	if (s->acc_now == AUDIOD_OUT_HEADSET && out != AUDIOD_OUT_HEADSET && s->pause_on_unplug) {
		s->ring.paused = false;
		if (st.state == AUDIOD_PLAYING)
			player_pause(s->pl);
	}
	s->acc_now = out;
	printf("audiod: %s\n", out == AUDIOD_OUT_HEADSET ? "a headset is plugged in" : "no headset plugged in");
	/* Who plugs a headset in wants the call there. */
	if (out == AUDIOD_OUT_HEADSET && s->call_speaker)
		call_set(s, false, s->call_muted);
	else
		call_route(s);
	bool speaker = s->ring.on && s->ring.flags & AUDIOD_RING_SPEAKER;
	if (s->ring.pl || !speaker)
		player_set_output(s->pl, (unsigned int)out);
	if (s->ring.pl && !speaker)
		player_set_output(s->ring.pl, (unsigned int)out);
}

/* Not polled while idle: two equal readings a moment apart, as the poll takes them, before a
   request is handled. A character on AC_TX can spoil one reading (doc/hw/accessory.md). */
static void accessory_now(struct service *s) {
	for (int i = 0; i < 3 && s->cfg.accessory; i++) {
		poll_accessory(s, false);
		s->last_poll_ms = now_ms();
		if (s->acc_last == s->acc_now)
			break;
		nanosleep(&(struct timespec){0, 2000000L}, NULL);
	}
}

/* --- Ringing (doc/audiod.md, "Ringing") ------------------------------------------------------- */

static void ring_event(void *arg, uint16_t type, const struct audiod_msg *m, size_t len) {
	struct ring *r = arg;

	(void)m;
	(void)len;
	if (type == AUDIOD_EVT_END)
		atomic_store(&r->ended, true);
	else if (type == AUDIOD_EVT_ERROR)
		atomic_store(&r->failed, true);
}

static struct player *ring_player(struct service *s) {
	return s->ring.pl ? s->ring.pl : s->pl;
}

/* Ends the sound; what it paused stays paused. */
static void ring_halt(struct service *s) {
	struct ring *r = &s->ring;

	if (!r->on)
		return;
	if (r->pl) {
		player_destroy(r->pl);
	} else {
		player_beep_stop(s->pl);
		player_wait_idle(s->pl, 2000);
		player_set_volume(s->pl, r->volume);
		player_set_output(s->pl, (unsigned int)s->acc_now);
	}
	r->pl = NULL;
	r->on = false;
	if (s->pc.out->ringing)
		s->pc.out->ringing(s->pc.out_ctx, false);
	if (s->pc.out->local)
		s->pc.out->local(s->pc.out_ctx, false);
}

static void interrupt_message(struct service *s) {
	if (s->ring.on) {
		ring_halt(s);
		s->ring.paused = false;
	}
}

static bool wireless(const struct service *s) {
	return s->pc.out->preferred_rate && s->pc.out->preferred_rate();
}

/* Not on the loudspeaker what a wireless headset played that has gone meanwhile. */
static void ring_resume(struct service *s) {
	if (s->ring.paused && (!s->ring.wireless || wireless(s)))
		player_play(s->pl);
	s->ring.paused = false;
}

static void ring_tone(struct service *s, uint32_t now) {
	struct ring *r = &s->ring;

	r->file = false;
	player_ring_tone(ring_player(s), r->tone);
	r->next_ms = now + audiod_beep_ms(AUDIOD_BEEP_RING(r->tone)) - RING_REST_MS;
}

static int ring_start(struct service *s, const struct audiod_msg *m, const char *path) {
	struct ring *r = &s->ring;
	struct player_config pc = s->pc;
	struct player_out_ops out = *s->pc.out;
	struct audiod_status st;
	uint32_t now = now_ms();

	if (m->u.ring.tone >= AUDIOD_RINGS || !m->u.ring.level ||
	        m->u.ring.level > AUDIOD_VOLUME_MAX || !m->u.ring.loops)
		return -EINVAL;
	ring_halt(s);
	player_status(s->pl, &st);
	if (st.state == AUDIOD_PLAYING) {
		player_pause(s->pl);
		r->paused = true;
		r->wireless = wireless(s);
	}
	player_srt(s->pl, 0);
	/* One player at a time has the output. */
	int err = player_wait_idle(s->pl, 2000);
	if (err) {
		ring_resume(s);
		return -EBUSY;
	}
	r->tone = m->u.ring.tone;
	r->level = m->u.ring.level;
	r->flags = m->u.ring.flags;
	r->loops = m->u.ring.loops;
	r->level_now = r->flags & AUDIOD_RING_RISING ? 1 : r->level;
	r->rise_ms = now;
	atomic_store(&r->ended, false);
	atomic_store(&r->failed, false);
	out.direct_granule = NULL;
	out.aac_source = NULL; /* the wireless link stays as the music set it up */
	s->ring_out = out;
	pc.out = &s->ring_out;
	pc.ring_ms = RING_RING_MS;
	pc.cache_blocks = 8;
	pc.event = ring_event;
	pc.event_arg = r;
	err = player_create(&pc, &r->pl);
	if (err)
		printf("audiod: ring player %d\n", err);
	r->on = true;
	r->volume = st.volume;
	if (s->pc.out->ringing)
		s->pc.out->ringing(s->pc.out_ctx, true);
	if (r->flags & AUDIOD_RING_SPEAKER && s->pc.out->local)
		s->pc.out->local(s->pc.out_ctx, true);
	player_set_volume(ring_player(s), r->level_now);
	player_set_output(ring_player(s), r->flags & AUDIOD_RING_SPEAKER ? AUDIOD_OUT_SPEAKER
	                                                                 : (unsigned int)s->acc_now);
	if (r->pl && path) {
		if (player_open(r->pl, 0, path, 0, true) == 0) {
			r->file = true;
			r->round_ms = now_ms();
			return 0;
		}
		atomic_store(&r->failed, false);
	}
	ring_tone(s, now_ms());
	return 0;
}

/* The next round, the rising level and the end; called at every turn of the service's loop. */
static void ring_step(struct service *s) {
	struct ring *r = &s->ring;
	uint32_t now = now_ms();

	if (!r->on)
		return;
	if (r->level_now < r->level && (now - r->rise_ms) / RING_RISE_MS >= r->level_now) {
		const uint32_t level = 1 + (now - r->rise_ms) / RING_RISE_MS;
		r->level_now = level < r->level ? (uint8_t)level : r->level;
		player_set_volume(ring_player(s), r->level_now);
	}
	bool round;
	if (r->file) {
		if (atomic_exchange(&r->failed, false)) {
			player_stop(r->pl);
			ring_tone(s, now);
			return;
		}
		round = atomic_exchange(&r->ended, false);
	} else {
		round = (int32_t)(now - r->next_ms) >= 0;
	}
	if (!round)
		return;
	if (r->loops > 0 && !--r->loops) {
		ring_halt(s);
		ring_resume(s);
	} else if (!r->file) {
		ring_tone(s, now);
	} else if (now - r->round_ms < RING_FILE_MS || player_play(r->pl)) {
		player_stop(r->pl);
		ring_tone(s, now);
	} else {
		r->round_ms = now;
	}
}

#define END(field) (offsetof(struct audiod_msg, u.field) + sizeof(((struct audiod_msg *)0)->u.field))

/* The payload each request reads, indexed from AUDIOD_REQ_PATH; requests without one read
 * nothing. The message buffer is reused, so a short request would read the last one's bytes. */
static const uint8_t min_size[] = {
        [AUDIOD_REQ_PATH - AUDIOD_REQ_PATH] = offsetof(struct audiod_msg, u.part.data),
        [AUDIOD_REQ_OPEN - AUDIOD_REQ_PATH] = END(open),
        [AUDIOD_REQ_SEEK - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_VOLUME - AUDIOD_REQ_PATH] = END(volume),
        [AUDIOD_REQ_EQ - AUDIOD_REQ_PATH] = END(eq),
        [AUDIOD_REQ_BEEP - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_FOCUS - AUDIOD_REQ_PATH] = END(focus.focus),
        [AUDIOD_REQ_OPTIONS - AUDIOD_REQ_PATH] = END(options),
        [AUDIOD_REQ_TONE - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_MIDI - AUDIOD_REQ_PATH] = END(midi.level),
        [AUDIOD_REQ_MIDI_LEVEL - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_FEED - AUDIOD_REQ_PATH] = END(feed.play),
        [AUDIOD_REQ_CANCEL_NEXT - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_SRT - AUDIOD_REQ_PATH] = END(value),
        [AUDIOD_REQ_CAPTURE - AUDIOD_REQ_PATH] = END(capture.capture),
        [AUDIOD_REQ_CAPTURE_STOP - AUDIOD_REQ_PATH] = END(capture.capture),
        [AUDIOD_REQ_RING - AUDIOD_REQ_PATH] = END(ring.loops),
        [AUDIOD_REQ_CALL - AUDIOD_REQ_PATH] = END(call),
};

static bool short_request(uint16_t type, size_t size) {
	unsigned int i = (unsigned int)type - AUDIOD_REQ_PATH;

	return i < sizeof(min_size) && size < min_size[i];
}

/* Calls, captures and ringtones that the player's OPEN and PLAY can't interrupt. */
static bool player_refused(struct service *s) {
	return s->in_call || (player_capturing(s->pl) && !audiod_monitor_mix()) ||
	       (s->ring.on && s->ring.loops < 0);
}

static int handle(struct service *s, const struct bus_msg *req, size_t size,
        struct audiod_status *reply, bool *with_status) {
	const struct audiod_msg *m = (const struct audiod_msg *)req->data;
	int err = 0;

	*with_status = false;
	if (short_request(req->h.type, size))
		return -EINVAL;
	if (req->h.type == AUDIOD_REQ_BEEP && (m->u.value & 0xFF) == AUDIOD_BEEP_CALL_ALARM)
		return call_alarm(s);
	bool media = req->h.type == AUDIOD_REQ_PATH || req->h.type == AUDIOD_REQ_OPEN ||
	             req->h.type == AUDIOD_REQ_PLAY || req->h.type == AUDIOD_REQ_FEED;
	if (s->in_call || (player_capturing(s->pl) && !(media && audiod_monitor_mix()))) {
		switch (req->h.type) {
			case AUDIOD_REQ_CAPTURE:
			case AUDIOD_REQ_PATH:
			case AUDIOD_REQ_OPEN:
			case AUDIOD_REQ_PLAY:
			case AUDIOD_REQ_BEEP:
			case AUDIOD_REQ_TONE:
			case AUDIOD_REQ_MIDI:
			case AUDIOD_REQ_FEED:
			case AUDIOD_REQ_SRT:
				return -EBUSY;
			case AUDIOD_REQ_RING:
				if (m->u.ring.on)
					return -EBUSY;
				break;
		}
	}
	if (s->ring.on) {
		switch (req->h.type) {
			case AUDIOD_REQ_BEEP:
			case AUDIOD_REQ_TONE:
			case AUDIOD_REQ_SRT:
				return -EBUSY;
			case AUDIOD_REQ_OPEN:
				if (m->u.open.slot)
					break;
				__attribute__((fallthrough));
			case AUDIOD_REQ_PLAY:
			case AUDIOD_REQ_MIDI:
			case AUDIOD_REQ_FEED:
			case AUDIOD_REQ_CAPTURE:
				/* A message's tone gives way to what the user starts. */
				if (s->ring.loops < 0)
					return -EBUSY;
				/* A timed-out feed or capture may have lost its claim. */
				if (req->h.type != AUDIOD_REQ_FEED && req->h.type != AUDIOD_REQ_CAPTURE)
					interrupt_message(s);
				break;
			case AUDIOD_REQ_PAUSE:
			case AUDIOD_REQ_STOP:
				s->ring.paused = false;
				break;
		}
	}
	switch (req->h.type) {
		case AUDIOD_REQ_PATH: {
			size_t header = offsetof(struct audiod_msg, u.part.data);
			unsigned int slot = m->u.part.slot, off = m->u.part.offset, len = m->u.part.len;

			if (slot > AUDIOD_SLOT_RING || !len || len > AUDIOD_PART_MAX || size < header + len ||
			        off + len >= AUDIOD_PATH_MAX || memchr(m->u.part.data, 0, len))
				return -EINVAL;
			struct pending_path *p = &s->pending[slot];
			if (!off) {
				p->sender = req->h.sender;
				p->instance = req->h.instance;
			} else if (!owns_path(p, req)) {
				return -ECANCELED;
			} else if (off != p->len) {
				return -EINVAL;
			}
			memcpy(p->path + off, m->u.part.data, len);
			p->len = (uint16_t)(off + len);
			p->path[p->len] = '\0';
			return 0;
		}
		case AUDIOD_REQ_OPEN: {
			if (m->u.open.slot > 1)
				return -EINVAL;
			unsigned int slot = m->u.open.slot;
			struct pending_path *p = &s->pending[slot];
			if (!owns_path(p, req))
				return -ECANCELED;
			p->len = 0;
			uint32_t arg = slot ? m->u.open.after_track : m->u.open.start_ms;
			err = player_open(s->pl, slot, p->path, arg, m->u.open.play);
			if (!err && slot == 0) {
				player_status(s->pl, reply);
				*with_status = true;
			}
			return err;
		}
		case AUDIOD_REQ_RING: {
			struct pending_path *p = &s->pending[AUDIOD_SLOT_RING];

			if (!m->u.ring.on) {
				ring_halt(s);
				if (m->u.ring.flags & AUDIOD_RING_RESUME)
					ring_resume(s);
				return 0;
			}
			if (!(m->u.ring.flags & AUDIOD_RING_FILE))
				return ring_start(s, m, NULL);
			if (!owns_path(p, req))
				return -ECANCELED;
			p->len = 0;
			return ring_start(s, m, p->path);
		}
		case AUDIOD_REQ_CANCEL_NEXT:
			return player_cancel_next(s->pl, m->u.value);
		case AUDIOD_REQ_PLAY:
			return player_play(s->pl);
		case AUDIOD_REQ_PAUSE:
			return player_pause(s->pl);
		case AUDIOD_REQ_STOP:
			if (size >= offsetof(struct audiod_msg, u) + sizeof(m->u.value) &&
			        m->u.value == AUDIOD_STOP_ALL)
				player_capture_off(s->pl);
			return player_stop(s->pl);
		case AUDIOD_REQ_SEEK:
			return player_seek(s->pl, m->u.value);
		case AUDIOD_REQ_VOLUME: {
			struct audiod_status st;
			int level = m->u.volume.level;

			if (m->u.volume.call) {
				if (level < 0) {
					player_status(s->pl, &st);
					level = st.call_volume + m->u.volume.delta;
					level = level < 1 ? 1 : level > st.call_levels ? st.call_levels : level;
				}
				err = player_set_call_volume(s->pl, level                ? (unsigned int)level
				                                    : s->cfg.call_volume ? s->cfg.call_volume
				                                                         : 3);
				if (!err)
					set_int(s, KEY_CALL_VOLUME, level);
				return err;
			}
			player_status(s->pl, &st);
			/* A headset also reports the level it was given, as it connects. */
			bool told = m->u.volume.remote && level != st.volume;
			if (level < 0) {
				level = st.volume + m->u.volume.delta;
				level = level < 0 ? 0 : level > AUDIOD_VOLUME_MAX ? AUDIOD_VOLUME_MAX : level;
			}
			err = player_set_volume(s->pl, (unsigned int)level);
			if (!err)
				set_int(s, KEY_VOLUME, level);
			if (!err && s->cfg.volume)
				s->cfg.volume((unsigned int)level);
			if (!err && told)
				on_event(s, AUDIOD_EVT_VOLUME, &(struct audiod_msg){.u.value = (uint32_t)level}, sizeof(m->u.value));
			return err;
		}
		case AUDIOD_REQ_EQ: {
			unsigned int preset = m->u.eq.preset;
			int8_t custom[AUDIOD_EQ_BANDS];

			if (preset >= AUDIOD_EQ_PRESETS)
				return -EINVAL;
			if (preset == AUDIOD_EQ_CUSTOM) {
				for (unsigned int b = 0; b < AUDIOD_EQ_BANDS; b++) {
					int g = m->u.eq.gains[b];

					custom[b] = (int8_t)(g > AUDIOD_EQ_DB_MAX    ? AUDIOD_EQ_DB_MAX
					                     : g < -AUDIOD_EQ_DB_MAX ? -AUDIOD_EQ_DB_MAX
					                                             : g);
				}
				if (s->set)
					settings_set_blob(s->set, KEY_EQ_CUSTOM, custom, sizeof(custom));
			}
			err = player_set_eq(s->pl, preset, preset == AUDIOD_EQ_CUSTOM ? custom : NULL);
			if (!err)
				set_int(s, KEY_EQ, (int32_t)preset);
			return err;
		}
		case AUDIOD_REQ_BEEP:
			return player_beep(s->pl, m->u.value);
		case AUDIOD_REQ_TONE:
			return player_tone(s->pl, m->u.value);
		case AUDIOD_REQ_SRT:
			return player_srt(s->pl, m->u.value);
		case AUDIOD_REQ_MIDI: {
			const struct player_midi opt = {.start_ms = m->u.midi.start_ms,
			        .play = m->u.midi.play != 0,
			        .loops = m->u.midi.loops,
			        .level = m->u.midi.level};

			return player_open_midi(
			        s->pl, (const uint8_t *)(uintptr_t)m->u.midi.data, m->u.midi.len, &opt);
		}
		case AUDIOD_REQ_FEED: {
			/* The reply's state names the feed's track, which the writer stops later only
			   if it is still the current one. */
			struct audiod_feed *feed = audiod_claim_feed(m->u.feed.feed);
			if (!feed)
				return -ECANCELED;
			interrupt_message(s);
			int r = player_open_feed(s->pl, feed, m->u.feed.start_ms, m->u.feed.play != 0);
			audiod_feed_unref(feed);
			player_status(s->pl, reply);
			*with_status = true;
			return r;
		}
		case AUDIOD_REQ_CAPTURE:
		case AUDIOD_REQ_CAPTURE_STOP: {
			struct audiod_capture *c = audiod_claim_capture(req->h.type, m->u.capture.capture);
			if (!c)
				return -ECANCELED;
			if (req->h.type == AUDIOD_REQ_CAPTURE_STOP) {
				player_capture_stop(s->pl, c);
			} else {
				struct audiod_status st;

				interrupt_message(s);
				player_status(s->pl, &st);
				if (!audiod_monitor_mix() || st.format == TAGS_FMT_MIDI)
					player_stop(s->pl);
				err = player_capture(s->pl, c);
			}
			audiod_capture_unref(c);
			return err;
		}
		case AUDIOD_REQ_MIDI_LEVEL:
			return player_midi_level(s->pl, m->u.value);
		case AUDIOD_REQ_CALL:
			if (!call_live(s))
				return -ENOTCONN;
			call_set(s, m->u.call.speaker < 0 ? s->call_speaker : m->u.call.speaker,
			        m->u.call.muted < 0 ? s->call_muted : m->u.call.muted);
			s->call_out = (uint8_t)call_output(s);
			__attribute__((fallthrough));
		case AUDIOD_REQ_STATUS:
			player_status(s->pl, reply);
			reply->flags |= s->pause_on_unplug ? AUDIOD_FLAG_PAUSE_ON_UNPLUG : 0;
			reply->flags |= s->ring.paused ? AUDIOD_FLAG_RINGING : 0;
			reply->flags |= s->call_speaker ? AUDIOD_FLAG_CALL_SPEAKER : 0;
			reply->flags |= s->call_muted ? AUDIOD_FLAG_CALL_MUTED : 0;
			reply->flags |= player_refused(s) ? AUDIOD_FLAG_BUSY : 0;
			reply->flags |= player_capturing(s->pl) ? AUDIOD_FLAG_NO_MIDI : 0;
			*with_status = true;
			return 0;
		case AUDIOD_REQ_FOCUS:
			if (m->u.focus.focus == AUDIOD_FOCUS_CALL)
				return -ENOTSUP;
			return m->u.focus.focus <= AUDIOD_FOCUS_BEEP ? 0 : -EINVAL;
		case AUDIOD_REQ_OPTIONS:
			s->pause_on_unplug = m->u.options.pause_on_unplug != 0;
			if (s->set)
				settings_set_bool(s->set, KEY_PAUSE_ON_UNPLUG, s->pause_on_unplug);
			return 0;
		default:
			return -ENOSYS;
	}
}

static void *service_main(void *arg) {
	struct service *s = arg;
	struct player_config pc = {0};
	int8_t custom[AUDIOD_EQ_BANDS] = {0};
	int err = 0;

	s->bus = bus_open(BUS_EP_AUDIOD, BUS_DEPTH_DEFAULT);
	if (!s->bus) {
		err = -errno;
		goto out;
	}
	s->set = settings_open(&audio_ns, s->cfg.settings_dir ? s->cfg.settings_dir : FW89_VAR_SETTINGS,
	        s->bus);
	pc.out = s->cfg.out;
	pc.out_ctx = s->cfg.out_ctx;
	pc.sink_returns = s->cfg.sink_returns;
	memcpy(pc.step_db10, s->cfg.step_db10, sizeof(pc.step_db10));
	pc.ring_ms = s->cfg.ring_ms;
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	/* RAM handsets stream from memory-mapped NOR. Eight 8 KiB blocks
	 * keep two file slots and read-ahead without reserving 256 KiB
	 * while the player is idle. Keep the entire PCM playback ring. */
	pc.cache_blocks = 8;
#endif
	pc.priorities = s->cfg.priorities;
	pc.event = on_event;
	pc.event_arg = s;
	s->pc = pc;
	err = player_create(&pc, &s->pl);
	if (err)
		goto out;
	int call_volume = s->set ? settings_get_int(s->set, KEY_CALL_VOLUME) : 0;
	if (!call_volume)
		call_volume = (int)s->cfg.call_volume;
	if (call_volume)
		player_set_call_volume(s->pl, (unsigned int)call_volume);
	if (s->set) {
		unsigned int preset = (unsigned int)settings_get_int(s->set, KEY_EQ);

		settings_get_blob(s->set, KEY_EQ_CUSTOM, custom, sizeof(custom));
		player_set_volume(s->pl, (unsigned int)settings_get_int(s->set, KEY_VOLUME));
		player_set_eq(s->pl, preset, custom);
		s->pause_on_unplug = settings_get_bool(s->set, KEY_PAUSE_ON_UNPLUG);
	} else {
		s->pause_on_unplug = true;
	}
	if (s->cfg.volume) {
		struct audiod_status st;

		player_status(s->pl, &st);
		s->cfg.volume(st.volume);
	}
	s->acc_last = s->acc_now = AUDIOD_OUT_SPEAKER;
	if (s->cfg.accessory) {
		/* Start on what is plugged in now. */
		int out = s->cfg.accessory(s->cfg.accessory_ctx);

		if (out >= 0) {
			s->acc_last = s->acc_now = out;
			player_set_output(s->pl, (unsigned int)out);
		}
	}
out:
	pthread_mutex_lock(&s->start_mu);
	s->start_err = err;
	s->started = true;
	pthread_cond_broadcast(&s->start_cv);
	pthread_mutex_unlock(&s->start_mu);
	if (err)
		return NULL;

	unsigned int poll = s->cfg.accessory_poll_ms ? s->cfg.accessory_poll_ms : 250;

	/* A call starting or ending comes with telephony's events: the loop looks at the call then. */
	bus_subscribe(s->bus, BUS_TOPIC_TELEPHONY);
	s->last_state_ms = s->last_poll_ms = s->last_busy_ms = now_ms();
	while (!s->quit) {
		struct bus_msg msg;
		struct audiod_status now;

		/* Playing or in a call, the accessory is polled and the state published; otherwise
		   nothing changes until a message comes (audiod_stop() sends one too), and the
		   accessory is read when a request comes (accessory_now()). A wired headset is
		   followed a while longer, for its button. */
		player_status(s->pl, &now);
		bool busy = now.state == AUDIOD_PLAYING || s->in_call || player_capturing(s->pl) ||
		            s->ring.on;
		if (busy)
			s->last_busy_ms = now_ms();
		bool headset = s->acc_now == AUDIOD_OUT_HEADSET && s->cfg.headset;
		bool watch = busy || (headset && now_ms() - s->last_busy_ms < WATCH_MS);
		uint32_t step = headset ? BUTTON_MS : poll;
		int n = bus_recv(s->bus, &msg, headset && watch ? BUTTON_MS : busy ? 100 : BUS_FOREVER);
		uint32_t t = now_ms();

		bool connected = s->cfg.call_active && s->cfg.call_active();
		if (connected != s->in_call) {
			s->in_call = connected;
			if (connected) {
				ring_halt(s);
				s->ring.paused = false;
				player_stop(s->pl);
				memset(s->pending, 0, sizeof(s->pending));
				if (!watch)
					accessory_now(s);
				call_route(s);
			} else {
				player_voice(s->pl, false, AUDIOD_OUT_EARPIECE, false);
			}
		}
		if (call_live(s))
			s->call_out = (uint8_t)call_output(s);
		else if (s->call_speaker || s->call_muted)
			call_set(s, false, false);
		if (n >= 0 && msg.h.kind == BUS_K_EVENT && msg.h.type == TELEPHONY_EVT_CALL &&
		        (size_t)n >= sizeof(struct telephony_call))
			call_changed(s, (const struct telephony_call *)(const void *)msg.data);
		if (n >= 0 && (msg.h.kind == BUS_K_REQUEST || msg.h.kind == BUS_K_CALL ||
		                      msg.h.kind == BUS_K_SEND)) {
			struct audiod_status st;

			if (!watch)
				accessory_now(s);
			bool with_status;
			int status = handle(s, &msg, (size_t)n, &st, &with_status);

			if (msg.h.kind != BUS_K_SEND)
				bus_reply(s->bus, &msg, status, with_status ? &st : NULL,
				        with_status ? sizeof(st) : 0);
		}
		if (watch && t - s->last_poll_ms >= step) {
			bool followed = t - s->last_poll_ms < FOLLOW_MS;

			s->last_poll_ms = t;
			poll_accessory(s, followed);
		}
		ring_step(s);
		struct audiod_status st;

		player_status(s->pl, &st);
		if (st.state == AUDIOD_PLAYING && t - s->last_state_ms >= 1000) {
			struct audiod_msg m = {0};

			s->last_state_ms = t;
			m.u.state = st;
			bus_publish(s->bus, BUS_TOPIC_PLAYBACK, AUDIOD_EVT_STATE, &m, sizeof(m.u.state));
		}
	}
	return NULL;
}

int audiod_start(const struct audiod_config *cfg) {
	struct service *s;
	int err;

	if (svc)
		return -EALREADY;
	if (!cfg->out)
		return -EINVAL;
	s = calloc(1, sizeof(*s));
	if (!s)
		return -ENOMEM;
	s->cfg = *cfg;
	pthread_mutex_init(&s->start_mu, NULL);
	pthread_cond_init(&s->start_cv, NULL);
	err = audiod_thread_start(&s->thread, "audiod", cfg->priorities ? AUDIOD_PRIO_SERVICE : 0,
	        AUDIOD_STACK_SERVICE, service_main, s);
	if (err) {
		free(s);
		return -err;
	}
	pthread_mutex_lock(&s->start_mu);
	while (!s->started)
		pthread_cond_wait(&s->start_cv, &s->start_mu);
	pthread_mutex_unlock(&s->start_mu);
	err = s->start_err;
	if (err) {
		pthread_join(s->thread, NULL);
		player_destroy(s->pl);
		if (s->set)
			settings_close(s->set);
		if (s->bus)
			bus_close(s->bus);
		free(s);
		return err;
	}
	svc = s;
	return 0;
}

void audiod_stop(void) {
	struct service *s = svc;

	if (!s)
		return;
	s->quit = true;
	bus_send(s->bus, BUS_EP_AUDIOD, 0, NULL, 0);
	pthread_join(s->thread, NULL);
	ring_halt(s);
	player_destroy(s->pl);
	if (s->set)
		settings_close(s->set);
	bus_close(s->bus);
	pthread_mutex_destroy(&s->start_mu);
	pthread_cond_destroy(&s->start_cv);
	free(s);
	svc = NULL;
}

int audiod_debug_stats(struct audiod_debug *out, bool reset) {
	struct player_stats st;

	if (!svc)
		return -ESRCH;
	player_get_stats(svc->pl, &st);
	if (reset)
		player_reset_stats(svc->pl);
	memset(out, 0, sizeof(*out));
	out->underruns = st.underruns;
	out->underrun_ms = st.underrun_ms;
	out->blocks = st.blocks;
	out->ring_min_ms = st.ring_min_ms;
	out->decode_us = st.decode_us;
	out->output_us = st.output_us;
	out->decoded_frames = st.decoded_frames;
	out->output_frames = st.output_frames;
	out->direct_frames = st.direct_frames;
	out->cache_hits = st.cache.hits;
	out->cache_misses = st.cache.misses;
	out->cache_reads = st.cache.reads;
	out->cache_max_wait_ms = st.cache.max_wait_ms;
	out->cache_ahead = st.cache.ahead_bytes;
	out->cache_error = st.cache.error;
	out->accessory_changes = svc->acc_changes;
	out->events_dropped = st.events_dropped;
	return 0;
}
