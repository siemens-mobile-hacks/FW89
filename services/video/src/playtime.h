/* SPDX-License-Identifier: MIT */
/* H.263 wall times, one active playback. The engine thread owns the worker
 * stages. UI updates and changes to active are under the engine mutex. */
#pragma once

#if defined(FW89_DIAGNOSTICS) || defined(FW89_VIDEO_TEST_TIMING)
#define VIDEO_TIMING 1

enum play_stage {
	PT_KEY,
	PT_INTER,
	PT_DRAIN,
	PT_RECEIVE,
	PT_DEMUX,
	PT_READ,
	PT_AUDIO,
	PT_RGB,
	PT_VUY,
	PT_WAIT,
	PT_BUFFER,
	PT_COPY,
	PT_DIRECT,
	PT_UI_GAP,
	PT_REFILL,
	PT_COUNT
};

struct play_span {
	uint64_t sum;
	uint32_t n, peak, bins[16];
};

struct play_time {
	struct play_span span[PT_COUNT];
	uint64_t bytes, lag_us[4];
	uint32_t lag_start, last_ui;
	int64_t forward_ms, back_ms;
	bool active, have_ui;
};

static uint32_t play_now(void) {
#if FW89_VIDEO_CPU
	return gfx_now();
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000);
#endif
}

static const uint32_t edges[] = {250, 500, 1000, 2000, 4000, 8000, 16000, 24000, 32000, 40000,
        60000, 80000, 120000, 250000, 500000, UINT32_MAX};

static void play_add(struct play_time *p, enum play_stage stage, uint32_t us) {
	struct play_span *s = &p->span[stage];
	s->n++;
	s->sum += us;
	if (us > s->peak)
		s->peak = us;
	unsigned i = 0;
	while (us > edges[i])
		i++;
	s->bins[i]++;
}

static void play_lag(struct play_time *p, int level) {
	uint32_t now = play_now();
	p->lag_us[level] += now - p->lag_start;
	p->lag_start = now;
}

static unsigned play_p95(const struct play_span *s) {
	uint32_t left = s->n - s->n / 20;
	for (unsigned i = 0; i < 16; i++) {
		if (left <= s->bins[i])
			return edges[i] < s->peak ? edges[i] : s->peak;
		left -= s->bins[i];
	}
	return s->peak;
}

static void play_report(const struct play_time *p) {
	static const char *const names[] = {"key", "inter", "drain", "receive", "demux", "read",
	        "audio", "rgb", "vuy", "wait", "buffer", "copy", "direct", "ui_gap", "refill"};
	unsigned stages = 0;
	for (unsigned i = 0; i < PT_COUNT; i++) {
		const struct play_span *s = &p->span[i];
		if (!s->n)
			continue;
		stages++;
		printf("video stage: %s n=%u total_us=%llu p95_le_us=%u max_us=%u\n", names[i],
		        (unsigned)s->n, (unsigned long long)s->sum, play_p95(s), (unsigned)s->peak);
	}
	printf("video h263: stages=%u read_bytes=%llu lag0_us=%llu lag1_us=%llu lag2_us=%llu "
	       "lag3_us=%llu forward_ms=%lld back_ms=%lld\n",
	        stages, (unsigned long long)p->bytes, (unsigned long long)p->lag_us[0],
	        (unsigned long long)p->lag_us[1], (unsigned long long)p->lag_us[2],
	        (unsigned long long)p->lag_us[3],
	        (long long)p->forward_ms, (long long)p->back_ms);
}

#define PLAY_BEGIN(v, t) uint32_t t = (v)->pt.active ? play_now() : 0
#define PLAY_END(v, stage, t)                            \
	do {                                                 \
		if ((v)->pt.active)                              \
			play_add(&(v)->pt, stage, play_now() - (t)); \
	} while (0)
#else
#define VIDEO_TIMING          0
#define PLAY_BEGIN(v, t)      ((void)0)
#define PLAY_END(v, stage, t) ((void)0)
#endif
