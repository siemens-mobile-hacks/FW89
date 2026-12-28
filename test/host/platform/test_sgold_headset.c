/* SPDX-License-Identifier: MIT */
/* The wired headset and tones on SGOLD (platform/dsp/sgold_headset.c, sgold_tone.c) on a fake DSP and PMIC, with the synthetic
 * scripts of test/host/tools/test_sgold_routes.py: which request each start, volume and stop makes. The
 * stocks' own scripts are compared there and in test/emu/sgold_headset.py. */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../lib/check.h"
#include "sgold_internal.h"

static struct fw89_board phone;
const uint8_t fw89_srt_tones[1];
static char events[1024];
static bool bus_dead, pins, locked, midi;
static unsigned int widened;

const struct fw89_board *fw89_board(void) {
	return &phone;
}

static void event(const char *fmt, ...) {
	size_t n = strlen(events);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(events + n, sizeof(events) - n, fmt, ap);
	va_end(ap);
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}
void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
	CHECK(!locked);
	locked = true;
}
void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
	CHECK(locked);
	locked = false;
}
void hal_msleep(uint32_t ms) {
	(void)ms;
}
bool sgold_ima_running(void) {
	return false;
}
bool dsp_midi_running(void) {
	return midi;
}
static int holds;
int dsp_power_hold(void) {
	holds++;
	return 0;
}
void dsp_power_release(void) {
	holds--;
}
int sgold_audio_scale(void) {
	event("scale ");
	return 0;
}
void sgold_mic_widen(uint16_t *words) {
	widened += words[0] == 0x2b;
}
int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t n) {
	CHECK(holds > 0); /* else the DSP's clock may be off */
	event("%u:%u.%x/%zu ", pipe, words[0], words[n > 3 ? 3 : 1], n);
	return 0;
}
bool hal_sgold_route_begin(uint8_t shadow[HAL_SGOLD_AUDIO_REGS]) {
	memset(shadow, 0, HAL_SGOLD_AUDIO_REGS);
	pins = !bus_dead;
	return !bus_dead;
}
bool hal_sgold_route_write(uint8_t reg, uint8_t value) {
	event("%02x=%02x ", reg, value);
	return !bus_dead;
}
bool hal_sgold_route_supply(bool on) {
	event("mic%d ", on);
	return !bus_dead;
}
void hal_sgold_route_end(void) {
	pins = false;
}
void hal_sgold_route_log(const char *what, int ret) {
	(void)what;
	(void)ret;
}

static int seen(int ret, const char *want) {
	if (strcmp(events, want))
		printf("got  %s\nwant %s\n", events, want);
	CHECK(strcmp(events, want) == 0);
	events[0] = 0;
	return ret;
}

#define RESET "2:42.1/2 mic0 50=b9 "
#define TONE  RESET "scale 2:43.0/4 2:42.1/2 2:40.5/5 "

static void test_tones(void) {
	static const int16_t block[9] = {7, 6491, 16384, 1, 2, 3, 4, 5, 6};
	struct audio_tone tone;

	midi = true;
	CHECK_INT(audio_route_tone_open(AUDIO_SPEAKER, 9, &tone), -EBUSY);
	midi = false;
	CHECK_INT(seen(audio_route_tone_close(), ""), 0);
	/* The stock's four levels, with 25 % each. */
	static const struct {
		uint8_t step, level;
	} steps[] = {{1, 1}, {2, 1}, {5, 2}, {9, 3}, {13, 4}, {16, 4}};
	for (unsigned int i = 0; i < 6; i++) {
		char want[80];
		snprintf(want, sizeof(want), TONE "50=%02x ", 0xa0 - 2 * steps[i].level);
		CHECK_INT(seen(audio_route_tone_open(AUDIO_EARPIECE, steps[i].step, &tone), want), 0);
		CHECK(tone.param[0] == 6491 && tone.param[1] == 16384 && tone.rate == 8000 && !tone.in_call);
		CHECK_INT(tone.volume, 25 * steps[i].level);
		CHECK_INT(holds, 1);
		CHECK_INT(seen(audio_route_tone(block), "2:43.195b/11 "), 0);
		CHECK_INT(seen(audio_route_tone_close(), RESET), 0);
		CHECK_INT(holds, 0);
	}
	/* In a call it is the call's graph and nothing is opened or closed. */
	CHECK_INT(audio_route_call(&(struct audio_call){.level = 3}), 0);
	events[0] = 0;
	CHECK_INT(seen(audio_route_tone_open(AUDIO_EARPIECE, 9, &tone), ""), 0);
	CHECK(tone.in_call && tone.volume == 10 && tone.param[0] == 2048 && tone.param[1] == 32767);
	CHECK_INT(seen(audio_route_tone_close(), ""), 0);
	CHECK_INT(audio_route_call(&(struct audio_call){0}), 0);
	events[0] = 0;
}

