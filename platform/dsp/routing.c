/* SPDX-License-Identifier: MIT */
/*
 * Audio routing through the stock script (platform/audio_route.h, D85): the script from the stock
 * region or, in a RAM boot, from the stock firmware itself; the players as its users; the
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

/* The script's header word 0x15..0x18 (fact 3), where a RAM boot searches for it. */
static const uint8_t format_words[] = {0x02, 0x00, 0x16, 0x00, 0x01, 0x00, 0x04, 0x00};
#define FORMAT_AT (0x15u * 2)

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
	bool deferring;     /* waits suspend the request (a volume change) */
	uint64_t resume_us; /* when the suspended request goes on */
	bool off_pending;   /* the suspended request is "off": park the pins after it */
	uint32_t requests, errors;
	int last_error;
	uint16_t error_pos;
	uint8_t gain[2][AUDIO_VOLUME_STEPS];
} rt = {.state = -ENOENT};

/* --- The script ----------------------------------------------------------------------------- */

/* One of the phone's accepted scripts (boards/<phone>.toml [audio]) at P. */
static bool accepted(const uint8_t *p, size_t size) {
	const struct fw89_board *b = fw89_board();
	uint8_t digest[SHA256_BYTES];

	for (size_t i = 0; i < b->audio_script_hashes; i++) {
		if (size < b->audio_script_words[i] * 2u)
			continue;
		fw89_sha256(p, b->audio_script_words[i] * 2u, digest);
		if (memcmp(digest, b->audio_script_sha256[i], SHA256_BYTES) == 0) {
			rt.words = (const uint16_t *)(const void *)p;
			rt.n = b->audio_script_words[i];
			memcpy(rt.sha256, digest, sizeof(rt.sha256));
			return true;
		}
	}
	return false;
}

#ifdef FW89_RAMBOOT
/*
 * The payload's own copy (D85: placed per phone at install time): tools/ramboot/mkram.py replaces
 * this placeholder with a stock region holding the accepted script of the build's base fullflash.
 * Without a base it stays the placeholder, which holds no entry. The marker's last word is the
 * size, so that mkram knows how much it may write.
 */
#define PAYLOAD_STOCK_SIZE 0x8000u
static const uint8_t payload_stock[PAYLOAD_STOCK_SIZE] __attribute__((aligned(256))) = {
        'F', 'W', '8', '9', '-', 'R', 'A', 'M', '-', 'S', 'T', 'O', 0x00, 0x80, 0x00, 0x00};

/* The first 4 bytes of the SHA-256 over the first listed length at P, as the log shows hashes. */
static uint32_t sha_prefix(const uint8_t *p, size_t size) {
	const struct fw89_board *b = fw89_board();
	uint8_t digest[SHA256_BYTES];
	const size_t n = b->audio_script_words[0] * 2u;

	if (size < n)
		return 0;
	fw89_sha256(p, n, digest);
	return (uint32_t)digest[0] << 24 | (uint32_t)digest[1] << 16 | (uint32_t)digest[2] << 8 |
	       digest[3];
}

/* RAM boot: the stock firmware's own script, at the board's address or wherever this version
 * keeps it; else the payload's copy. A firmware the owner patched may change bytes inside the
 * script (a louder speaker ladder): one line then says what was found, for the report. */
