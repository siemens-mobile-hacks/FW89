/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phone's own stock routing script (doc/hw/audio-scripts.md "SGOLD"), which the build takes
 * from its fullflash (tools/sgold/routes.py): its requests for the headset (sgold_headset.c) and a
 * call's sound. An answered call, the loudspeaker and the microphone's switch are each
 * one "on" with other selectors, another volume is the script's volume request, the end "off".
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#define FW89_ROUTES_IMPLEMENTATION
#include <fw89_routes.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../audio/route_script.h"
#include "sgold_internal.h"

/* fw89_routes: a marker, the number of phones, for each its name, the name of the phone whose
 * script it gets, that script's place and length, then the scripts. */
#define TABLE 8u
struct route {
	char phone[6], from[6];
	uint16_t at, words;
};
_Static_assert(sizeof(struct route) == 16, "tools/sgold/routes.py pack()");

static struct rs_state rs;
static const struct route *script;

static const struct route *find(const char *phone) {
	const struct route *r = (const void *)(fw89_routes + TABLE + 1);

	for (unsigned int i = 0; i < fw89_routes[TABLE]; i++)
		if (strncmp(r[i].phone, phone, sizeof(r[i].phone)) == 0 &&
		        r[i].at + r[i].words <= FW89_ROUTES_WORDS)
			return &r[i];
	return NULL;
}

uint16_t sgold_route_level[5], sgold_route_generator[2];
static bool wide; /* sgold_route_request()'s */
static hal_mutex_t lock; /* a tone's thread sends its notes into a call's route */
static struct audio_call now;

static int op_pmic(void *ctx, uint8_t reg, uint8_t value) {
	(void)ctx;
	if (wide && reg == 0x59)
		value |= 0x03;
	return hal_sgold_route_write(reg, value) ? 0 : -EIO;
}

static int op_supply(void *ctx, bool on) {
	(void)ctx;
	return hal_sgold_route_supply(on) ? 0 : -EIO;
}

#define DSET_LEVEL 40
#define DSET_SCAL  41

static int op_dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t n) {
	uint16_t w[RS_DSP_MAX + 1] = {id};

	(void)ctx;
	if (id == DSET_SCAL)
		return sgold_audio_scale();
	memcpy(w + 1, words, n * sizeof(*words));
	if (id == DSET_LEVEL)
		memcpy(sgold_route_level, w, sizeof(sgold_route_level));
	if (wide)
		sgold_mic_widen(w);
	return sgold_transfer(1u << pipe, w, n + 1);
}

static int op_wait(void *ctx, unsigned int ms) {
	(void)ctx;
	hal_msleep(ms);
	return 0;
}

/* The external amplifier's client: only a car kit has one, which FW89 doesn't support. */
static int op_ext(void *ctx, unsigned int op, unsigned int value) {
	(void)ctx;
	(void)op;
	(void)value;
	return 0;
}

static void op_note(void *ctx, const char *what, unsigned int a, unsigned int b) {
	(void)ctx;
	if (!strcmp(what, "store21")) {
		sgold_route_generator[0] = (uint16_t)a;
		sgold_route_generator[1] = (uint16_t)b;
		return;
	}
	/* The recorder's words, 7FFF and five zeros on all phones: sgold_mic.c's start has them. */
	if (!strcmp(what, "store23") && a == 0x7fff && !b)
		return;
	hal_log(HAL_LOG_WARN, "audio: routing script: %s %x %x", what, a, b);
}

static const struct rs_ops ops = {.pmic = op_pmic,
        .dsp = op_dsp,
        .wait_ms = op_wait,
        .ext = op_ext,
        .supply = op_supply,
        .note = op_note};

static int init(void) {
	static const uint8_t none[RS_PMIC_COUNT];
	const char *phone = fw89_board()->name;

	if (script)
		return 0;
	const struct route *r = find(phone);
	if (!r || rs_script_check(fw89_routes + r->at, r->words) < 0) {
		hal_log(HAL_LOG_ERR, "audio: no routing script for the %s: no sound in calls and the headset", phone);
		return r ? -EBADMSG : -ENOENT;
	}
	const bool own = strncmp(r->phone, r->from, sizeof(r->from)) == 0;
	hal_log(own ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "audio: calls and headset by the routing script of %s%.6s's stock, %u words",
	        own ? "this phone's, the " : "ANOTHER phone, not this one's: the ", r->from, r->words);
	rs_init(&rs, fw89_routes + r->at, r->words, &ops, NULL, none);
	hal_mutex_init(&lock);
	script = r;
	return 0;
}

