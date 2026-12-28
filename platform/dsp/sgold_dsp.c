/* SPDX-License-Identifier: MIT */
/* S66 0602 boot channel only. No 0801 patching, routing or RF commands.
 * See doc/hw/sgold-s66-dsp.md for the source and the address range. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#define FW89_AUDIO_IMPLEMENTATION
#include <fw89_audio.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>
#include <platform/power.h>

#include "dsp_internal.h"
#include "hang.h"
#include "sgold_internal.h"
#include "stream.h"

#define S66_MASK 0x0602
#define S66_STREAM_SIZE 9192
#define S66_RECORD_WORDS 256
#define PING_WORD 0x3a
#define READY_TIMEOUT_US 500000u /* after its stream */
#define STOP_TIMEOUT_US  1000u   /* the emulator's DSP takes 200 us */

static struct {
	hal_mutex_t lock;
	bool lock_ready, booted;
	/* With interrupts off, layer 1's change in the frame interrupt. */
	volatile bool stopped, resting; /* resting: layer 1's hold needs no clock at the moment */
	volatile unsigned int holds;
	unsigned int idle_frames;
	int state;
} dsp;

static const uint8_t s66_stream[][SHA256_BYTES] = {
        {0x63, 0xb5, 0x3f, 0x6e, 0x21, 0xd9, 0x67, 0x0d, 0x38, 0xa3, 0xf4, 0x69, 0xe7, 0x73,
                0xbb, 0xbe, 0xfa, 0xe2, 0xbc, 0x24, 0xcb, 0x68, 0x49, 0xe6, 0xf7, 0x49, 0x10, 0xff,
                0x86, 0x6a, 0x6f, 0xce},
};

static int send_record(const struct dsp_record *r, void *arg) {
	(void)arg;
	uint16_t words[S66_RECORD_WORDS];
	for (unsigned i = 0; i < r->count; ++i)
		words[i] = dsp_le16(r->data + 2 * i);
	return hal_dsp_boot_write((enum hal_dsp_boot)r->type, r->address, words, r->count);
}

static_assert(FW89_AUDIO_STREAM_SIZE == S66_STREAM_SIZE, "S66 embedded stream size");

static bool pick(const uint8_t *data, size_t size, const uint8_t (*accepted)[SHA256_BYTES],
        size_t count, struct dsp_stream *stream) {
	return dsp_stream_pick(data, size, S66_MASK, S66_RECORD_WORDS, accepted, count, stream) == 0;
}

/* The one this phone's stock loads (board data), if the build had a backup with it, else the S66's. */
static bool find_stream(struct dsp_stream *stream, bool *own) {
	const struct fw89_board *b = fw89_board();

	*own = pick(FW89_AUDIO_STREAM, S66_STREAM_SIZE, b->dsp_stream_sha256, b->dsp_stream_hashes, stream) ||
	       pick(FW89_DSP_STREAMS, FW89_DSP_STREAMS_SIZE, b->dsp_stream_sha256, b->dsp_stream_hashes,
	               stream);
	return *own || pick(FW89_AUDIO_STREAM, S66_STREAM_SIZE, s66_stream, 1, stream);
}

static int boot(bool again) {
	struct dsp_stream stream;
	bool own;
	if (!find_stream(&stream, &own))
		return -EBADMSG;

	uint16_t mask;
	int ret = again ? hal_dsp_reset(&mask) : hal_dsp_start(&mask);
	if (ret < 0)
		return ret;
	if (mask != S66_MASK)
		return -ENODEV;
	ret = dsp_stream_walk(&stream, send_record, NULL);
	if (ret < 0)
		return ret;
	ret = hal_dsp_boot_branch(stream.branch);
	if (ret < 0)
		return ret;
	hal_dsp_shared_fill(0, 0, 768);
	hal_log(HAL_LOG_INFO, "sgold: DSP mask %04x accepted %u records, branch %04x, stream %02x%02x%02x%02x%s",
	        mask, stream.records, stream.branch, stream.sha256[0], stream.sha256[1], stream.sha256[2],
	        stream.sha256[3], own ? "" : ": the S66's, this image has none of this phone's stock");
	return 0;
}

