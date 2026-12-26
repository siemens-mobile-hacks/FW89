/* SPDX-License-Identifier: MIT */
/*
 * Audio routing through the stock script (platform/audio_route.h, D85): the image's own copy of
 * the phone's script, bundled at build time (D124); the players as its users; the
 * selectors from what plays; the interpreter's writes to the PMIC (hal_pmic_script_write) and
 * its DSP commands through the manager's pipes.
 *
 * Waits: open and close sleep through the script's waits (nothing plays yet or any more). A
 * volume change runs in the player's thread with the player's lock held, so its wait (the S75
 * speaker's 200 ms between DSET_VOL and the gain) suspends the request instead: the player's next
 * blocks go on and audio_route_poll() resumes it once the time is up. A change that comes
 * meanwhile is kept, the latest one per user, and runs after it.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/pmic_audio.h>
#include <hal/ringin.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "../audio/route_script.h"
#include "dsp_internal.h"
#include "sha256.h"
#include "stream.h"

/* The audio registers after the stock's boot and hal_pmic_audio_init() (tools/audio_scripts.py
 * BOOT_SHADOW): the gains muted, 44 with its mode bit, 42 = 04, 5A = 03. */
static const uint8_t boot_shadow[RS_PMIC_COUNT] = {[0x00] = 0x39,
        [0x01] = 0x39,
        [0x02] = 0x04,
        [0x04] = 0x79,
        [0x05] = 0x39,
        [0x10] = 0x39,
        [0x11] = 0x39,
        [0x13] = 0x39,
        [0x14] = 0x39,
        [0x1A] = 0x03};

#define GAIN_SPEAKER 0x50u /* fact 17: paths 4 and 5 */
#define GAIN_HEADSET 0x53u /* paths 7 and 8 */
#define GAIN_MASK    0x3Fu

struct user {
	bool open;
	uint8_t sel[RS_SELECTORS];
	int device;
	unsigned int pending_step; /* a volume change for after the suspended request, 0 for none */
};

static struct {
	hal_mutex_t lock;
	bool lock_ready;
	int state;
	const uint16_t *words;
	size_t n;
	uint16_t version;
	uint8_t sha256[SHA256_BYTES];
	struct rs_state rs;
	struct user users[AUDIO_ROUTE_USERS];
	bool wide_mic;      /* the request opens a 16 kHz recording */
	bool deferring;     /* waits suspend the request (a volume change) */
	uint64_t resume_us; /* when the suspended request goes on */
	bool off_pending;   /* the suspended request is "off": park the pins after it */
	uint32_t requests, errors;
	int last_error;
	uint16_t error_pos;
	uint8_t gain[2][AUDIO_VOLUME_STEPS];
} rt = {.state = -ENOENT};

/* --- The script ----------------------------------------------------------------------------- */

/* The image's own copy, bundled from the fullflash and checked against the phone's accepted
 * hashes (boards/<phone>.toml [audio]) at build time. */
static int find_script(void) {
	struct dsp_stock_entry e;
	int ret = dsp_bundled_entry(DSP_STOCK_AUDIO_SCRIPT, 0, &e);

	if (ret)
		return ret;
	if (((uintptr_t)e.data & 1u) || e.size < 2)
		return -EBADMSG;
	rt.words = (const uint16_t *)(const void *)e.data;
	rt.n = e.size / 2;
	memcpy(rt.sha256, e.sha256, sizeof(rt.sha256));
	return 0;
}

/* --- Callbacks ------------------------------------------------------------------------------ */

static int op_pmic(void *ctx, uint8_t reg, uint8_t value) {
	(void)ctx;
	int ret = hal_pmic_script_write(reg, value);

	if (ret < 0)
		hal_log(HAL_LOG_ERR, "audio: PMIC %02x = %02x failed (%d)", reg, value, ret);
	return ret;
}

/*
 * The SGOLD2's own voice converter: its part of DCONF_2S has 0x0060 in word 0 and BCON in word 3
 * (doc/hw/dsp-audio-el71.md, "Microphone"). The scripts set it to 16 kHz only for a headset's
 * microphone, so a 16 kHz recording from the phone's own takes the rate bits those requests have.
 * The S75 records through the PMIC's converter, which its script sets.
 */
