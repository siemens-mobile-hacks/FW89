/* SPDX-License-Identifier: MIT */
/* What both sides of AVRCP share: a player with a headset (audio.c) and a speaker with its sender
 * (remote.c). */
#pragma once

#include <bluetooth/audio.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AVRCP_REPLY = 336 }; /* seven attributes, their texts cut to it (attributes()) */
enum { AVRCP_HEADER = 13, LEVELS = 20 };
enum {
	CAPABILITIES = 0x10,
	ATTRIBUTES = 0x20,
	PLAY_STATUS = 0x30,
	REGISTER = 0x31,
	CONTINUE = 0x40,
	SET_VOLUME = 0x50,
	STATUS_CHANGED = 1,
	TRACK_CHANGED = 2,
	POSITION_CHANGED = 5,
	VOLUME_CHANGED = 13,
	PLAYING = 1,
	PAUSED = 2,
	CONTROL = 0, INQUIRE = 1, NOTIFY = 3,
	UNKNOWN = 8, ACCEPTED = 9, REJECTED = 10, STABLE = 12, CHANGED = 13, INTERIM = 15,
};

/* AVRCP's 0..127 and the player's 0..20. Up and back again is the same level. */
static inline unsigned player_level(unsigned volume) {
	return (volume * LEVELS + 63) / 127;
}

static inline unsigned absolute_level(unsigned level) {
	return (level * 127 + LEVELS / 2) / LEVELS;
}

/* A vendor dependent frame with the Bluetooth SIG's company ID. LABEL has the answer's bit already. */
int avrcp_metadata(uint8_t *out, unsigned label, unsigned type, unsigned pdu, const uint8_t *params, size_t n);

/* The user's level by the peer's hand: 0 when it is on its way to the player. */
int avrcp_set_level(unsigned level);
bool avrcp_has_levels(void);

/* Answers a command of the peer: frames, unit information and pass-through keys, those that TAKES
 * wants. METADATA answers the commands with the SIG's company ID; 0 for one that it doesn't know. */
int avrcp_target(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY],
        int (*metadata)(const uint8_t *p, size_t n, uint8_t *out), bool (*takes)(unsigned key));
