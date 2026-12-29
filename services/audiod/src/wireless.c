/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <bluetooth/audio.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>

#include "audiod/helix.h"
#include "lead.h"
#include "report.h"
#include "wireless.h"

static atomic_bool local;
static unsigned rate_on;
static struct lead lead;
static atomic_uint sent_until; /* in ms, for the decoder's thread: what was sent is heard until then */
static bool goes_on;
static bool raw_aac;
static struct aac_gain *aac_gain;
static unsigned level_now;
static uint16_t digital_gain;

/* What the others leave of the output thread's time is waiting for the decoder. */
static struct {
	uint64_t samples, dsp, queue, idle;
	uint64_t full_at; /* the player waits for room since then, 0: it doesn't */
	struct cpu_snapshot cpu;
} meter;

uint64_t wireless_now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

void wireless_local(void *ctx, bool on) {
	(void)ctx;
	atomic_store(&local, on);
}

unsigned wireless_rate(void) {
	return atomic_load(&local) ? 0 : bt_audio_rate();
}

unsigned wireless_aac_limit(void) {
	return atomic_load(&local) ? 0 : bt_aac_limit();
}

uint16_t wireless_gain(unsigned level, uint16_t trim) {
	static unsigned saved = ~0u;
	if (!wireless_rate())
		return trim;
	level_now = level;
	if (saved != level) {
		digital_gain = audio_wireless_gain(level);
		saved = level;
	}
	return bt_audio_gain(level, digital_gain);
}

uint16_t wireless_gain_now(void) {
	return wireless_gain(level_now, 0);
}

static void meter_start(void) {
	char none[1];

	memset(&meter, 0, sizeof(meter));
	lead.gaps = 0;
	lead.low_ms = UINT32_MAX;
	cpu_threads(none, sizeof(none));
	cpu_stats_snapshot(&meter.cpu);
}

int wireless_start(unsigned rate, bool live) {
	rate_on = wireless_rate();
	if (!rate_on)
		return 0;
	lead_again(&lead, wireless_now(), live ? 0 : LEAD_NS, goes_on);
	atomic_store(&sent_until, (unsigned)(lead_until(&lead) / 1000000));
	goes_on = false;
	meter_start();
	if (rate == rate_on)
		return 1;
	rate_on = 0;
	return -EINVAL;
}

int wireless_start_only(void *ctx, unsigned rate) {
	(void)ctx;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	if (wireless_start(rate, false) > 0)
		return 0;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return -ENOTCONN;
}

void wireless_stop(void) {
	rate_on = 0;
	wireless_aac_end();
}

unsigned wireless_on(void) {
	return rate_on;
}

void wireless_goes_on(void) {
	goes_on = rate_on;
}

size_t wireless_block(void) {
	return bt_audio_block_words();
}

bool wireless_full(void) {
	bool full = rate_on && bt_audio_full();
	uint64_t now = wireless_now();

	if (meter.full_at)
		meter.queue += now - meter.full_at;
	meter.full_at = full ? now : 0;
	return full;
}

uint32_t wireless_ahead_ms(void) {
	int32_t left = (int32_t)(atomic_load(&sent_until) - (uint32_t)(wireless_now() / 1000000));

	return left > 0 ? (uint32_t)left : 0;
}

static void queue_since(uint64_t start) {
	meter.queue += wireless_now() - start;
	meter.full_at = 0;
}

static void pace(size_t n) {
	uint64_t now = wireless_now(), wait = lead_sent(&lead, now, (uint64_t)n * 500000000 / rate_on);

	atomic_store(&sent_until, (unsigned)(lead_until(&lead) / 1000000));
	if (wait) {
		nanosleep(&(struct timespec){.tv_nsec = wait}, NULL);
		meter.idle += wireless_now() - now;
	}
	meter.samples += n;
}

int wireless_write(const int16_t *s, size_t n) {
	if (rate_on != bt_audio_rate())
		return -ENOTCONN;
	uint64_t start = wireless_now();
	int rc = bt_audio_write(s, n);
	queue_since(start);
	if (!rc)
		pace(n);
	return rc;
}

int wireless_write_bands(const int16_t *s, size_t n) {
	if (rate_on != bt_sbc_rate())
		return -ENOTCONN;
	uint64_t start = wireless_now();
	int rc = bt_audio_write_bands(s, n);
	queue_since(start);
	if (!rc)
		pace(n);
	return rc;
}

void wireless_history(void *ctx, const int16_t *pcm) {
	_Static_assert(PLAYER_HISTORY == BT_AUDIO_HISTORY, "frames");
	(void)ctx;
	if (wireless_rate())
		bt_audio_history(pcm);
}

bool wireless_aac_start(void) {
	raw_aac = rate_on && bt_aac_limit();
	return raw_aac;
}

bool wireless_aac(void) {
	return raw_aac;
}

#ifdef FW89_HELIX
static size_t local_volume(const uint8_t **data, size_t bytes) {
	bool first = !aac_gain;
	size_t n = aac_gain_apply(&aac_gain, rate_on, digital_gain, data, bytes);
	if (first && aac_gain && n)
		puts("audiod: AAC local volume");
	return n;
}
#else
#define local_volume NULL
#endif

int wireless_write_aac(const struct dec_direct_granule *g) {
	if (g->codec != DEC_DIRECT_RAW_AAC || !raw_aac || g->head > 2 * g->words)
		return -ENOTSUP;
	if (rate_on != bt_audio_rate())
		return -ENOTCONN;
	uint64_t start = wireless_now();
	int rc = bt_audio_write_aac((const uint8_t *)g->job, g->head, level_now, local_volume);
	queue_since(start);
	if (!rc)
		pace(2048);
	return rc;
}

void wireless_aac_end(void) {
	raw_aac = false;
	free(aac_gain);
	aac_gain = NULL;
}

void wireless_dsp_time(uint64_t ns) {
	meter.dsp += ns;
}

void wireless_report(const struct player_levels *lv) {
	struct cpu_snapshot cpu;
	struct cpu_load load = {0};
	unsigned ms = (unsigned)lv->ms, dsp = meter.dsp / 1000000, queue = meter.queue / 1000000,
	         idle = meter.idle / 1000000, known = dsp + queue + idle;
	char ring[12], low[12];

	cpu_stats_snapshot(&cpu);
	cpu_load(&meter.cpu, &cpu, &load);
	report_ms(ring, sizeof(ring), lv->ring_ms);
	report_ms(low, sizeof(low), lead.low_ms);
	printf("audiod: bluetooth ms=%u played=%u gaps=%lu short=%lu lead=%s dsp=%u queue=%u ahead=%u "
	       "decoder=%u ring=%s read=%lu cpu=%u%%\n",
	        ms, rate_on ? (unsigned)(meter.samples * 500 / rate_on) : 0, (unsigned long)lead.gaps,
	        (unsigned long)lv->shorts, low, dsp, queue, idle, ms > known ? ms - known : 0, ring,
	        (unsigned long)lv->read_ms, load.pct);
	report_threads();
	meter_start();
}