/* The 0602 has no filter of FW89's: the headphones' encoder runs on the ARM core. */
bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history, int16_t *bands, unsigned *cookie) {
	(void)pcm;
	(void)history;
	(void)bands;
	(void)cookie;
	return false;
}

/* Reads a word into the end of the configuration pipe's own area, which no command fills. */
static int ping(void) {
	return sgold_transfer_now(SGOLD_PIPE_CONFIG,
	        (const uint16_t[]){DSP_CMD_READ_DSP, HAL_DSP_SHARED_DSP, PING_WORD, 1}, 4);
}

/* Boots it and waits until the loaded code answers: a command that came before stays in the pipe. */
static int boot_and_ping(bool again) {
	int ret = boot(again);
	const uint64_t loaded = hal_time_us();

	if (ret < 0)
		return ret;
	do {
		hal_dsp_flags_clear(SGOLD_PIPE_CONFIG);
		ret = ping();
	} while (ret < 0 && hal_time_us() - loaded < READY_TIMEOUT_US);
	return ret;
}

/* dsp.lock held. What was set up on the DSP is gone; its users see dsp_restart_count(). */
static int recover(void) {
	const uint64_t start = hal_time_us();

	hal_dsp_irq_enable(1, false);
	hal_dsp_irq_enable(3, false);
	sgold_l1_idled = false;
	const int ret = boot_and_ping(true);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "dsp: restart after hang (%s) failed (%d): the DSP stays off",
		        dsp_restart_reason_name(dsp_hang.reason), ret);
		return ret;
	}
	dsp_hang_over(start);
	return 0;
}

bool sgold_dsp_unused(void) {
	return dsp.holds == (dsp.resting ? 1u : 0u);
}

bool sgold_dsp_stopped(void) {
	return dsp.stopped;
}

bool dsp_l1_alone(void) {
	return dsp.holds <= 1;
}

static void clock_on(void) {
	hal_irqstate_t s = hal_irq_save();

	if (dsp.stopped)
		hal_dsp_clock(true);
	dsp.stopped = false;
	hal_irq_restore(s);
}

/* False: layer 1 has woken up and needs it. */
static bool clock_off(void) {
	hal_irqstate_t s = hal_irq_save();
	const bool unused = sgold_dsp_unused();

	if (unused && !dsp.stopped) {
		hal_dsp_clock(false);
		dsp.stopped = true;
	}
	hal_irq_restore(s);
	return unused;
}

/* dsp.lock held: the stock's stop (doc/hw/sgold-s66-dsp.md "The DSP's clock"). */
static void stop(void) {
	static bool said;
	const uint64_t start = hal_time_us();
	int err = -EIO;

	if (dsp.stopped || !sgold_dsp_unused())
		return;
	if (!dsp_hang.hung) {
		err = sgold_l1_idle();
		if (err == -EBUSY)
			return;
		if (err == -ETIMEDOUT)
			dsp_hang_mark(DSP_RESTART_IDLE, 0, DSP_CMD_IDLE, "IDLE");
		while (!err && hal_dsp_active() && hal_time_us() - start < STOP_TIMEOUT_US)
			;
	}
	const bool ran = hal_dsp_active();
	if (!clock_off())
		return;
	if (err || ran || !said)
		hal_log(err || ran ? HAL_LOG_WARN : HAL_LOG_INFO, "dsp: clock off after %lu us, IDLE %d%s",
		        (unsigned long)(hal_time_us() - start), err, ran ? ", cut while it ran" : "");
	said = true;
}

/* Frame interrupt. The stock's layer 1 sends IDLE after a paging block and stops the clock in the same
 * interrupt; here the DSP has until the next one to take it. */
bool dsp_l1_rest(bool rest) {
	if (!rest) {
		dsp.resting = false;
		dsp.idle_frames = 0;
		clock_on();
		return false;
	}
	dsp.resting = dsp.holds != 0;
	if (dsp.stopped || dsp_hang.hung || !sgold_dsp_unused() || dsp_irq_pending(DSP_PIPE_RESERVED))
		return dsp.stopped;
	/* A DSP that just booted rests by itself, but the stocks stop none without IDLE. */
	if (!hal_dsp_active() && sgold_l1_idled) {
		dsp.idle_frames = 0;
		(void)clock_off();
	} else if (++dsp.idle_frames == 2) { /* a sound ended meanwhile: nobody has sent it */
		(void)dsp_irq_send(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0);
	}
	return dsp.stopped;
}

