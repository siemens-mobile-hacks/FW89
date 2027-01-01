/* SPDX-License-Identifier: MIT */
/*
 * Sound (fw89/audio.h): requests to audiod (doc/audiod.md, "Bus API") through the UI's endpoint
 * (sdk_port_bus()). The SDK's 15 volume steps are audiod's levels 0-20, rounded; without audiod
 * (host tests) the level is only kept here.
 */
#include <fw89/ui.h>
#include <errno.h>
#include <string.h>

#include <audiod/audiod.h>
#include <audiod/capture.h>
#ifdef FW89_SDK_BLUETOOTH
#include <bluetooth/audio.h>
#endif
#include <bus/bus.h>

#include <fw89/audio.h>

#include "sdk_port.h"

#define CALL_MS 3000

static unsigned volume = 9;
static bool volume_known;
static unsigned tones = 8;
#define SLIDER_OPEN_HZ  1760
#define SLIDER_CLOSE_HZ 880
#define SLIDER_MS       40
static unsigned call_volume; /* 0: not heard yet */
static unsigned call_levels = AUDIOD_CALL_VOLUME_MAX;

/* audiod's last error of a file or the output: its status has none, only its event. */
static struct {
	uint32_t track;
	int32_t error;
} last_error;

unsigned sdk_audio_volume_to(unsigned level) {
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

unsigned sdk_audio_stock_tones(void) {
	struct audiod_status st;
	return sdk_audio_call(AUDIOD_REQ_STATUS, NULL, 0, &st) ? 0 : st.stock_tones;
}

static uint32_t opened; /* the last track fw89_audio_play_file() started */

int fw89_audio_play_file(const char *path, uint32_t start_ms) {
	struct bus *b = sdk_port_bus();
	if (!path || !*path)
		return -EINVAL;
	if (strlen(path) >= AUDIOD_PATH_MAX)
		return -ENAMETOOLONG;
	if (!b)
		return -ENOSYS;
	struct audiod_open open = {.play = true, .start_ms = start_ms};
	struct audiod_status st;
	int err = audiod_client_open_slot(b, path, &open, &st, CALL_MS);
	if (!err)
		opened = st.track;
	return err == -ENOENT ? -ENOSYS : err;
}

int fw89_audio_resume(void) {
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
	out->state = st->state == AUDIOD_PLAYING  ? FW89_PLAYBACK_PLAYING
	             : st->state == AUDIOD_PAUSED ? FW89_PLAYBACK_PAUSED
	                                          : FW89_PLAYBACK_STOPPED;
	out->volume = (uint8_t)sdk_audio_volume_from(st->volume);
	out->equalizer = st->eq;
	out->headset = st->output == AUDIOD_OUT_HEADSET;
	out->track_id = st->track;
	out->position_ms = st->position_ms;
	out->duration_ms = st->duration_ms;
	/* A stop then leaves track 0, which is no return to the failed one. */
	if ((int32_t)(st->track - last_error.track) > 0)
		last_error.error = 0;
}

void sdk_audio_error_heard(uint32_t track, int32_t error) {
	last_error.track = track;
	last_error.error = error;
}

/* A file that didn't open leaves the status at the track before it. */
int32_t sdk_audio_error_at(uint32_t track) {
	return (int32_t)(track - last_error.track) > 0 ? 0 : last_error.error;
}

uint8_t sdk_audio_player_state(const struct fw89_playback *p, uint8_t queue) {
	return queue != FW89_PLAYBACK_STOPPED || p->track_id == opened ? p->state : FW89_PLAYBACK_STOPPED;
}

int sdk_sender_state(const struct fw89_playback *p, uint8_t queue) {
#ifdef FW89_SDK_BLUETOOTH
	if (bt_sender_state() >= 0 && sdk_audio_player_state(p, queue) == FW89_PLAYBACK_PLAYING)
		bt_sender_lost(p->track_id);
	return bt_sender_state();
#else
	(void)p;
	(void)queue;
	return -1;
#endif
}

int fw89_audio_query_playback(struct fw89_playback *out) {
	struct audiod_status st;
	int err = sdk_audio_call(AUDIOD_REQ_STATUS, NULL, 0, &st);
	if (err) {
		memset(out, 0, sizeof(*out));
		out->volume = (uint8_t)volume;
		return err;
	}
	sdk_audio_from_status(&st, out);
	out->error = sdk_audio_error_at(out->track_id);
	volume = out->volume;
	volume_known = true;
	return 0;
}

int fw89_audio_set_volume(unsigned level) {
	if (level > FW89_VOLUME_MAX)
		return -ERANGE;
	volume = level;
	volume_known = true;
	struct audiod_msg m = {.u.volume = {.level = (int8_t)sdk_audio_volume_to(level)}};
	int err = sdk_audio_call(AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL);
	return err == -ENOSYS ? 0 : err;
}

unsigned sdk_audio_volume_step(int delta) {
	int level = (int)volume + delta;
	if (level < 0 || level > FW89_VOLUME_MAX)
		return volume;
	struct bus *b = sdk_port_bus();
	struct audiod_msg m = {.u.volume = {.level = (int8_t)sdk_audio_volume_to(level)}};
	if (!volume_known) {
		/* The first playback event can still be in flight at boot. */
		m.u.volume.level = -1;
		m.u.volume.delta = delta;
	}
	if (!b || !bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume))) {
		volume = level;
		volume_known = true;
	}
	return volume;
}