#define AFE_PART    0x0060u
#define AFE_BCON    3u
#define AFE_TXSTART 0x0020u
#define AFE_16KHZ   0x0044u /* RXRATE 1, TXRATE */

static int op_dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t n) {
	uint16_t w[20];

	(void)ctx;
	if (rt.wide_mic && id == DSP_CMD_DCONF_2S && n > AFE_BCON && n <= sizeof(w) / sizeof(w[0]) &&
	        words[0] == AFE_PART && (words[AFE_BCON] & AFE_TXSTART)) {
		memcpy(w, words, n * sizeof(w[0]));
		w[AFE_BCON] |= AFE_16KHZ;
		words = w;
	}
	return dsp_audio_command((enum dsp_pipe)pipe, id, words, n);
}

static int op_wait(void *ctx, unsigned int ms) {
	(void)ctx;
	if (rt.deferring) {
		rt.resume_us = hal_time_us() + (uint64_t)ms * 1000u;
		return RS_SUSPEND;
	}
	hal_msleep(ms);
	return 0;
}

/*
 * The external amplifier client (doc/hw/audio-scripts.md facts 52, 56-59): only a car kit or the
 * Mobile Music Set registers one, and FW89 supports neither, so there is none and the request
 * goes on at once, as on the stock.
 */
static int op_ext(void *ctx, unsigned int op, unsigned int value) {
	static bool said;
	(void)ctx;
	if (!said)
		hal_log(HAL_LOG_DEBUG, "audio: external amplifier op %02x %u (no client)", op, value);
	said = true;
	return 0;
}

/*
 * Bit 2 of 42/43 (fact 51): the stock's PASIC starts the CAPCOM1 CC5 PWM on PM_RINGIN, silent at
 * its rest period, and stops it when the last of the two registers gives bit 2 up.
 */
static void op_vote(void *ctx, bool hold) {
	(void)ctx;
	if (hold) {
		int ret = hal_ringin_hold();

		if (ret < 0)
			hal_log(HAL_LOG_ERR, "audio: RINGIN PWM hold failed (%d)", ret);
	} else {
		hal_ringin_note(0);
		hal_ringin_release();
	}
}

static const struct rs_ops ops = {
        .pmic = op_pmic,
        .dsp = op_dsp,
        .wait_ms = op_wait,
        .ext = op_ext,
        .vote = op_vote,
};

/* --- Gains ---------------------------------------------------------------------------------- */

struct gain_probe {
	uint8_t reg;
	int value;
};

static int probe_pmic(void *ctx, uint8_t reg, uint8_t value) {
	struct gain_probe *g = ctx;

	if (reg == g->reg)
		g->value = value;
	return 0;
}

static int probe_dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *w, size_t n) {
	(void)ctx;
	(void)pipe;
	(void)id;
	(void)w;
	(void)n;
	return 0;
}

static int probe_wait(void *ctx, unsigned int ms) {
	(void)ctx;
	(void)ms;
	return 0;
}

static int probe_ext(void *ctx, unsigned int op, unsigned int value) {
	(void)ctx;
	(void)op;
	(void)value;
	return 0;
}

static const struct rs_ops probe_ops = {
        .pmic = probe_pmic,
        .dsp = probe_dsp,
        .wait_ms = probe_wait,
        .ext = probe_ext,
};

/* --- Selectors ------------------------------------------------------------------------------ */

static int sm_voice(unsigned int rate) {
	static const unsigned int rates[] = {
	        8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};

	for (unsigned int i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
		if (rates[i] == rate)
			return (int)i;
	return -1;
}

static unsigned int volume_sel(unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE)
		step = AUDIO_VOLUME_MUTE;
	if (step > AUDIO_VOLUME_STEPS)
		step = AUDIO_VOLUME_STEPS;
	return step - 1;
}

/* Fact 24 as the stock fills it for a media player: the format, the device (loudspeaker or
 * wired headset), the rate, the channels and the step. The device code is also what the ASP rule
 * looks at (fact 16). FW89 tells no mono headset apart (doc/hw/accessory.md), so a headset is the
 * stereo one, as the emulator's. */
