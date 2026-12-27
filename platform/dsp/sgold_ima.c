/* SPDX-License-Identifier: MIT */
/* S66 mask 0602. See doc/hw/sgold-s66-dsp.md for mailbox and route evidence. */
#include <errno.h>
#include <limits.h>
#include <string.h>

#include <board.h>
#include <fw89_audio.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "dsp_internal.h"
#include "hang.h"
#include "sgold_internal.h"

#define ROUTE_BEGIN 0x119d838
#define ROUTE_END 0x11a04de
#define LIMITER1 0x119ff78
#define LIMITER2 0x119ffa8
#define CONFIG SGOLD_PIPE_CONFIG
#define OUTPUT SGOLD_PIPE_OUTPUT

#define QUEUE_SIZE SGOLD_IMA_DEPTH
#define START SGOLD_IMA_LIVE /* packets before the DSP is started */
#define KEEP  1u /* never taken back: the DSP may be about to ask for it */
static uint16_t packets[QUEUE_SIZE][96];
static unsigned int head;
static volatile unsigned int count;
static volatile bool playing;
static unsigned int depth = QUEUE_SIZE;
static bool running;
static bool attached;
static bool filled;
static struct sgold_ima_stats stats;
static uint64_t last_request;
/* sgold_ima_write() finds the queue full for so long: the DSP is asked whether it runs; and when it does. */
#define CHECK_MS  80u
#define SILENT_MS 1000u
#define PROGRESS  64u /* requests between two starts of a player that only stopped */
static uint32_t restarts; /* dsp_restart_count() at the start */
static uint32_t asked, revived_at; /* the DSP's requests, ever and at the last revive() */
static bool revived;
static bool held; /* the DSP, from the output's set-up to its idle configuration */

_Static_assert(FW89_AUDIO_ROUTE_SIZE == ROUTE_END - ROUTE_BEGIN, "S66 embedded route size");
static const uint8_t *const route = FW89_AUDIO_ROUTE;

const uint8_t *sgold_route_words(unsigned int offset, unsigned int length) {
	return offset < ROUTE_BEGIN || offset > ROUTE_END - length * 2 ? NULL : route + (offset - ROUTE_BEGIN);
}

static bool flag_clears(unsigned int pipe) {
	const uint64_t start = hal_time_us();

	while (hal_dsp_flags() & pipe)
		if (hal_time_us() - start >= 20000)
			return !(hal_dsp_flags() & pipe);
	return true;
}

int sgold_transfer_now(unsigned int pipe, const uint16_t *words, size_t nwords) {
	const unsigned int base = pipe == CONFIG ? 0x21 : pipe == SGOLD_PIPE_CONTROL ? 0x05 : 0x3d;
	const unsigned int number = pipe >> 1;

	/* As the stock, a command waits for the one before it (doc/hw/sgold-s66-dsp.md "Restarting the DSP"). */
	if (!flag_clears(pipe)) {
		dsp_hang_timeout(number, words[0], "pipe never free");
		return -ETIMEDOUT;
	}
	hal_dsp_shared_write(base, words, nwords);
	/* Layer 1's frame interrupt signals its own pipe: no command of it inside this pulse. */
	hal_irqstate_t s = hal_irq_save();
	hal_dsp_flags_set(pipe);
	hal_dsp_signal(pipe);
	hal_irq_restore(s);
	if (!flag_clears(pipe)) {
		dsp_hang_timeout(number, words[0], "flag not cleared");
		return -ETIMEDOUT;
	}
	dsp_hang_answer(number);
	return hal_dsp_shared_get(base) == (uint16_t)-words[0] ? 0 : -EIO;
}

int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t nwords) {
	return dsp_hang.hung ? -EIO : sgold_transfer_now(pipe, words, nwords);
}

int sgold_route_table(uint16_t cmd, uint16_t selector, unsigned offset, unsigned length) {
	uint16_t words[24] = {cmd, length + 1, selector};
	unsigned prefix = cmd == 0x2b ? 3 : 1;
	if (length > 21 || offset < ROUTE_BEGIN || offset > ROUTE_END - length * 2)
		return -EINVAL;
	memcpy(words + prefix, route + (offset - ROUTE_BEGIN), length * 2);
	return sgold_transfer(CONFIG, words, prefix + length);
}

