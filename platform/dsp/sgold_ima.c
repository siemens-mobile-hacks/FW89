/* SPDX-License-Identifier: MIT */
/* S66 mask 0602. See doc/hw/sgold-s66-dsp.md for mailbox and route evidence. */
#include <errno.h>
#include <string.h>

#include <board.h>
#ifndef FW89_RAMBOOT
#include <fw89_audio.h>
#endif
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>
#include <platform/sgold_resources.h>

#include "sgold_internal.h"
#include "sha256.h"

#define ROUTE_BEGIN 0x119d838
#define ROUTE_END 0x11a04de
#define CONFIG SGOLD_PIPE_CONFIG
#define OUTPUT SGOLD_PIPE_OUTPUT

#define QUEUE_SIZE 4
static uint16_t packets[QUEUE_SIZE][96];
static unsigned int head;
static volatile unsigned int count;
static volatile bool playing;
static bool running;
static bool attached;

#ifdef FW89_RAMBOOT
static const uint8_t *const route = (const uint8_t *)(FW89_FLASH_BASE + ROUTE_BEGIN);
#elif FW89_AUDIO_BUILTIN
_Static_assert(FW89_AUDIO_ROUTE_SIZE == ROUTE_END - ROUTE_BEGIN, "S66 embedded route size");
static const uint8_t *const route = FW89_AUDIO_ROUTE;
#else
static uint8_t route[ROUTE_END - ROUTE_BEGIN];
#endif

bool sgold_audio_route_ok(void) {
	static const uint8_t expected[SHA256_BYTES] = {
	        0x7a, 0x39, 0x9e, 0xc7, 0xc1, 0x1c, 0x4d, 0x65, 0x5f, 0x1b, 0x3e,
	        0x1d, 0x54, 0x23, 0xeb, 0xf3, 0xfb, 0xb0, 0xce, 0x1b, 0x0e, 0xf1,
	        0x1d, 0xb4, 0x10, 0xb8, 0x6c, 0x9d, 0x15, 0xf1, 0x07, 0x26};
	uint8_t digest[SHA256_BYTES];
	fw89_sha256(route, ROUTE_END - ROUTE_BEGIN, digest);
	return memcmp(digest, expected, sizeof(digest)) == 0;
}

#ifndef FW89_RAMBOOT
bool sgold_route_snapshot(void) {
#if !FW89_AUDIO_BUILTIN
	memcpy(route, (const void *)(FW89_FLASH_BASE + ROUTE_BEGIN), sizeof(route));
#endif
	return sgold_audio_route_ok();
}
#endif

int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t nwords) {
	unsigned base = pipe == CONFIG ? 0x21 : 0x3d;
	if (hal_dsp_flags() & pipe)
		return -EBUSY;
	hal_dsp_shared_write(base, words, nwords);
	hal_dsp_flags_set(pipe);
	hal_dsp_signal(pipe);
	uint64_t start = hal_time_us();
	while (hal_dsp_flags() & pipe)
		if (hal_time_us() - start >= 20000)
			return -ETIMEDOUT;
	return hal_dsp_shared_get(base) == (uint16_t)-words[0] ? 0 : -EIO;
}

