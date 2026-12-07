/* SPDX-License-Identifier: MIT */
/*
 * Sound (fw89/audio.h): requests to audiod (doc/audiod.md, "Bus API") through the UI's endpoint
 * (sdk_port_bus()). The SDK's 15 volume steps are audiod's levels 0-20, rounded; without audiod
 * (host tests) the level is only kept here.
 */
#include <errno.h>
#include <string.h>

#include <audiod/audiod.h>
#include <bus/bus.h>

#include <fw89/audio.h>

#include "sdk_port.h"

#define CALL_MS 3000

static unsigned volume = 9;
static bool volume_known;
static unsigned tones = 8;

static unsigned to_audiod(unsigned level) {
	return (level * AUDIOD_VOLUME_MAX + FW89_VOLUME_MAX / 2) / FW89_VOLUME_MAX;
}

unsigned sdk_audio_volume_from(unsigned level) {
	return (level * FW89_VOLUME_MAX + AUDIOD_VOLUME_MAX / 2) / AUDIOD_VOLUME_MAX;
}

int sdk_audio_call(
        uint16_t type, const struct audiod_msg *m, size_t len, struct audiod_status *st) {
	struct bus *b = sdk_port_bus();
	if (!b)
		return -ENOSYS;
	int err = audiod_client_call(b, type, m, len, st, CALL_MS);
	return err == -ENOENT ? -ENOSYS : err;
}

int fw89_audio_open(const char *path, uint32_t start_ms, bool play) {
	struct bus *b = sdk_port_bus();
	if (!path || !*path)
		return -EINVAL;
	if (strlen(path) >= AUDIOD_PATH_MAX)
		return -ENAMETOOLONG;
	if (!b)
		return -ENOSYS;
	int err = audiod_client_open(b, path, 0, start_ms, play, CALL_MS);
	return err == -ENOENT ? -ENOSYS : err;
}

int fw89_audio_play(void) {
	return sdk_audio_call(AUDIOD_REQ_PLAY, NULL, 0, NULL);
}

int fw89_audio_pause(void) {
	return sdk_audio_call(AUDIOD_REQ_PAUSE, NULL, 0, NULL);
}

int fw89_audio_stop(void) {
	return sdk_audio_call(AUDIOD_REQ_STOP, NULL, 0, NULL);
}

int fw89_audio_seek(uint32_t ms) {
	struct audiod_msg m = {.u.value = ms};
	return sdk_audio_call(AUDIOD_REQ_SEEK, &m, sizeof(m.u.value), NULL);
}

void sdk_audio_from_status(const struct audiod_status *st, struct fw89_playback *out) {
	memset(out, 0, sizeof(*out));
	out->state = st->state == AUDIOD_PLAYING  ? FW89_PLAY_PLAYING
	             : st->state == AUDIOD_PAUSED ? FW89_PLAY_PAUSED
	                                          : FW89_PLAY_STOPPED;
	out->volume = (uint8_t)sdk_audio_volume_from(st->volume);
	out->eq = st->eq;
	out->headset = st->output == AUDIOD_OUT_HEADSET;
	out->track = st->track;
	out->position_ms = st->position_ms;
	out->duration_ms = st->duration_ms;
}

int fw89_audio_state(struct fw89_playback *out) {
	struct audiod_status st;
	int err = sdk_audio_call(AUDIOD_REQ_STATUS, NULL, 0, &st);
	if (err) {
		memset(out, 0, sizeof(*out));
		out->volume = (uint8_t)volume;
		return err;
	}
	sdk_audio_from_status(&st, out);
	volume = out->volume;
	volume_known = true;
	return 0;
}

int fw89_audio_set_volume(unsigned level) {
	if (level > FW89_VOLUME_MAX)
		return -ERANGE;
	volume = level;
	volume_known = true;
	struct audiod_msg m = {.u.volume = {.level = (int8_t)to_audiod(level)}};
	int err = sdk_audio_call(AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL);
	return err == -ENOSYS ? 0 : err;
}

unsigned fw89_audio_volume(void) {
	if (!volume_known) {
		struct fw89_playback p;
		fw89_audio_state(&p);
	}
	return volume;
}

void sdk_audio_volume_heard(unsigned level) {
	volume = level;
	volume_known = true;
}

int fw89_audio_set_eq(int eq) {
	if (eq < 0 || eq >= FW89_EQ_COUNT)
		return -ERANGE;
	struct audiod_msg m = {.u.eq = {.preset = (uint8_t)eq}};
	return sdk_audio_call(AUDIOD_REQ_EQ, &m, sizeof(m.u.eq), NULL);
}

int fw89_audio_beep(int beep) {
	if (beep < FW89_BEEP_KEY || beep > FW89_BEEP_WARNING)
		return -ERANGE;
	if (!tones)
		return 0;
	struct audiod_msg m = {.u.value = (uint32_t)beep | tones << 8};
	return sdk_audio_call(AUDIOD_REQ_BEEP, &m, sizeof(m.u.value), NULL);
}

void sdk_audio_set_tones(unsigned level) {
	tones = level > FW89_VOLUME_MAX ? FW89_VOLUME_MAX : level;
}

void sdk_audio_click(void) {
	struct bus *b = sdk_port_bus();
	struct audiod_msg m = {.u.value = (uint32_t)FW89_BEEP_KEY | tones << 8};
	if (b && tones)
		bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value));
}