static int find_ramboot_script(void) {
	const uint8_t *area = (const uint8_t *)FW89_FLASH_FW_START;
	const size_t size = FW89_FLASH_STOCK_FW_SIZE;
	const uintptr_t hint = fw89_board()->audio_script_addr;
	const bool hint_in = hint >= (uintptr_t)area && hint - (uintptr_t)area < size;
	unsigned int matches = 0;
	uintptr_t first = 0;
	struct dsp_stock_entry e;

	if (hint_in && accepted((const uint8_t *)hint, size - (hint - (uintptr_t)area)))
		return 0;
	for (size_t at = 0; at + FORMAT_AT + sizeof(format_words) <= size; at += 2) {
		if (area[at + FORMAT_AT] != format_words[0] ||
		        memcmp(area + at + FORMAT_AT, format_words, sizeof(format_words)) != 0)
			continue;
		if (!matches++)
			first = (uintptr_t)(area + at);
		if (accepted(area + at, size - at))
			return 0;
	}
	/* Under the console's 160 characters: the searched area is the board's fw region. */
	hal_log(HAL_LOG_WARN,
	        "audio: firmware's script not accepted: at 0x%08lx sha256 %08lx; %u format matches, "
	        "first 0x%08lx sha256 %08lx (0x%x words)",
	        (unsigned long)hint,
	        (unsigned long)(hint_in ? sha_prefix((const uint8_t *)hint,
	                                          size - (hint - (uintptr_t)area))
	                                : 0),
	        matches, (unsigned long)first,
	        (unsigned long)(matches ? sha_prefix((const uint8_t *)first,
	                                          size - (first - (uintptr_t)area))
	                                : 0),
	        (unsigned int)fw89_board()->audio_script_words[0]);

	/* The compiler must read what mkram wrote, not the placeholder it was given. */
	const uint8_t *own = payload_stock;
	__asm__("" : "+r"(own));
	if (dsp_stock_entry(own, PAYLOAD_STOCK_SIZE, DSP_STOCK_AUDIO_SCRIPT, &e) != 0) {
		hal_log(HAL_LOG_WARN, "audio: the payload carries no script (built without a base "
		                      "fullflash)");
		return -ENOENT;
	}
	if (((uintptr_t)e.data & 1u) || !accepted(e.data, e.size)) {
		hal_log(HAL_LOG_WARN, "audio: the payload's script (from 0x%08lx) is not this phone's",
		        (unsigned long)e.from);
		return -EACCES;
	}
	hal_log(HAL_LOG_INFO, "audio: using the payload's script, from 0x%08lx of the build's base",
	        (unsigned long)e.from);
	return 0;
}
#endif

static int find_script(void) {
	struct dsp_stock_entry e;
	int ret;

	if (fw89_board()->audio_script_hashes == 0)
		return -ENOENT;
	/* One script per phone of the install file: the first that this board accepts. */
	unsigned n = 0;
	for (;; n++) {
		ret = dsp_stock_entry_nth((const uint8_t *)FW89_FLASH_STOCK_START, FW89_FLASH_STOCK_SIZE,
		        DSP_STOCK_AUDIO_SCRIPT, n, &e);
		if (ret != 0)
			break;
		if (((uintptr_t)e.data & 1u) == 0 && accepted(e.data, e.size))
			return 0;
	}
	if (ret == -ENOENT && n > 0)
		return -EACCES;
#ifdef FW89_RAMBOOT
	return find_ramboot_script();
#else
	return ret == -ENOENT ? -ENOENT : -EACCES;
#endif
}

/* --- Callbacks ------------------------------------------------------------------------------ */

static int op_pmic(void *ctx, uint8_t reg, uint8_t value) {
	(void)ctx;
	int ret = hal_pmic_script_write(reg, value);

	if (ret < 0)
		hal_log(HAL_LOG_ERR, "audio: PMIC %02x = %02x failed (%d)", reg, value, ret);
	return ret;
}

static int op_dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t n) {
	(void)ctx;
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
	(void)ctx;
	hal_log(HAL_LOG_DEBUG, "audio: external amplifier op %02x %u (no client)", op, value);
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
	if (c->output == AUDIO_HEADSET) {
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
	return request(entry, sel, device, false);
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

/* Handset only. The stock Call script selects the earpiece with action 0 and SMVoice
 * Freq08. The script counts volume from zero (doc/hw/audio-scripts.md facts 48-49). */
int audio_route_call(bool active) {
	const char *board = fw89_board()->name;
	struct audio_route_config cfg = {.output = AUDIO_SPEAKER, .rate = 8000, .channels = 1};
	static bool connected; /* only audiod's output thread calls this */
	int ret;

	if (connected == active)
		return 0;
	if (!active) {
		ret = audio_route_close(AUDIO_ROUTE_CALL);
		dsp_power_release();
		connected = false;
		return ret;
	}
	if (strcmp(board, "el71") == 0 || strcmp(board, "e71") == 0)
		cfg.step = 9;
	else if (strcmp(board, "s75") == 0)
		cfg.step = 13;
	else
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

/* The stock EL71 and S68 click on every key press; the S75's digit keys write nothing. */
int audio_route_key_click(void) {
	if (!fw89_board_is(FW89_PHONE_EL71) && !fw89_board_is(FW89_PHONE_S68))
		return -ENOTSUP;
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