unsigned sdk_audio_call_volume_step(int delta, unsigned *levels) {
	struct bus *b = sdk_port_bus();
	struct audiod_status st;
	struct audiod_msg m = {.u.volume = {.call = 1}};

	if (!call_volume) {
		call_volume = 3;
		if (sdk_audio_call(AUDIOD_REQ_STATUS, NULL, 0, &st) == 0 && st.call_volume) {
			call_volume = st.call_volume;
			call_levels = st.call_levels;
		}
	}
	*levels = call_levels;
	int level = (int)call_volume + delta;
	if (level < 1 || level > (int)call_levels)
		return call_volume;
	m.u.volume.level = (int8_t)level;
	if (!b || !bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume)))
		call_volume = (unsigned)level;
	return call_volume;
}

int sdk_audio_call_volume_reset(void) {
	struct audiod_msg m = {.u.volume = {.call = 1}};
	call_volume = 0;
	int err = sdk_audio_call(AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL);
	return err == -ENOSYS ? 0 : err;
}

int sdk_audio_call_set(bool *speaker, bool *muted) {
	struct audiod_msg m = {.u.call = {*speaker, *muted}};
	struct audiod_status st;
	int err = sdk_audio_call(AUDIOD_REQ_CALL, &m, sizeof(m.u.call), &st);
	if (!err) {
		*speaker = st.flags & AUDIOD_FLAG_CALL_SPEAKER;
		*muted = st.flags & AUDIOD_FLAG_CALL_MUTED;
	}
	return err == -ENOSYS ? 0 : err;
}

unsigned fw89_audio_volume(void) {
	if (!volume_known) {
		struct fw89_playback p;
		fw89_audio_query_playback(&p);
	}
	return volume;
}

bool sdk_audio_volume_heard(unsigned level) {
	bool other = !volume_known || volume != level;
	volume = level;
	volume_known = true;
	return other;
}

int fw89_audio_set_equalizer(enum fw89_equalizer eq) {
	if ((unsigned)eq >= FW89_EQUALIZER_COUNT)
		return -ERANGE;
	struct audiod_msg m = {.u.eq = {.preset = (uint8_t)eq}};
	return sdk_audio_call(AUDIOD_REQ_EQ, &m, sizeof(m.u.eq), NULL);
}

int fw89_audio_play_system_sound(enum fw89_system_sound beep) {
	if ((unsigned)beep > FW89_SYSTEM_SOUND_WARNING)
		return -ERANGE;
	struct bus *b = sdk_port_bus();
	struct audiod_msg m = {.u.value = (uint32_t)beep | tones << 8};
	if (b && tones)
		bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value));
	return 0;
}

void sdk_audio_set_tones(unsigned level) {
	tones = level > FW89_VOLUME_MAX ? FW89_VOLUME_MAX : level;
}

void sdk_audio_slider(bool closed) {
	struct audiod_msg m = {
	        .u.value = AUDIOD_TONE(closed ? SLIDER_CLOSE_HZ : SLIDER_OPEN_HZ, SLIDER_MS, tones)};
	struct bus *b = sdk_port_bus();
	if (b && tones)
		bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_TONE, &m, sizeof(m.u.value));
}

void sdk_audio_click(void) {
	fw89_audio_play_system_sound(FW89_SYSTEM_SOUND_KEY);
}

_Static_assert(FW89_MICROPHONE_BLOCK_MAX_SAMPLES == AUDIOD_CAPTURE_BLOCK_MAX, "capture block");

int fw89_microphone_start(unsigned rate, unsigned buffer_ms, fw89_microphone **out) {
	if (rate != FW89_MICROPHONE_RATE_8K && rate != FW89_MICROPHONE_RATE_16K)
		return -ENOTSUP;
	if (!out)
		return -EINVAL;
	unsigned blocks = (buffer_ms + 19) / 20;
	struct audiod_capture *c = audiod_capture_create(rate, blocks < 2 ? 2 : blocks);
	if (!c)
		return -ENOMEM;
	struct audiod_msg m = {.u.capture.capture = (uint64_t)(uintptr_t)c};
	int err = sdk_audio_call(AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL);
	if (err) {
		audiod_capture_unref(c);
		return err;
	}
	*out = (fw89_microphone *)c;
	return 0;
}

int fw89_microphone_read(fw89_microphone *c, int timeout_ms, uint64_t *t_us, int16_t *pcm, size_t cap) {
	if (!c || !pcm)
		return -EINVAL;
	return audiod_capture_read((struct audiod_capture *)c, pcm, cap, t_us, timeout_ms);
}

unsigned fw89_microphone_lost_blocks(fw89_microphone *c) {
	return c ? audiod_capture_dropped((struct audiod_capture *)c) : 0;
}

int fw89_microphone_stop(fw89_microphone *c) {
	if (!c)
		return -EINVAL;
	struct audiod_msg m = {.u.capture.capture = (uint64_t)(uintptr_t)c};
	int err = audiod_capture_shutdown((struct audiod_capture *)c)
	                  ? 0
	                  : sdk_audio_call(AUDIOD_REQ_CAPTURE_STOP, &m, sizeof(m.u.capture), NULL);
	audiod_capture_end((struct audiod_capture *)c, 0);
	audiod_capture_unref((struct audiod_capture *)c);
	return err;
}