int sgold_route_request(unsigned int entry, uint8_t *sel, bool wide_mic, const char *what) {
	int ret = init();

	if (ret < 0)
		return ret;
	hal_mutex_lock(&lock);
	wide = wide_mic;
	/* The players and the recorder write registers of their own between two requests. */
	ret = hal_sgold_route_begin(rs.shadow) ? rs_request(&rs, entry, sel, RS_ASP_GIVEN) : -EIO;
	if (entry == RS_OFF)
		hal_sgold_route_end();
	hal_mutex_unlock(&lock);
	hal_sgold_route_log(what, ret);
	return ret;
}

int sgold_route_command(const uint16_t *words, size_t n) {
	hal_mutex_lock(&lock);
	const int ret = sgold_transfer(SGOLD_PIPE_CONFIG, words, n);
	hal_mutex_unlock(&lock);
	return ret;
}

bool sgold_call_on(void) {
	return now.level != 0;
}

int sgold_route_simulate(uint8_t *sel, const struct rs_ops *with, void *ctx) {
	const int ret = init();

	return ret < 0 ? ret : rs_simulate(&rs, RS_ON, sel, RS_ASP_GIVEN, with, ctx);
}

static int request(unsigned int entry, const struct audio_call *c) {
	uint8_t sel[RS_SELECTORS] = {
	        [RS_SG_DL_DEST - 1] = RS_SG_DL_SPEAKER,
	        [RS_SG_UL_SOURCE - 1] = RS_SG_UL_MIC,
	        [RS_SG_AUDIO_MODE - 1] = RS_SG_MODE_CALL,
	        [RS_SG_MMI_OPT - 1] = c->output == AUDIO_SPEAKER ? RS_SG_MMI_HANDSFREE : 0,
	        [RS_SG_MIC_MUTE - 1] = c->muted ? 0 : RS_SG_MIC_ON,
	        [RS_SG_VOL_SPEECH - 1] = (uint8_t)c->level,
	};
	char what[64];

	snprintf(what, sizeof(what), "audio: call %s, %s, level %u%s",
	        entry == RS_ON    ? "route"
	        : entry == RS_OFF ? "over"
	                          : "volume",
	        c->output == AUDIO_SPEAKER ? "loudspeaker" : "earpiece", c->level,
	        c->muted ? ", muted" : "");
	return sgold_route_request(entry, sel, false, what);
}

unsigned int audio_route_call_default(void) {
	return 3; /* the stocks start at 4 (S65, S66) or 2 (SK65, CX75) */
}

/* Only audiod's output thread calls this. */
int audio_route_call(const struct audio_call *call) {
	struct audio_call next = *call;
	int ret;

	if (next.level > AUDIO_CALL_LEVELS_SGOLD)
		next.level = AUDIO_CALL_LEVELS_SGOLD;
	if (!now.level && !next.level)
		return 0;
	/* No headset in calls yet: better on the earpiece than nowhere. */
	if (next.output == AUDIO_HEADSET)
		next.output = AUDIO_EARPIECE;
	if (next.level && (sgold_ima_running() || dsp_midi_running()))
		return -EBUSY;
	if (!next.level) {
		ret = request(RS_OFF, &now);
		now.level = 0;
		dsp_power_release();
		return ret;
	}
	/* From the route's start to its end, with layer 1's own hold or without (fw89 audio call). */
	if (!now.level && (ret = dsp_power_hold()) < 0)
		return ret;
	const bool volume = now.level && now.output == next.output && now.muted == next.muted;
	ret = request(volume ? RS_CHANGE : RS_ON, &next);
	now = next;
	if (ret < 0) {
		request(RS_OFF, &next);
		now.level = 0;
		dsp_power_release();
	}
	return ret;
}
