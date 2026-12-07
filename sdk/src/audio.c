/* SPDX-License-Identifier: MIT */
/*
 * Sound (fw89/audio.h). audiod (T5.2) isn't in the firmware yet: requests return -ENOSYS, and the
 * volume level is kept here, where the volume keys and the overlay read it. T5.2 sends these as
 * its bus requests through the UI's endpoint (sdk_port_bus()).
 */
#include <errno.h>
#include <string.h>

#include <fw89/audio.h>

static unsigned volume = 9;

int fw89_audio_open(const char *path, uint32_t start_ms, bool play) {
	(void)path;
	(void)start_ms;
	(void)play;
	return -ENOSYS;
}

int fw89_audio_play(void) {
	return -ENOSYS;
}

int fw89_audio_pause(void) {
	return -ENOSYS;
}

int fw89_audio_stop(void) {
	return -ENOSYS;
}

int fw89_audio_seek(uint32_t ms) {
	(void)ms;
	return -ENOSYS;
}

int fw89_audio_state(struct fw89_playback *out) {
	memset(out, 0, sizeof(*out));
	out->volume = (uint8_t)volume;
	return -ENOSYS;
}

int fw89_audio_set_volume(unsigned level) {
	if (level > FW89_VOLUME_MAX)
		return -ERANGE;
	volume = level;
	return 0;
}

unsigned fw89_audio_volume(void) {
	return volume;
}

int fw89_audio_set_eq(int eq) {
	if (eq < 0 || eq >= FW89_EQ_COUNT)
		return -ERANGE;
	return -ENOSYS;
}

int fw89_audio_beep(int beep) {
	(void)beep;
	return -ENOSYS;
}