/* The synth's clock words follow the PCM ones' table (1040 for 1020: 32 kHz). */
int sgold_audio_clock(unsigned int pipe, bool on, bool midi) {
	uint16_t words[12] = {0x25};
	memcpy(words + 1, route + ((midi ? 0x119e96c : 0x119e92e) - ROUTE_BEGIN), sizeof(words) - 2);
	words[3] = on ? 3 : 0;
	words[10] = fw89_board()->mic_clock; /* the player's too (doc/hw/sgold-board-facts.md fact 36) */
	return sgold_transfer(pipe, words, 12);
}

static int clock_mode(unsigned pipe, bool on) {
	return sgold_audio_clock(pipe, on, false);
}

#define SEND(pipe, ...) sgold_transfer(pipe, (const uint16_t[]){__VA_ARGS__}, \
        sizeof((const uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t))

int sgold_audio_idle(void) {
	int ret = SEND(CONFIG, 0x28, 0, 0, 5, 1);
	if (ret < 0)
		return ret;
	return SEND(CONFIG, 0x2d, 0x240, 0xda2d, 0, 0, 0, 0, 0, 8000);
}

static int idle(void) {
	return sgold_audio_idle();
}

#define CHECK(expr) do { int result = (expr); if (result < 0) return result; } while (0)

/* The chain's equaliser (doc/hw/sgold-board-facts.md fact 36): the S66's, or FW89's own for a phone
 * whose stock has another. */
static int equaliser(bool midi) {
	const uint16_t (*own)[10] = fw89_board()->speaker_filter;
	uint16_t words[13] = {0x2b, 11, 0x612f};

	/* The S66's is a filter for the rate, the synth's following PCM's in the route. */
	if (!own)
		return sgold_route_table(0x2b, 0x612f, midi ? 0x119ff50 : 0x119ff2a, 10);
	memcpy(words + 3, own[midi], sizeof(own[0]));
	return sgold_transfer(CONFIG, words, 13);
}

/* Two limiters, or for a stock with one the second in the first's place with the first's threshold at
 * word 7. Bits 8-12 of a record's header number it. */
static int limiters(uint16_t *next) {
	uint16_t words[21] = {0x2b, 19, 0x6242};

	*next = 0x6600;
	if (fw89_board()->speaker_limiters == 2) {
		CHECK(sgold_route_table(0x2b, 0x6242, LIMITER1, 18));
		CHECK(SEND(CONFIG, 0x2b, 3, 0x6343, 0, 0));
		CHECK(sgold_route_table(0x2b, 0x6446, LIMITER2, 18));
		return SEND(CONFIG, 0x2b, 3, 0x6547, 0, 0);
	}
	*next = 0x6400;
	memcpy(words + 3, route + (LIMITER2 - ROUTE_BEGIN), 18 * 2);
	memcpy(words + 3 + 7, route + (LIMITER1 + 7 * 2 - ROUTE_BEGIN), 2);
	CHECK(sgold_transfer(CONFIG, words, 21));
	return SEND(CONFIG, 0x2b, 3, 0x6343, 0, 0);
}

int sgold_audio_reset(void) {
	CHECK(SEND(OUTPUT, 0x19, 0, 0, 0, 0x7fff, 0, 0x7fff, 0));
	CHECK(SEND(CONFIG, 0x28, 0, 0, 5, 1));
	CHECK(SEND(CONFIG, 0x2a, 1));
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	CHECK(SEND(CONFIG, 0x24, 0, 0, 0));
	CHECK(SEND(CONFIG, 0x2d, 0x240, 0xda2d, 0, 0, 0, 0, 0, 8000));
	CHECK(sgold_route_table(0x25, 0, 0x119d838, 20));
	return sgold_route_table(0x2c, 0, 0x119d868, 14);
}

/* The synth's differ from PCM's in the 2D buffer (640 words at 32 kHz), the 2B 602C parameters
 * instead of 6015's, the 612F filter and the clock words (doc/hw/sgold-s66-dsp.md "Stock MIDI"). */
