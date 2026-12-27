/* SPDX-License-Identifier: MIT */
#include "remote.h"
#include "speaker.h"
#include <platform/bluetooth.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
	ANSWER_MS = 500, /* the player sets the sender's level within this time */
	/* Android sends the level it remembers for this speaker as soon as it has registered. The
	 * phone's own is to stay: until then a level is answered with the phone's. */
	KEEP_MS = 2000,
};

static atomic_uint player; /* the player's level, told by its thread */
static atomic_bool linked;
static struct {
	bool known;      /* the sender has registered on this link */
	bool armed;      /* and waits for a change */
	bool correct;    /* it believes in a level that wasn't taken */
	bool setting;    /* its level is on the way to the player */
	uint8_t label, told;
	uint8_t asked;   /* the sender's last level, more exact than the player's */
	uint32_t keep_until, set_until;
} volume;

/* The sender's player. The worker's, but for the atomics and the keys. */
static struct {
	enum { ASK, ASKED, UNTOLD } watch; /* UNTOLD: the sender doesn't tell its state */
	bool known, plays; /* as it told */
	bool streams;
	bool held;         /* paused because audiod paused */
	uint8_t label, watch_label;
	uint8_t release;   /* the key whose press has gone out */
	int shown;
} sender = {.shown = -1};
static atomic_bool reachable, in_charge;
static atomic_uint feed_track;
static atomic_bool playing;
static atomic_int output_event = -1; /* the last of audiod's that the worker hasn't seen */
static void (*sender_changed)(void);
static pthread_mutex_t key_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t keys[4];
static unsigned key_count;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}

static bool before(uint32_t deadline) {
	return (int32_t)(deadline - now_ms()) > 0;
}

void bt_volume_level(unsigned level) {
	atomic_store(&player, level);
	if (atomic_load(&linked))
		platform_bt_kick();
}

/* Only zero is silent. */
static unsigned level_of(unsigned absolute) {
	unsigned level = player_level(absolute);
	return absolute && !level ? 1 : level;
}

/* The sender gets its own number back while the player has the level that it stands for. Rounded
 * to the player's steps it would move the sender's slider. */
static unsigned present(void) {
	unsigned level = atomic_load(&player);
	bool same = level_of(volume.asked) == level;
	if (same || !before(volume.set_until))
		volume.setting = false;
	return same || volume.setting ? volume.asked : absolute_level(level);
}

int bt_sender_state(void) {
	return atomic_load(&in_charge) ? atomic_load(&playing) : -1;
}

void bt_sender_handler(void (*changed)(void)) {
	sender_changed = changed;
}

static void announce(void) {
	atomic_store(&playing, sender.known ? sender.plays : sender.streams);
	int now = bt_sender_state();
	if (now == sender.shown)
		return;
	sender.shown = now;
	if (sender_changed)
		sender_changed();
}

int bt_sender_key(enum bt_media_key key) {
	int err = 0;
	pthread_mutex_lock(&key_lock);
	if (!atomic_load(&reachable))
		err = -ENOTCONN;
	else if (key_count == sizeof(keys))
		err = -EAGAIN;
	else
		keys[key_count++] = key;
	pthread_mutex_unlock(&key_lock);
	if (!err)
		platform_bt_kick();
	return err;
}

void bt_sender_took(uint32_t track) {
	atomic_store(&feed_track, track);
	atomic_store(&output_event, -1);
	atomic_store(&in_charge, true);
	sender.held = false;
}

void bt_sender_lost(uint32_t track) {
	if ((int32_t)(track - atomic_load(&feed_track)) > 0)
		atomic_store(&in_charge, false);
}

void bt_sender_output(uint32_t track, enum bt_output state) {
	if (track != atomic_load(&feed_track))
		return;
	/* The rest of a held feed that goes on can end at once. */
	if (state == BT_OUTPUT_STOPPED && atomic_load(&output_event) == BT_OUTPUT_PLAYING)
		return;
	atomic_store(&output_event, state);
	if (atomic_load(&reachable))
		platform_bt_kick();
}