/* Boots the DSP once, wakes it, and boots it again when it has hung since. */
static int get_ready(bool hold) {
	bool restarted = false;
	hal_irqstate_t s = hal_irq_save();

	if (!dsp.lock_ready) {
		hal_mutex_init(&dsp.lock);
		dsp.lock_ready = true;
	}
	hal_irq_restore(s);
	hal_mutex_lock(&dsp.lock);
	const bool hung = dsp_hang.hung && dsp.state == 0;
	/* Counted first, so that layer 1's rest doesn't take the clock away in between. */
	s = hal_irq_save();
	dsp.holds++;
	hal_irq_restore(s);
	if (hold || hung)
		clock_on();
	if (!dsp.booted) {
		dsp.booted = true;
		dsp.state = boot_and_ping(false);
		dsp_hang.armed = dsp.state == 0;
	} else if (hung) {
		restarted = true;
		dsp.state = recover();
	}
	const int ret = dsp.state;
	if (!hold || ret < 0) {
		s = hal_irq_save();
		dsp.holds--;
		hal_irq_restore(s);
	}
	if (ret == 0)
		stop();
	else
		(void)clock_off();
	hal_mutex_unlock(&dsp.lock);
	if (restarted)
		dsp_hang_notify(ret == 0 ? DSP_EVENT_RESTARTED : DSP_EVENT_DEAD, dsp_hang.reason);
	return ret;
}

int dsp_init(void) {
	return get_ready(false);
}

int dsp_power_hold(void) {
	return get_ready(true);
}

/* As the stock, which stops the DSP after the last command of its last user, without a delay. */
void dsp_power_release(void) {
	hal_mutex_lock(&dsp.lock);
	hal_irqstate_t s = hal_irq_save();
	if (--dsp.holds == 0)
		dsp.resting = false;
	hal_irq_restore(s);
	stop();
	hal_mutex_unlock(&dsp.lock);
}

int dsp_check(void) {
	int ret = dsp_power_hold();

	if (ret < 0)
		return ret;
	ret = -ETIMEDOUT;
	for (unsigned int i = 0; i < DSP_HANG_TIMEOUTS && ret == -ETIMEDOUT && !dsp_hang.hung; i++)
		ret = ping();
	dsp_power_release();
	return dsp_hang.hung ? dsp_init() : ret;
}

void dsp_hang_log(void) {
	struct dsp_mic_stats mic;

	dsp_mic_get_stats(&mic);
	hal_log(HAL_LOG_ERR, "dsp: at the hang sound=%d midi=%d microphone=%lu com=%04x", sgold_ima_running(),
	        dsp_midi_running(), (unsigned long)mic.blocks, hal_dsp_flags());
}

#ifdef CONFIG_DEBUG_FEATURES
/* Interrupts off in a loop over the idle loop's first two words, at each stream's place
 * (doc/hw/sgold-s66-dsp.md "Restarting the DSP"). */
int dsp_debug_hang(void) {
	static const struct {
		size_t size;
		uint16_t at;
	} idle[] = {{S66_STREAM_SIZE, 0x00a9}, {8000, 0x00b6}, {8202, 0x00b6}};
	static const uint16_t loop[2] = {0x43c0, 0x57e0}; /* dint; brr -1 */
	struct dsp_stream stream;
	uint16_t at = 0x00a5; /* the C6V's */
	bool own;

	if (!find_stream(&stream, &own))
		return -EBADMSG;
	for (size_t i = 0; i < sizeof(idle) / sizeof(idle[0]); i++)
		if (stream.size == idle[i].size)
			at = idle[i].at;
	int ret = dsp_power_hold();
	if (ret < 0)
		return ret;
	hal_dsp_shared_write(PING_WORD, loop, 2);
	ret = sgold_transfer(SGOLD_PIPE_CONFIG, (const uint16_t[]){DSP_CMD_WRITE_PROG, PING_WORD, at, 2}, 4);
	dsp_power_release();
	return ret;
}
#endif
