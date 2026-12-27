/* SPDX-License-Identifier: MIT */
/* A call's sound on SGOLD (platform/dsp/sgold_call.c) on a fake DSP and PMIC with the synthetic
 * scripts of test/host/tools/test_sgold_routes.py: which request each change makes, and what can go
 * wrong. The stocks' own scripts are compared there and in test/emu/sgold_call_test.py. */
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
static char events[1024], logged[2048];
static bool playing, bus_dead, pins, locked;
static int dsp_fails; /* the command the DSP doesn't answer */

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
	size_t n = strlen(logged);
	va_list ap;
	(void)level;
	va_start(ap, fmt);
	vsnprintf(logged + n, sizeof(logged) - n, fmt, ap);
	va_end(ap);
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
	event("sleep%u ", (unsigned)ms);
}
bool sgold_ima_running(void) {
	return playing;
}
bool dsp_midi_running(void) {
	return false;
}
int sgold_audio_scale(void) {
	event("scale ");
	return 0;
}
void sgold_mic_widen(uint16_t *words) {
	(void)words;
}
static int holds;
int dsp_power_hold(void) {
	holds++;
	return 0;
}
void dsp_power_release(void) {
	holds--;
}
int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t n) {
	CHECK_INT(holds, 1); /* else the DSP's clock may be off */
	event("%u:%u.%x/%zu ", pipe, words[0], words[1], n);
	return words[0] == dsp_fails ? -ETIMEDOUT : 0;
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

static int call(unsigned int level, enum audio_output output, bool muted, const char *want) {
	events[0] = 0;
	int ret = audio_route_call(
	        &(struct audio_call){.level = level, .output = output, .muted = muted});
	if (strcmp(events, want))
		printf("got  %s\nwant %s\n", events, want);
	CHECK(strcmp(events, want) == 0);
	return ret;
}

#define RESET "2:42.1/2 mic0 50=b9 "
#define CHAIN "2:43.2/4 2:43.2/4 "

int main(void) {
	/* A phone that no script is for. */
	phone.name = "detected-generic";
	CHECK_INT(call(3, AUDIO_EARPIECE, false, ""), -ENOENT);
	CHECK(strstr(logged, "no routing script"));

	/* The SL65 without a dump of its own has the SK65's, and the log says so. */
	phone.name = "sl65";
	CHECK_INT(call(0, AUDIO_EARPIECE, false, ""), 0);
	playing = true;
	CHECK_INT(call(3, AUDIO_EARPIECE, false, ""), -EBUSY);
	playing = false;
	CHECK_INT(call(3, AUDIO_EARPIECE, false,
	                  RESET "scale 4b=10 " CHAIN "mic1 2:42.0/2 50=9d 2:40.4000/5 "),
	        0);
	CHECK(strstr(logged, "ANOTHER") && strstr(logged, "sk65") && pins);
	CHECK_INT(call(4, AUDIO_EARPIECE, false, "50=9c 2:40.4000/5 "), 0);
	/* Past the loudest is the loudest. */
	CHECK_INT(call(5, AUDIO_EARPIECE, false, "50=9c 2:40.4000/5 "), 0);
	CHECK(sgold_call_on() && sgold_route_generator[0] == 2048 && sgold_route_generator[1] == 32767);
	/* The loudspeaker and the microphone's switch: "on" alone. */
	CHECK_INT(call(4, AUDIO_SPEAKER, false,
	                  RESET "scale 4b=20 2:43.1/3 " CHAIN "mic1 2:42.0/2 50=9c 2:40.4000/5 "),
	        0);
	CHECK_INT(call(4, AUDIO_SPEAKER, true,
	                  RESET "scale 4b=20 2:43.1/3 " CHAIN "2:42.1/2 50=9c 2:40.4000/5 "),
	        0);
	/* With a headset in, the earpiece for now. */
	CHECK_INT(call(4, AUDIO_HEADSET, false,
	                  RESET "scale 4b=10 " CHAIN "mic1 2:42.0/2 50=9c 2:40.4000/5 "),
	        0);
	CHECK_INT(call(0, AUDIO_SPEAKER, true, RESET), 0);
	CHECK(!pins);
	CHECK_INT(call(0, AUDIO_SPEAKER, true, ""), 0);

	/* The DSP doesn't answer: everything off again, and the next call starts from nothing. */
	dsp_fails = 40;
	CHECK_INT(call(1, AUDIO_EARPIECE, true,
	                  RESET "scale 4b=10 " CHAIN "2:42.1/2 50=9f 2:40.4000/5 " RESET),
	        -ETIMEDOUT);
	CHECK(!pins);
	dsp_fails = 0;
	CHECK_INT(
	        call(1, AUDIO_EARPIECE, true, RESET "scale 4b=10 " CHAIN "2:42.1/2 50=9f 2:40.4000/5 "),
	        0);
	/* The PMIC neither: the stock restarts the phone, FW89 gives up the route. */
	bus_dead = true;
	CHECK_INT(call(1, AUDIO_SPEAKER, true, ""), -EIO);
	CHECK(!pins);
	bus_dead = false;
	CHECK_INT(call(0, AUDIO_SPEAKER, true, ""), 0);
	CHECK_INT(holds, 0);
	return check_result("test_sgold_call");
}