static int fill(enum audio_route_user user, const struct audio_route_config *c,
        uint8_t sel[RS_SELECTORS], int *device) {
	const int rate = sm_voice(c->rate);

	if (rate < 0 || (c->channels != 1 && c->channels != 2) ||
	        (c->output != AUDIO_SPEAKER && c->output != AUDIO_HEADSET))
		return -EINVAL;
	memset(sel, 0, RS_SELECTORS);
	sel[RS_SEL_FORMAT - 1] = user == AUDIO_ROUTE_MIDI ? RS_FORMAT_SSE160 : RS_FORMAT_PCM0;
	if (user == AUDIO_ROUTE_CALL)
		sel[RS_SEL_FORMAT - 1] = RS_FORMAT_CALL;
	/* The stock sound recorder's request (doc/hw/audio-scripts.md fact 62). */
	if (user == AUDIO_ROUTE_RECORD) {
		sel[RS_SEL_FORMAT - 1] = RS_FORMAT_AMR;
		sel[RS_SEL_ACTION - 1] = RS_ACTION_RECORD;
	} else if (c->output == AUDIO_HEADSET) {
		sel[RS_SEL_ACTION - 1] = RS_ACTION_WIRED;
		sel[RS_SEL_WIRED_ACC - 1] = RS_WIRED_HSET_ST;
	} else {
		sel[RS_SEL_ACTION - 1] = RS_ACTION_SPEAKER;
	}
	sel[RS_SEL_VOLUME - 1] = (uint8_t)volume_sel(c->step);
	sel[RS_SEL_SM_VOICE - 1] = (uint8_t)rate;
	sel[RS_SEL_SAMPLE_CHN - 1] = c->channels == 2 ? RS_CHN_STEREO : RS_CHN_MONO;
	*device = sel[RS_SEL_ACTION - 1];
	return 0;
}

/* --- Requests ------------------------------------------------------------------------------- */

static int finished(int ret) {
	if (ret == RS_SUSPEND)
		return 0;
	if (ret < 0) {
		rt.errors++;
		rt.last_error = ret;
		rt.error_pos = rt.rs.pos;
		hal_log(HAL_LOG_ERR, "audio: routing request failed (%d) at script word 0x%04x", ret,
		        rt.rs.pos);
	}
	if (rt.off_pending && !rs_suspended(&rt.rs)) {
		rt.off_pending = false;
		hal_dsp_i2s_park();
	}
	return ret;
}

static int request(unsigned int entry, uint8_t sel[RS_SELECTORS], int device, bool defer) {
	rt.requests++;
	rt.deferring = defer;
	if (entry == RS_ON)
		hal_dsp_i2s_pins();
	rt.off_pending = entry == RS_OFF;
	return finished(rs_request(&rt.rs, entry, sel, device));
}

static void run_pending(void);

/* The suspended request, if any, run to its end now; then the volume changes kept meanwhile. */
static void complete(void) {
	while (rs_suspended(&rt.rs)) {
		const uint64_t now = hal_time_us();

		if (rt.resume_us > now)
			hal_msleep((uint32_t)((rt.resume_us - now + 999u) / 1000u));
		rt.deferring = false;
		finished(rs_resume(&rt.rs));
	}
	run_pending();
}

static int volume_request(struct user *u, unsigned int step) {
	uint8_t sel[RS_SELECTORS];

	u->sel[RS_SEL_VOLUME - 1] = (uint8_t)volume_sel(step);
	memcpy(sel, u->sel, sizeof(sel));
	return request(RS_CHANGE, sel, u->device, true);
}

static void run_pending(void) {
	for (unsigned int i = 0; i < AUDIO_ROUTE_USERS && !rs_suspended(&rt.rs); i++) {
		struct user *u = &rt.users[i];
		const unsigned int step = u->pending_step;

		if (!step)
			continue;
		u->pending_step = 0;
		if (u->open)
			volume_request(u, step);
	}
}

static unsigned int open_users(void) {
	unsigned int n = 0;

	for (unsigned int i = 0; i < AUDIO_ROUTE_USERS; i++)
		n += rt.users[i].open;
	return n;
}

int audio_route_ready(void) {
	return rt.state;
}