void remote_stream(bool on) {
	sender.streams = on;
	announce();
}

void remote_outdone(void) {
	if (sender.known ? sender.plays : sender.streams)
		bt_sender_key(BT_PAUSE);
}

/* A sender that doesn't tell its state may not take keys either: its sound then goes on after the
 * phone's, as it would without a remote control. */
static void follow_output(void) {
	int state = atomic_exchange(&output_event, -1);
	if (state == BT_OUTPUT_PAUSED && !sender.held && sender.known && sender.plays) {
		sender.held = !bt_sender_key(BT_PAUSE);
		if (sender.held)
			speaker_hold();
	} else if ((state == BT_OUTPUT_PLAYING || state == BT_OUTPUT_STOPPED) && sender.held) {
		sender.held = false;
		if (state == BT_OUTPUT_PLAYING)
			bt_sender_key(BT_PLAY);
	}
}

static int send_key(uint8_t *out) {
	unsigned key = sender.release;
	if (key) {
		sender.release = 0;
	} else {
		pthread_mutex_lock(&key_lock);
		if (key_count) {
			key = keys[0];
			memmove(keys, keys + 1, --key_count);
		}
		pthread_mutex_unlock(&key_lock);
		if (!key)
			return 0;
		sender.release = key | 128;
		printf("bluetooth: key %02x to the sender\n", key);
		/* Its stream stays open for some seconds after a pause: no new Start then. */
		if (key == BT_PLAY)
			speaker_resume();
	}
	memcpy(out, (uint8_t[]){sender.label++ << 4, 0x11, 0x0e, CONTROL, 0x48, 0x7c, key, 0}, 8);
	return 8;
}

static int watch(uint8_t *out) {
	if (sender.watch != ASK)
		return 0;
	sender.watch = ASKED;
	sender.watch_label = sender.label++ << 4;
	return avrcp_metadata(out, sender.watch_label, NOTIFY, REGISTER, (uint8_t[]){STATUS_CHANGED, 0, 0, 0, 0}, 5);
}

static void sender_plays(unsigned status) {
	enum { FORWARD_SEEK = 3, REVERSE_SEEK };
	bool plays = status == PLAYING || status == FORWARD_SEEK || status == REVERSE_SEEK;
	if (!sender.known || plays != sender.plays)
		printf("bluetooth: the sender %s\n", plays ? "plays" : "has paused");
	if (plays && sender.known && !sender.plays)
		speaker_resume();
	sender.known = true;
	sender.plays = plays;
	announce();
}

static void response(const uint8_t *p, size_t n) {
	if (n >= 8 && p[5] == 0x7c && p[3] != ACCEPTED && !(p[6] & 128))
		printf("bluetooth: the sender doesn't take key %02x\n", p[6]);
	if (sender.watch != ASKED || (p[0] & 0xf0) != sender.watch_label)
		return;
	if (n >= AVRCP_HEADER + 2 && p[9] == REGISTER && p[13] == STATUS_CHANGED &&
	        (p[3] == INTERIM || p[3] == CHANGED)) {
		if (p[3] == CHANGED)
			sender.watch = ASK;
		sender_plays(p[14]);
	} else if ((p[0] & 1) || (n > 3 && (p[3] == UNKNOWN || p[3] == REJECTED))) {
		printf("bluetooth: the sender doesn't tell whether it plays\n");
		sender.watch = UNTOLD;
		sender.known = false;
		announce();
	}
}

static int reject(uint8_t *out, unsigned label, unsigned pdu, uint8_t why) {
	return avrcp_metadata(out, label, REJECTED, pdu, &why, 1);
}

static int set_volume(uint8_t *out, unsigned label, unsigned asked) {
	uint8_t now = present();
	if (volume.known && before(volume.keep_until)) {
		volume.correct = asked != now;
		printf("bluetooth: sender's volume %u, the phone keeps %u\n", asked, now);
	} else if (!avrcp_set_level(level_of(asked))) {
		volume.asked = volume.told = now = asked;
		volume.setting = true;
		volume.set_until = now_ms() + ANSWER_MS;
		printf("bluetooth: sender set volume %u, level %u\n", asked, level_of(asked));
	}
	return avrcp_metadata(out, label, ACCEPTED, SET_VOLUME, &now, 1);
}

