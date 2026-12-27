/* SPDX-License-Identifier: MIT */
#include "remote.h"
#include <platform/bluetooth.h>
#include <limits.h>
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
	return avrcp_target(p, n, out, metadata_command, amplifier_key);
}

int remote_poll(uint8_t *out) {
	uint8_t now = present();
	if (!volume.armed || (now == volume.told && !volume.correct))
		return 0;
	volume.armed = volume.correct = false;
	volume.told = now;
	printf("bluetooth: volume %u told to the sender\n", now);
	return avrcp_metadata(out, volume.label, CHANGED, REGISTER, (uint8_t[]){VOLUME_CHANGED, now}, 2);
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
}