int audio_route_init(void) {
	int ret = hal_pmic_audio_init();

	if (ret < 0)
		return ret;
	if (!rt.lock_ready) {
		hal_mutex_init(&rt.lock);
		rt.lock_ready = true;
	}
	hal_mutex_lock(&rt.lock);
	uint64_t t0 = hal_time_us();

	rt.state = find_script();
	if (rt.state == 0 && rs_script_check(rt.words, rt.n) < 0)
		rt.state = -EBADMSG;
	if (rt.state == 0) {
		rt.version = rt.words[0];
		rs_init(&rt.rs, rt.words, rt.n, &ops, NULL, boot_shadow);
		for (unsigned int o = 0; o < 2; o++)
			for (unsigned int s = 0; s < AUDIO_VOLUME_STEPS; s++) {
				const struct audio_route_config c = {
				        (enum audio_output)o, 44100, 2, s + AUDIO_VOLUME_MUTE};
				struct gain_probe g = {o == AUDIO_HEADSET ? GAIN_HEADSET : GAIN_SPEAKER, -1};
				uint8_t sel[RS_SELECTORS];
				int device;

				fill(AUDIO_ROUTE_PCM, &c, sel, &device);
				if (rs_simulate(&rt.rs, RS_CHANGE, sel, device, &probe_ops, &g) < 0 || g.value < 0)
					rt.gain[o][s] = HAL_PMIC_GAIN_MUTE;
				else
					rt.gain[o][s] = (uint8_t)(g.value & GAIN_MASK);
			}
		hal_log(HAL_LOG_INFO,
		        "audio: routing script at 0x%08lx, %lu words, version %04x, sha256 "
		        "%02x%02x%02x%02x, in %lu ms",
		        (unsigned long)(uintptr_t)rt.words, (unsigned long)rt.n, rt.version, rt.sha256[0],
		        rt.sha256[1], rt.sha256[2], rt.sha256[3],
		        (unsigned long)((hal_time_us() - t0) / 1000u));
	} else {
		hal_log(HAL_LOG_WARN, "audio: no accepted routing script (%d): no playback", rt.state);
	}
	hal_mutex_unlock(&rt.lock);
	return 0;
}

#define LOCKED(call)                \
	do {                            \
		if (!rt.lock_ready)         \
			return -ENODEV;         \
		if (rt.state < 0)           \
			return rt.state;        \
		hal_mutex_lock(&rt.lock);   \
		int ret_ = (call);          \
		hal_mutex_unlock(&rt.lock); \
		return ret_;                \
	} while (0)

static int open_locked(enum audio_route_user user, const struct audio_route_config *c) {
	struct user *u = &rt.users[user];
	uint8_t sel[RS_SELECTORS];
	int device, ret;

	if (u->open || rt.users[AUDIO_ROUTE_CALL].open || (user == AUDIO_ROUTE_CALL && open_users()))
		return -EBUSY;
	if ((ret = fill(user, c, sel, &device)) < 0)
		return ret;
	complete();
	const unsigned int entry = open_users() ? RS_JOIN : RS_ON;

	memcpy(u->sel, sel, sizeof(sel));
	u->device = device;
	u->pending_step = 0;
	/* Open even when the request fails, so that the caller's close takes the path back. */
	u->open = true;
	rt.wide_mic = user == AUDIO_ROUTE_RECORD && c->rate == DSP_MIC_WIDE;
	ret = request(entry, sel, device, false);
	rt.wide_mic = false;
	return ret;
}

static int close_locked(enum audio_route_user user) {
	struct user *u = &rt.users[user];
	uint8_t sel[RS_SELECTORS];

	if (!u->open)
		return 0;
	u->pending_step = 0;
	complete();
	u->open = false;
	memcpy(sel, u->sel, sizeof(sel));
	return request(open_users() ? RS_LEAVE : RS_OFF, sel, u->device, false);
}

static int volume_locked(enum audio_route_user user, unsigned int step) {
	struct user *u = &rt.users[user];

	if (!u->open)
		return -EINVAL;
	if (rs_suspended(&rt.rs)) {
		u->pending_step = step;
		return 0;
	}
	return volume_request(u, step);
}

static int poll_locked(void) {
	if (rs_suspended(&rt.rs) && hal_time_us() >= rt.resume_us) {
		rt.deferring = true;
		finished(rs_resume(&rt.rs));
	}
	if (!rs_suspended(&rt.rs))
		run_pending();
	return 0;
}