static int metadata_command(const uint8_t *p, size_t n, uint8_t *out) {
	enum { INVALID_COMMAND, INVALID_PARAMETER };
	static const uint8_t company[] = {2, 1, 0, 0x19, 0x58}, events[] = {3, 1, VOLUME_CHANGED};
	unsigned label = (p[0] & 0xf0) | 2, pdu = p[9], size = p[11] << 8 | p[12];
	const uint8_t *param = p + AVRCP_HEADER;
	if (p[3] > NOTIFY)
		return 0;
	if (size > n - AVRCP_HEADER)
		return reject(out, label, pdu, INVALID_PARAMETER);
	if (pdu == CAPABILITIES && p[3] == INQUIRE) {
		if (size == 1 && *param == company[0])
			return avrcp_metadata(out, label, STABLE, pdu, company, sizeof(company));
		if (size == 1 && *param == events[0])
			return avrcp_metadata(out, label, STABLE, pdu, events, sizeof(events));
		return reject(out, label, pdu, INVALID_PARAMETER);
	}
	if (pdu == REGISTER && p[3] == NOTIFY) {
		if (size != 5 || *param != VOLUME_CHANGED)
			return reject(out, label, pdu, INVALID_PARAMETER);
		uint8_t now = present();
		if (!volume.known) {
			printf("bluetooth: sender follows the volume, now %u\n", now);
			volume.keep_until = now_ms() + KEEP_MS;
		}
		volume.known = volume.armed = true;
		volume.correct = false;
		volume.label = label;
		volume.told = now;
		atomic_store(&linked, true);
		return avrcp_metadata(out, label, INTERIM, pdu, (uint8_t[]){VOLUME_CHANGED, now}, 2);
	}
	if (pdu == SET_VOLUME && p[3] == CONTROL)
		return size == 1 ? set_volume(out, label, *param & 127) : reject(out, label, pdu, INVALID_PARAMETER);
	return reject(out, label, pdu, INVALID_COMMAND);
}

static bool amplifier_key(unsigned key) {
	return key == BT_VOLUME_UP || key == BT_VOLUME_DOWN;
}

int remote_command(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY]) {
	if (n >= 3 && (p[0] & 14) == 2) {
		response(p, n);
		return 0;
	}
	return avrcp_target(p, n, out, metadata_command, amplifier_key);
}

static int tell_volume(uint8_t *out) {
	uint8_t now = present();
	if (!volume.armed || (now == volume.told && !volume.correct))
		return 0;
	volume.armed = volume.correct = false;
	volume.told = now;
	printf("bluetooth: volume %u told to the sender\n", now);
	return avrcp_metadata(out, volume.label, CHANGED, REGISTER, (uint8_t[]){VOLUME_CHANGED, now}, 2);
}

int remote_poll(uint8_t *out) {
	atomic_store(&reachable, true);
	follow_output();
	int len = send_key(out);
	if (!len)
		len = tell_volume(out);
	return len ? len : watch(out);
}

unsigned remote_wait(void) {
	if (!volume.setting)
		return UINT_MAX;
	int32_t left = (int32_t)(volume.set_until - now_ms());
	return left > 0 ? left : 1;
}

void remote_closed(void) {
	memset(&volume, 0, sizeof(volume));
	atomic_store(&linked, false);
	pthread_mutex_lock(&key_lock);
	atomic_store(&reachable, false);
	key_count = 0;
	pthread_mutex_unlock(&key_lock);
	sender.watch = ASK;
	sender.known = sender.plays = sender.held = false;
	sender.release = 0;
	announce();
}

void remote_ended(void) {
	remote_closed();
	sender.streams = false;
	atomic_store(&in_charge, false);
	announce();
}