int sgold_audio_setup(bool midi) {
	CHECK(sgold_audio_reset());
	CHECK(sgold_audio_scale());
	CHECK(sgold_route_table(0x2c, 0, 0x11a04c2, 14));
	CHECK(sgold_route_table(0x2c, 0, 0x119d96e, 14));
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	if (midi) {
		CHECK(SEND(CONFIG, 0x2d, 640, 0x51bd, 1, 0, 0, 0, 0x403a, 32000));
		CHECK(sgold_route_table(0x2b, 0x602c, 0x11a04aa, 3));
	} else {
		CHECK(SEND(CONFIG, 0x2d, 320, 0x507d, 1, 0, 0, 0, 0x4035, 16000));
		CHECK(sgold_route_table(0x2b, 0x6015, 0x119ff24, 1));
	}
	CHECK(equaliser(midi));
	uint16_t next;
	CHECK(limiters(&next));
	CHECK(sgold_route_table(0x2b, next | 0x4a, 0x119eab4, 1));
	CHECK(SEND(CONFIG, 0x2b, 1, (next + 0x100) | 0x06));
	CHECK(SEND(CONFIG, 0x2b, 1, 0x803f));
	CHECK(sgold_audio_clock(CONFIG, false, midi));
	CHECK(SEND(CONFIG, 0x2a, 0));
	return SEND(CONFIG, 0x28, fw89_board()->speaker_level, 0, 5, 5);
}

/* DSP consumes one buffer per 20 ms. A zero-step predictor and zero
 * nibbles hold zero when the player misses a deadline. */
static void refill(void) {
	static const uint16_t silence[96] = {
	        [1] = 22, [24] = 0xffff, [25] = 20,
	        [48] = 0xffff, [49] = 20, [72] = 0xffff, [73] = 20};
	uint64_t now = hal_time_us();
	if (last_request && now - last_request > stats.longest_us)
		stats.longest_us = (unsigned int)(now - last_request);
	last_request = now;
	stats.requests++;
	asked++;
	playing = count != 0;
	stats.empty += !playing;
	if (filled && count < stats.low)
		stats.low = count;
	hal_dsp_shared_write(0x22d, playing ? packets[head] : silence, 96);
	if (playing) {
		head = (head + 1) % QUEUE_SIZE;
		--count;
	}
	hal_dsp_flags_set(0x200);
}

static void request(int irq, void *arg) {
	(void)irq;
	(void)arg;
	if (running)
		refill();
	else
		sgold_midi_request();
}

bool sgold_ima_running(void) {
	return running || count;
}

bool dsp_pcm_running(void) {
	return sgold_ima_running();
}

int sgold_audio_irq(bool on) {
	if (!attached) {
		CHECK(hal_dsp_irq_attach(1, request, NULL));
		attached = true;
	}
	hal_dsp_irq_enable(1, on);
	return 0;
}

static void let_go(void) {
	if (held)
		dsp_power_release();
	held = false;
}

static enum audio_output output;

void sgold_audio_output(enum audio_output to, bool rings) {
	output = to;
	sgold_headset_rings(rings);
}

int sgold_output_open(bool midi) {
	if (output == AUDIO_HEADSET)
		return sgold_headset_play(true, midi);
	CHECK(sgold_audio_setup(midi));
	return hal_s66_speaker_rate(true, midi) ? 0 : -EIO;
}

int sgold_output_close(void) {
	if (output == AUDIO_HEADSET)
		return sgold_headset_play(false, false);
	const int ret = idle();
	const bool muted = hal_s66_speaker(false);

	return ret < 0 ? ret : muted ? 0 : -EIO;
}

static int start(void) {
	if (dsp_midi_running())
		return -EBUSY;
	CHECK(dsp_power_hold()); /* restarts one that hung meanwhile */
	held = true;
	int ret = sgold_audio_irq(false);
	if (ret == 0)
		ret = sgold_output_open(false);
	if (ret < 0) {
		sgold_output_close();
		let_go();
		return ret;
	}
	if (!revived) {
		stats = (struct sgold_ima_stats){.low = UINT_MAX};
		revived_at = asked - PROGRESS;
	}
	revived = false;
	restarts = dsp_restart_count();
	filled = false;
	last_request = 0;
	refill();
	ret = clock_mode(OUTPUT, true);
	if (ret < 0) {
		clock_mode(OUTPUT, false);
		sgold_output_close();
		let_go();
		return ret;
	}
	running = true;
	hal_dsp_irq_enable(1, true);
	return 0;
}