int audio_route_open(enum audio_route_user user, const struct audio_route_config *config) {
	if ((unsigned int)user >= AUDIO_ROUTE_USERS)
		return -EINVAL;
	LOCKED(open_locked(user, config));
}

int audio_route_volume(enum audio_route_user user, unsigned int step) {
	if ((unsigned int)user >= AUDIO_ROUTE_USERS || step > AUDIO_VOLUME_STEPS)
		return -EINVAL;
	LOCKED(volume_locked(user, step < AUDIO_VOLUME_MUTE ? AUDIO_VOLUME_MUTE : step));
}

int audio_route_close(enum audio_route_user user) {
	if ((unsigned int)user >= AUDIO_ROUTE_USERS)
		return -EINVAL;
	LOCKED(close_locked(user));
}

static bool board_is(const char *name) {
	return strcmp(fw89_board()->name, name) == 0;
}

unsigned int audio_route_call_default(void) {
	return board_is("s75") ? 4 : 3;
}

/* Handset only. The stock Call script selects the earpiece with action 0 and SMVoice
 * Freq08 (doc/hw/audio-scripts.md facts 48-49). */
int audio_route_call(unsigned int level) {
	struct audio_route_config cfg = {
	        .output = AUDIO_SPEAKER, .rate = 8000, .channels = 1, .step = audio_call_step(level)};
	static bool connected; /* only audiod's output thread calls this */
	int ret;

	if (!level) {
		if (!connected)
			return 0;
		ret = audio_route_close(AUDIO_ROUTE_CALL);
		dsp_power_release();
		connected = false;
		return ret;
	}
	if (connected)
		return audio_route_volume(AUDIO_ROUTE_CALL, cfg.step);
	if (!board_is("el71") && !board_is("e71") && !board_is("s75"))
		return -ENOTSUP;
	if ((ret = dsp_power_hold()) < 0)
		return ret;
	ret = audio_route_open(AUDIO_ROUTE_CALL, &cfg);
	if (ret < 0) {
		audio_route_close(AUDIO_ROUTE_CALL);
		dsp_power_release();
		return ret;
	}
	connected = true;
	return 0;
}

/* Every SGOLD2 stock (E71, EL71, S68, S75) has the same key-click player on this generator
   (hw/pmic.md fact 44). */
int audio_route_key_click(void) {
	/* The click rewrites MONO_CONTROL from a read of it, so no script may write it in between. */
	if (!rt.lock_ready)
		return hal_pmic_key_click();
	hal_mutex_lock(&rt.lock);
	int ret = hal_pmic_key_click();
	hal_mutex_unlock(&rt.lock);
	return ret;
}

void audio_route_poll(void) {
	if (!rt.lock_ready || rt.state < 0 || !rs_suspended(&rt.rs))
		return;
	hal_mutex_lock(&rt.lock);
	poll_locked();
	hal_mutex_unlock(&rt.lock);
}

uint8_t audio_route_gain(enum audio_output output, unsigned int step) {
	if (rt.state < 0 || (output != AUDIO_SPEAKER && output != AUDIO_HEADSET) ||
	        step < AUDIO_VOLUME_MUTE || step > AUDIO_VOLUME_STEPS)
		return HAL_PMIC_GAIN_MUTE;
	return rt.gain[output][step - AUDIO_VOLUME_MUTE];
}

void audio_route_info(struct audio_route_info *info) {
	memset(info, 0, sizeof(*info));
	info->state = rt.state;
	if (!rt.lock_ready)
		return;
	hal_mutex_lock(&rt.lock);
	info->script = (uintptr_t)rt.words;
	info->words = (uint16_t)rt.n;
	info->version = rt.version;
	memcpy(info->sha256, rt.sha256, sizeof(info->sha256));
	for (unsigned int i = 0; i < AUDIO_ROUTE_USERS; i++)
		if (rt.users[i].open)
			info->users |= 1u << i;
	info->requests = rt.requests;
	info->errors = rt.errors;
	info->last_error = rt.last_error;
	info->error_pos = rt.error_pos;
	hal_mutex_unlock(&rt.lock);
}