static int table(uint16_t cmd, uint16_t selector, unsigned offset, unsigned length) {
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

/* The synth's differ from PCM's in the 2D buffer (640 words at 32 kHz), the 2B 602C parameters
 * instead of 6015's, the 612F filter and the clock words (doc/hw/sgold-s66-dsp.md "Stock MIDI"). */
int sgold_audio_setup(bool midi) {
	CHECK(SEND(OUTPUT, 0x19, 0, 0, 0, 0x7fff, 0, 0x7fff, 0));
	CHECK(SEND(CONFIG, 0x28, 0, 0, 5, 1));
	CHECK(SEND(CONFIG, 0x2a, 1));
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	CHECK(SEND(CONFIG, 0x24, 0, 0, 0));
	CHECK(SEND(CONFIG, 0x2d, 0x240, 0xda2d, 0, 0, 0, 0, 0, 8000));
	CHECK(table(0x25, 0, 0x119d838, 20));
	CHECK(table(0x2c, 0, 0x119d868, 14));
	CHECK(SEND(CONFIG, 0x29, 0x1b7a, 0x2000));
	CHECK(table(0x2c, 0, 0x11a04c2, 14));
	CHECK(table(0x2c, 0, 0x119d96e, 14));
	CHECK(SEND(CONFIG, 0x2b, 1, 1));
	if (midi) {
		CHECK(SEND(CONFIG, 0x2d, 640, 0x51bd, 1, 0, 0, 0, 0x403a, 32000));
		CHECK(table(0x2b, 0x602c, 0x11a04aa, 3));
	} else {
		CHECK(SEND(CONFIG, 0x2d, 320, 0x507d, 1, 0, 0, 0, 0x4035, 16000));
		CHECK(table(0x2b, 0x6015, 0x119ff24, 1));
	}
	/* 612F: a filter for the rate, the synth's following PCM's in the route. */
	CHECK(table(0x2b, 0x612f, midi ? 0x119ff50 : 0x119ff2a, 10));
	CHECK(table(0x2b, 0x6242, 0x119ff78, 18));
	CHECK(SEND(CONFIG, 0x2b, 3, 0x6343, 0, 0));
	CHECK(table(0x2b, 0x6446, 0x119ffa8, 18));
	CHECK(SEND(CONFIG, 0x2b, 3, 0x6547, 0, 0));
	CHECK(table(0x2b, 0x664a, 0x119eab4, 1));
	CHECK(SEND(CONFIG, 0x2b, 1, 0x6706));
	CHECK(SEND(CONFIG, 0x2b, 1, 0x803f));
	CHECK(sgold_audio_clock(CONFIG, false, midi));
	CHECK(SEND(CONFIG, 0x2a, 0));
	return SEND(CONFIG, 0x28, 0x4000, 0, 5, 5);
}

/* DSP consumes one buffer per 20 ms. A zero-step predictor and zero
 * nibbles hold zero when the player misses a deadline. */
static void refill(void) {
	static const uint16_t silence[96] = {
	        [1] = 22, [24] = 0xffff, [25] = 20,
	        [48] = 0xffff, [49] = 20, [72] = 0xffff, [73] = 20};
	playing = count != 0;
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

int sgold_audio_irq(bool on) {
	if (!attached) {
		CHECK(hal_dsp_irq_attach(1, request, NULL));
		attached = true;
	}
	hal_dsp_irq_enable(1, on);
	return 0;
}

static int start(void) {
	if (!sgold_audio_route_ok())
		return -EBADMSG;
	if (dsp_midi_running())
		return -EBUSY;
	CHECK(sgold_audio_irq(false));
	int ret = sgold_audio_setup(false);
	if (ret < 0 || !hal_s66_speaker(true)) {
		idle();
		return ret < 0 ? ret : -EIO;
	}
	refill();
	ret = clock_mode(OUTPUT, true);
	if (ret < 0) {
		clock_mode(OUTPUT, false);
		idle();
		hal_s66_speaker(false);
		return ret;
	}
	running = true;
	hal_dsp_irq_enable(1, true);
	return 0;
}

static int begin(void) {
	int ret = start();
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
	while ((count || playing) && hal_time_us() - start < 120000)
		hal_msleep(2);
	hal_dsp_irq_enable(1, false);
	running = false;
	bool timeout = count || playing;
	count = 0;
	int ret = clock_mode(OUTPUT, false);
	int reset = idle();
	bool muted = hal_s66_speaker(false);
	if (ret < 0)
		return ret;
	if (reset < 0)
		return reset;
	if (!muted)
		return -EIO;
	return timeout ? -ETIMEDOUT : 0;
}

int sgold_ima_write(const uint16_t packet[96]) {
	if (!running) {
		/* The first DSP request arrives after only 3 ms. A resampler can
		 * take longer than this to produce the next block. */
		head = 0;
		memcpy(packets[count], packet, sizeof(packets[0]));
		++count;
		return count == QUEUE_SIZE ? begin() : 0;
	}
	uint64_t began = hal_time_us();
	while (count == QUEUE_SIZE) {
		if (hal_time_us() - began >= 80000)
			return -ETIMEDOUT;
		hal_msleep(2);
	}
	/* The ISR can only consume a packet. The tail does not move until
	 * this writer publishes its copy. */
	hal_irqstate_t state = hal_irq_save();
	unsigned int tail = (head + count) % QUEUE_SIZE;
	hal_irq_restore(state);
	memcpy(packets[tail], packet, sizeof(packets[tail]));
	state = hal_irq_save();
	++count;
	hal_irq_restore(state);
	return 0;
}

int sgold_key_click(void) {
	return hal_sgold_key_click() ? 0 : -EIO;
}