static int begin(void) {
	const uint32_t before = dsp_restart_count();
	int ret = start();

	/* Its own commands may be the first that a hung DSP leaves unanswered. */
	if (ret < 0 && ret != -EBUSY && dsp_check() == 0 && dsp_restart_count() != before)
		ret = start();
	if (ret < 0)
		count = 0;
	return ret;
}

int sgold_ima_stop(void) {
	if (!running) {
		if (!count)
			return 0;
		/* A beep or very short clip may never fill the queue. */
		CHECK(begin());
	}
	uint64_t start = hal_time_us();
	while ((count || playing) && hal_time_us() - start < (QUEUE_SIZE + 2) * 20000)
		hal_msleep(2);
	hal_dsp_irq_enable(1, false);
	running = false;
	bool timeout = count || playing;
	count = 0;
	int ret = clock_mode(OUTPUT, false);
	int closed = sgold_output_close();
	let_go();
	if (ret < 0)
		return ret;
	if (closed < 0)
		return closed;
	return timeout ? -ETIMEDOUT : 0;
}

void sgold_ima_stats(struct sgold_ima_stats *out) {
	*out = stats;
}

void sgold_ima_low_reset(void) {
	stats.low = UINT_MAX;
}

void sgold_ima_depth(unsigned int packets_max) {
	depth = packets_max;
}

/* No request for a while: a hung DSP is restarted (doc/dsp-manager.md), and the player set up again from the
 * next packets, also when the DSP runs but has stopped asking. False: it hasn't played since the last time. */
static bool revive(uint32_t silent_ms) {
	const int err = dsp_check();
	const bool restarted = restarts != dsp_restart_count();

	if (err < 0 || (!restarted && silent_ms < SILENT_MS))
		return err == 0;
	if (!restarted && asked - revived_at < PROGRESS)
		return false;
	hal_log(HAL_LOG_WARN, "dsp: no sound for %lu ms, %s: the player starts over", (unsigned long)silent_ms,
	        restarted ? "the DSP was restarted" : "the DSP runs");
	hal_dsp_irq_enable(1, false);
	running = false;
	count = 0;
	revived_at = asked;
	revived = true;
	stats.requests += silent_ms / 20;
	stats.empty += silent_ms / 20;
	if (!restarted)
		clock_mode(OUTPUT, false);
	sgold_output_close();
	let_go();
	return true;
}

int sgold_ima_write(const uint16_t packet[96]) {
	const uint64_t since = hal_time_us();
	while (running && count >= depth) {
		const uint32_t ms = (uint32_t)((hal_time_us() - since) / 1000);
		if (ms >= CHECK_MS && !revive(ms))
			return -ETIMEDOUT;
		if (running)
			hal_msleep(2);
	}
	if (!running) {
		/* The first DSP request arrives after only 3 ms. A resampler can
		 * take longer than this to produce the next block. */
		head = 0;
		memcpy(packets[count], packet, sizeof(packets[0]));
		++count;
		return count == START ? begin() : 0;
	}
	/* The ISR can only consume a packet. The tail does not move until
	 * this writer publishes its copy. */
	hal_irqstate_t state = hal_irq_save();
	unsigned int tail = (head + count) % QUEUE_SIZE;
	hal_irq_restore(state);
	memcpy(packets[tail], packet, sizeof(packets[tail]));
	state = hal_irq_save();
	filled |= ++count == depth;
	hal_irq_restore(state);
	return 0;
}

unsigned int sgold_ima_queued(void) {
	return running ? count : 0;
}

unsigned int sgold_ima_take_back(unsigned int max) {
	hal_irqstate_t state = hal_irq_save();
	unsigned int n = running && count > KEEP ? count - KEEP : 0;

	if (n > max)
		n = max;
	count -= n;
	filled &= !n;
	hal_irq_restore(state);
	return n;
}

bool sgold_audio_has_speaker(void) {
	return hal_sgold_has_speaker();
}

unsigned int sgold_audio_steps(const uint8_t **gain) {
	return hal_sgold_speaker_steps(gain);
}

int sgold_audio_step(unsigned int step) {
	if (output == AUDIO_HEADSET) {
		const int ret = sgold_headset_step(step);
		sgold_midi_regain();
		return ret;
	}
	return hal_sgold_speaker_step(step) ? 0 : -EIO;
}

int sgold_key_click(void) {
	return hal_sgold_key_click() ? 0 : -EIO;
}