int main(void) {
	const uint8_t *gain;

	phone.name = "detected-generic";
	CHECK_INT(sgold_headset_steps(&gain), 0);
	CHECK_INT(seen(sgold_headset_play(true, false), ""), -ENOENT);

	/* The steps are the script's, found without touching anything. */
	phone.name = "sk65";
	CHECK_INT(sgold_headset_steps(&gain), 3);
	CHECK(gain[0] == 0xa0 && gain[1] == 0x9c && gain[2] == 0x98 && !pins);
	CHECK_INT(sgold_headset_steps(&gain), 3);

	holds = 1; /* the players' and the recorder's */
	/* A step before the start waits for it. */
	CHECK_INT(seen(sgold_headset_step(1), ""), 0);
	CHECK_INT(seen(sgold_headset_play(true, false),
	                  RESET "scale 2:43.10/4 4b=70 2:42.0/2 2:40.5/5 53=9c "), 0);
	CHECK(pins && sgold_route_level[0] == 40 && sgold_route_level[1] == 0x4000 && sgold_route_level[2] == 2);
	CHECK_INT(seen(sgold_headset_step(2), "2:40.5/5 53=98 "), 0);
	CHECK_INT(seen(sgold_headset_play(false, false), RESET), 0);
	CHECK(!pins);
	CHECK_INT(seen(sgold_headset_step(0), ""), 0);

	/* The synth, a mono headset, a sound that rings. */
	audio_route_headset(AUDIO_HEADSET_MONO);
	sgold_headset_rings(true);
	CHECK_INT(seen(sgold_headset_play(true, true),
	                  RESET "scale 2:43.20/4 2:43.6/4 4b=72 2:42.0/2 2:40.5/5 53=a0 "), 0);
	sgold_headset_rings(false);
	CHECK_INT(seen(sgold_headset_play(false, true), RESET), 0);

	/* The microphone, at 16 kHz made of the 8 kHz words. */
	CHECK_INT(seen(sgold_headset_record(true, false), RESET "scale 2:43.100/13 mic1 2:42.0/2 "), 0);
	CHECK(!widened);
	CHECK_INT(seen(sgold_headset_record(false, false), RESET), 0);
	CHECK_INT(seen(sgold_headset_record(true, true), RESET "scale 2:43.100/13 mic1 2:42.0/2 "), 0);
	CHECK(widened == 1);
	CHECK_INT(seen(sgold_headset_record(false, true), RESET), 0);

	holds = 0;
	test_tones();
	bus_dead = true;
	CHECK_INT(seen(sgold_headset_play(true, false), ""), -EIO);
	CHECK_INT(seen(sgold_headset_step(1), ""), 0);
	struct audio_tone tone;
	CHECK_INT(seen(audio_route_tone_open(AUDIO_HEADSET, 9, &tone), ""), -EIO);
	CHECK_INT(seen(audio_route_tone_close(), ""), 0);
	CHECK_INT(holds, 0);
	return check_result("test_sgold_headset");
}
