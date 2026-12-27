/* SPDX-License-Identifier: MIT */
/* audiod's output on the phone: the DSP manager's PCM path (platform/dsp.h), the PMIC's volume
 * steps (platform/audio_route.h) and headset detection (platform/accessory.h). Also the decoders
 * that run on the DSP (doc/audiod-decoders.md "FLAC on the DSP"), registered when the board's
 * DSP takes FW89 code. Debug builds leave them out with this line in /data/fw89var/fw89-test.cfg or
 * /card/fw89-test.cfg:
 *   audio.dsp_decoders = 0
 * 1, the default: the DSP synthesizes MP3 and AAC for a Bluetooth SBC headset, and predicts AMR pitch
 * (doc/audiod.md "The output's queue"). 2 decodes on the DSP everywhere, for comparisons, 3 is
 * that without direct output (doc/mp3-dsp.md), 4 is 1 with direct output to the phone's own outputs.
 * Serial line: "audiod: dsp decoders <names>|none" */
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

#include <bluetooth/audio.h>
#include <platform/accessory.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/paths.h>
#include <srt/srt.h>

#include "audiod/aac_dsp.h"
#include "audiod/decoder.h"
#include "audiod/flac_dsp.h"
#include "audiod/mp3_dsp.h"
#include "audiod/service.h"
#include "lead.h"
#include "player.h"

static enum audio_output route(unsigned int output) {
	return output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER;
}

static atomic_bool local; /* the ringing's: past the wireless sink */

static unsigned sink_rate(void) {
	return atomic_load(&local) ? 0 : bt_audio_rate();
}

static unsigned sink_aac_limit(void) {
	return atomic_load(&local) ? 0 : bt_aac_limit();
}

static void o_local(void *ctx, bool on) {
	(void)ctx;
	atomic_store(&local, on);
}

/* Only the output thread accesses this clock. */
static unsigned wireless;
static struct lead lead;
static atomic_uint sent_until; /* in ms, for the decoder's thread: what was sent is heard until then */

static bool dsp_jobs;     /* the DSP synthesizes for the ARM too: more CPU than Helix takes */
static bool wired_direct; /* direct output, 25 ms deep, to the phone's own outputs */
static bool live;
static bool moving; /* from the DSP's synthesis to the ARM's, on a wireless sink */

static uint64_t now_ns(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* Where the time goes, for a phone's log. On Bluetooth, what the others leave of the output thread's
 * is waiting for the decoder. */
static struct {
	uint64_t samples, dsp, queue, idle;
	uint64_t full_at; /* the player waits for room since then, 0: it doesn't */
	uint32_t underruns;
	unsigned int rate, quiet, queued;
	struct cpu_snapshot cpu;
} meter;

enum { LOW_MS = 100, QUIET_REPORTS = 6 };

static void meter_start(unsigned int rate) {
	struct dsp_info info;

	memset(&meter, 0, sizeof(meter));
	meter.rate = rate;
	dsp_get_info(&info);
	meter.underruns = info.pcm.underruns;
	meter.queued = wireless ? 0 : dsp_pcm_queued();
	lead.gaps = 0;
	lead.low_ms = UINT32_MAX;
	dsp_pcm_low_reset();
	char none[1];
	cpu_threads(none, sizeof(none));
	cpu_stats_snapshot(&meter.cpu);
}

static void put_ms(char *s, size_t size, uint32_t ms) {
	if (ms == UINT32_MAX)
		snprintf(s, size, "-");
	else
		snprintf(s, size, "%lu", (unsigned long)ms);
}

/* On the phone's own outputs a minute without a gap or a low queue is one line. */
static void o_report(void *ctx, const struct player_levels *lv) {
	struct cpu_snapshot cpu;
	struct cpu_load load = {0};
	struct dsp_info info;
	unsigned int quiet = meter.quiet, ms = (unsigned)lv->ms;
	uint64_t samples = meter.samples + meter.queued;
	char ring[12], low[12], threads[160];

	(void)ctx;
	cpu_stats_snapshot(&cpu);
	cpu_load(&meter.cpu, &cpu, &load);
	put_ms(ring, sizeof(ring), lv->ring_ms);
	if (wireless) {
		unsigned dsp = meter.dsp / 1000000, queue = meter.queue / 1000000, idle = meter.idle / 1000000;
		unsigned known = dsp + queue + idle;

		put_ms(low, sizeof(low), lead.low_ms);
		printf("audiod: bluetooth ms=%u played=%u gaps=%lu short=%lu lead=%s dsp=%u queue=%u ahead=%u "
		       "decoder=%u ring=%s read=%lu cpu=%u%%\n",
		        ms, (unsigned)(meter.samples * 500 / meter.rate), (unsigned long)lead.gaps,
		        (unsigned long)lv->shorts, low, dsp, queue, idle, ms > known ? ms - known : 0, ring,
		        (unsigned long)lv->read_ms, load.pct);
	} else {
		dsp_get_info(&info);
		uint32_t block_us = (uint32_t)((uint64_t)dsp_pcm_block_words() * 500000 / meter.rate);
		uint32_t gaps = info.pcm.underruns - meter.underruns;

		samples -= dsp_pcm_queued() < samples ? dsp_pcm_queued() : samples;
		put_ms(low, sizeof(low), lv->direct || info.pcm.low == UINT32_MAX ?
		                UINT32_MAX : info.pcm.low * block_us / 1000);
		bool good = !gaps && !lv->shorts && (lv->direct || info.pcm.low >= LOW_MS * 1000u / block_us);

		if (good && quiet && quiet < QUIET_REPORTS) {
			meter_start(meter.rate);
			meter.quiet = quiet + 1;
			return;
		}
		printf("audiod: local ms=%u played=%u %s gaps=%lu gap_ms=%lu short=%lu low=%s ring=%s read=%lu "
		       "cpu=%u%%\n",
		        ms, (unsigned)(samples * 500 / meter.rate),
		        lv->direct ? "direct" : live ? "live" : "queue", (unsigned long)gaps,
		        (unsigned long)(gaps * block_us / 1000 + lv->short_ms), (unsigned long)lv->shorts, low,
		        ring, (unsigned long)lv->read_ms, load.pct);
	}
	cpu_threads(threads, sizeof(threads));
	if (*threads)
		printf("audiod: threads %s\n", threads);
	meter_start(meter.rate);
	meter.quiet = 1;
}

/*
 * A DSP that hangs while the route opens fails the start with a timeout, and the manager restarts
 * it (D123). Without a second try the player would pause the track, and a video's sound would stay
 * off for the rest of the file. The start runs again once when the DSP is up, restarted if it had
 * to be.
 */
static bool start_again(int err) {
	if ((err != -ETIMEDOUT && err != -EIO) || dsp_wake() < 0)
		return false;
	printf("audiod: output start failed %d, again\n", err);
	return true;
}

static int o_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	struct dsp_pcm_config c = {
	        .rate = rate,
	        .channels = 2,
	        .output = route(output),
	        .volume = step,
	        .depth = live ? 0 : DSP_PCM_DEPTH_MAX,
	};

	(void)ctx;
	/* While the DSP plays, idle keeps SDRAM and the PLL clocks (D70). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	wireless = sink_rate();
	if (wireless) {
		lead_again(&lead, now_ns(), live ? 0 : LEAD_NS, moving);
		atomic_store(&sent_until, (unsigned)(lead_until(&lead) / 1000000));
		moving = false;
		meter_start(rate);
		if (rate == wireless)
			return 0;
		wireless = 0;
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
		return -EINVAL;
	}
	int err = dsp_pcm_start(&c);
	if (err && start_again(err))
		err = dsp_pcm_start(&c);
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	else
		meter_start(rate);
	return err;
}

static void o_live(void *ctx, bool on) {
	(void)ctx;
	live = on;
}

static size_t o_queued(void *ctx) {
	(void)ctx;
	return wireless ? 0 : dsp_pcm_queued();
}

static uint32_t o_ahead_ms(void *ctx) {
	(void)ctx;
	if (wireless) {
		int32_t left = (int32_t)(atomic_load(&sent_until) - (uint32_t)(now_ns() / 1000000));

		return left > 0 ? (uint32_t)left : 0;
	}
	return meter.rate ? dsp_pcm_queued() * 500u / meter.rate : 0;
}

static bool o_full(void *ctx) {
	(void)ctx;
	bool full = wireless && bt_audio_full();
	uint64_t now = now_ns();

	if (meter.full_at)
		meter.queue += now - meter.full_at;
	meter.full_at = full ? now : 0;
	return full;
}

static size_t o_take_back(void *ctx, size_t max) {
	(void)ctx;
	size_t n = wireless ? 0 : dsp_pcm_take_back(max);

	meter.samples -= n < meter.samples ? n : meter.samples;
	return n;
}

static size_t o_block(void *ctx) {
	(void)ctx;
	return wireless ? bt_audio_block_words() : dsp_pcm_block_words();
}

static int16_t bands[DSP_BT_BANDS];
static unsigned wireless_level;
static uint16_t wireless_gain;
static bool raw_aac;

static uint16_t digital_gain(unsigned level, uint16_t trim) {
	static unsigned saved = ~0u;
	static uint16_t gain;
	if (!sink_rate())
		return trim;
	wireless_level = level;
	if (saved != level) {
		gain = audio_wireless_gain(level);
		saved = level;
	}
	return bt_audio_gain(level, gain);
}

static int bt_granule(const struct dsp_direct_granule *g, unsigned int *cookie, int16_t *out) {
	uint64_t start = now_ns();
	int n = dsp_pcm_bt_granule(g, cookie, out);
	meter.dsp += now_ns() - start;
	return n;
}

static void queue_since(uint64_t start) {
	meter.queue += now_ns() - start;
	meter.full_at = 0;
}

static void pace(size_t n) {
	uint64_t now = now_ns(), wait = lead_sent(&lead, now, (uint64_t)n * 500000000 / wireless);

	atomic_store(&sent_until, (unsigned)(lead_until(&lead) / 1000000));
	if (wait) {
		nanosleep(&(struct timespec){.tv_nsec = wait}, NULL);
		meter.idle += now_ns() - now;
	}
	meter.samples += n;
}

static int wireless_write(const int16_t *s, size_t n, bool analyzed) {
	if (wireless != (analyzed ? bt_sbc_rate() : bt_audio_rate()))
		return -ENOTCONN;
	uint64_t start = now_ns();
	int rc = analyzed ? bt_audio_write_bands(s, n) : bt_audio_write(s, n);
	queue_since(start);
	if (!rc)
		pace(n);
	return rc;
}

static int o_write(void *ctx, const int16_t *s, size_t n) {
	(void)ctx;
	if (wireless)
		return wireless_write(s, n, false);
	int err = dsp_pcm_write(s, n);
	if (!err)
		meter.samples += n;
	return err;
}

static int o_volume(void *ctx, unsigned int step) {
	(void)ctx;
	if (wireless)
		return 0;
	return dsp_midi_running() ? dsp_midi_volume(step) : dsp_pcm_volume(step);
}

/* Q28 to Q13. Preserve the designed DC gain even for low-frequency poles
 * where independently rounding all five coefficients can erase the numerator. */
static int o_direct_eq(const struct audiod_eq *eq) {
	int16_t taps[AUDIOD_EQ_BANDS * 5];
	unsigned bands = 0;
	if (wireless)
		return -ENOTSUP;
	for (unsigned i = 0; i < AUDIOD_EQ_BANDS; i++) {
		if (!(eq->active & (1u << i)))
			continue;
		const struct audiod_biquad *q = &eq->bq[i];
		int64_t v[] = {q->b0, q->b1, q->b2, -(int64_t)q->a1, -(int64_t)q->a2};
		for (unsigned j = 0; j < 5; j++)
			v[j] = (v[j] + 16384) >> 15;
		int64_t dc = 8192 - v[3] - v[4];
		int64_t den = (1LL << 28) + q->a1 + q->a2;
		if (den <= 0 || dc <= 0 || 8192 + v[3] - v[4] <= 0 || v[4] <= -8192)
			return -ENOTSUP;
		int64_t num = (int64_t)q->b0 + q->b1 + q->b2;
		v[1] = (dc * num + den / 2) / den - v[0] - v[2];
		for (unsigned j = 0; j < 5; j++) {
			if (v[j] < INT16_MIN || v[j] > INT16_MAX)
				return -ENOTSUP;
			taps[5 * bands + j] = (int16_t)v[j];
		}
		bands++;
	}
	return dsp_pcm_direct_eq(taps, bands);
}

static int o_direct_start(void *ctx, unsigned int channels, uint16_t gain) {
	(void)ctx;
	raw_aac = wireless && bt_aac_limit();
	if (raw_aac)
		return 0;
	if (wireless) {
		wireless_gain = gain;
		return wireless == bt_sbc_rate() ? dsp_pcm_bt_start(channels, gain) : -ENOTSUP;
	}
	if (!wired_direct)
		return -ENOTSUP;
	return dsp_pcm_direct_start(channels, gain);
}

struct flac_groups {
	unsigned int *cookie, *sent;
	int err;
};

static int flac_group(void *ctx, unsigned head, unsigned frames) {
	const struct dsp_direct_granule g = {.head = head, .frames = frames, .flac = true};
	struct flac_groups *s = ctx;

	if (!wireless) {
		s->err = dsp_pcm_direct_granule(&g, s->cookie);
	} else if (wireless != bt_sbc_rate()) {
		s->err = -ENOTCONN;
	} else {
		int n = bt_granule(&g, s->cookie, bands);
		s->err = n > 0 ? wireless_write(bands, n, true) : n;
	}
	if (!s->err)
		*s->sent += frames;
	return s->err;
}

static int o_direct_granule(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie,
        unsigned int *sent) {
	const struct dsp_direct_granule dg = {
	        .codec = g->codec == DEC_DIRECT_AAC ? DSP_SYNTH_AAC : DSP_SYNTH_MP3,
	        .job = g->job,
	        .words = g->words,
	        .head = g->head,
	        .frames = g->frames,
	        .again = g->again,
	};

	(void)ctx;
	/* An AVRCP acknowledgement can transfer attenuation to the sink
	 * between player volume events. Refresh the DSP only on a change. */
	if (wireless && !raw_aac) {
		uint16_t gain = digital_gain(wireless_level, 0);
		if (gain != wireless_gain && !dsp_pcm_direct_gain(gain))
			wireless_gain = gain;
	}
	if (g->codec == DEC_DIRECT_FLAC) {
		const uint16_t *w = g->job;
		if (raw_aac || !w || g->words < 4 || w[0] > (g->words - 4) * 2)
			return -ENOTSUP;
		const struct dsp_flac_frame f = {
		        .data = (const uint8_t *)(w + 4), .len = w[0], .header_len = w[1],
		        .blocksize = w[2], .assignment = w[3] & 15,
		        .channels = (w[3] >> 4) & 15, .bps = w[3] >> 8,
		};
		struct flac_groups s = {.cookie = cookie, .sent = sent};
		long n = dsp_flac_direct(&f, g->head, flac_group, &s);
		return n == f.blocksize ? 0 : s.err ? s.err : -ENOTSUP;
	}
	if (g->codec == DEC_DIRECT_RAW_AAC) {
		if (!raw_aac || g->head > 2 * g->words)
			return -ENOTSUP;
		if (wireless != bt_audio_rate())
			return -ENOTCONN;
		uint64_t start = now_ns();
		int rc = bt_audio_write_aac((const uint8_t *)g->job, g->head, wireless_level);
		queue_since(start);
		if (!rc)
			pace(2048);
		return rc;
	}
	if (raw_aac)
		return -ENOTSUP;
	if (wireless) {
		if (wireless != bt_sbc_rate())
			return -ENOTCONN;
		int n = bt_granule(&dg, cookie, bands);
		return n > 0 ? wireless_write(bands, n, true) : n;
	}
	int err = dsp_pcm_direct_granule(&dg, cookie);
	if (!err)
		meter.samples += 2 * g->frames;
	return err;
}

static int o_direct_end(void *ctx) {
	(void)ctx;
	if (raw_aac) {
		raw_aac = false;
		return 0;
	}
	if (wireless) {
		int n = dsp_pcm_bt_stop(bands);
		return n > 0 ? wireless_write(bands, n, true) : n;
	}
	return dsp_pcm_direct_end();
}

static size_t o_direct_left(void *ctx) {
	(void)ctx;
	moving = wireless;
	return wireless && !raw_aac ? dsp_pcm_bt_left() : 0;
}

static void o_history(void *ctx, const int16_t *pcm) {
	_Static_assert(PLAYER_HISTORY == BT_AUDIO_HISTORY, "frames");
	(void)ctx;
	if (sink_rate())
		bt_audio_history(pcm);
}

static bool o_direct_ready(void *ctx) {
	(void)ctx;
	return sink_aac_limit() || ((sink_rate() ? bt_sbc_rate() != 0 : wired_direct) &&
	                                   dsp_pcm_direct_ready());
}

static int o_direct_gain(void *ctx, uint16_t gain) {
	(void)ctx;
	int ret = raw_aac ? 0 : dsp_pcm_direct_gain(gain);
	if (!ret && wireless)
		wireless_gain = gain;
	return ret;
}

static int o_stop(void *ctx) {
	(void)ctx;
	int err = wireless ? o_direct_end(ctx) : dsp_pcm_stop();
	wireless = 0;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

/* MIDI: the DSP synth with the bank the image carries (doc/audiod.md "MIDI"). */
static int o_midi_bank(void *ctx, struct midi_bank *bank) {
	struct dsp_midi_bank b;
	int err = dsp_midi_bank(&b);

	(void)ctx;
	if (err)
		return err;
	*bank = (struct midi_bank){.table = b.table, .words = b.table_words, .drum_pans = b.drum_pans};
	return 0;
}

static int o_midi_start(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame) {
	(void)ctx;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	int err = dsp_midi_start(route(output), step, frame);
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static int o_midi_write(void *ctx, const uint16_t *frame) {
	(void)ctx;
	return dsp_midi_write(frame);
}

static int o_midi_stop(void *ctx) {
	(void)ctx;
	int err = dsp_midi_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static int o_voice(void *ctx, const struct player_voice *v) {
	static struct player_voice was;
	static const char *const names[] = {[AUDIOD_OUT_SPEAKER] = "loudspeaker",
	        [AUDIOD_OUT_HEADSET] = "headset", [AUDIOD_OUT_EARPIECE] = "earpiece"};
	const struct audio_call call = {.level = v->level,
	        .output = v->output == AUDIOD_OUT_EARPIECE ? AUDIO_EARPIECE : route(v->output),
	        .muted = v->muted};
	(void)ctx;
	int err = audio_route_call(&call);

	if (!v->level != !was.level)
		printf("audiod: handset call %s %d\n", v->level ? "on" : "off", err);
	if (v->level && was.level == v->level)
		printf("audiod: call moved %d\n", err);
	if (v->level)
		printf("audiod: call on the %s level %u%s\n", names[v->output], v->level,
		        v->muted ? " muted" : "");
	was = *v;
	return err;
}

/* --- Tones (doc/hw/srt.md) -------------------------------------------------------------------- */

/* The player runs in a thread of its own, its clock driven to the next deadline. The output thread
 * opens and closes the DSP's route; a request that comes while a tone plays ends that one. */
static struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool pending; /* a tone waits for the thread */
	bool stop;    /* the one that plays is to end */
	bool active;  /* one waits or plays */
	const uint8_t *words;
	size_t n;
	struct srt_route route;
	struct srt_player player;
} srt;

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void srt_ended(void *ctx, enum srt_end end, uint32_t elapsed) {
	(void)ctx;
	if (end != SRT_END_STOPPED)
		printf("audiod: srt tone %s after %lu ms\n",
		       end == SRT_END_DONE ? "ended" : "failed", (unsigned long)elapsed);
}

static int o_gain_get(void *ctx, uint8_t *v) {
	(void)ctx;
	return audio_route_srt_gain_get(v);
}

static int o_mono_get(void *ctx, uint8_t *v) {
	(void)ctx;
	return audio_route_srt_mono_get(v);
}

static int o_gain_set(void *ctx, uint8_t v) {
	(void)ctx;
	return audio_route_srt_gain_set(v);
}

static int o_mono_set(void *ctx, uint8_t v) {
	(void)ctx;
	return audio_route_srt_mono_set(v);
}

static int o_ringer(void *ctx, unsigned int note) {
	(void)ctx;
	return audio_route_srt_ringer(note);
}

static int o_vibra(void *ctx, uint32_t ms) {
	(void)ctx;
	return audiod_vibrate(ms);
}

static int o_dsp_block(void *ctx, const int16_t block[9]) {
	(void)ctx;
	return audio_route_tone(block);
}

static const struct srt_out srt_out = {
        .gain_get = o_gain_get,
        .mono_get = o_mono_get,
        .gain_set = o_gain_set,
        .mono_set = o_mono_set,
        .ringer = o_ringer,
        .vibra = o_vibra,
        .dsp = o_dsp_block,
        .ended = srt_ended,
};

/* The nth record of the stock's table. */
static int tone_at(const uint8_t *table, size_t size, unsigned int index, const uint8_t **words,
        size_t *n) {
	for (size_t at = 0; at < size; index--) {
		int err = srt_record_at(table, size, at, words, n);

		if (err)
			return err;
		if (!index)
			return 0;
		at += 8 + *n * 2;
	}
	return -ENOENT;
}

static bool sounds(const uint8_t *words, size_t n) {
	struct srt_reader r;
	struct srt_event ev;

	srt_reader_init(&r, words, n);
	for (size_t i = 0; i < n && srt_next(&r, &ev) == 1; i++)
		if (ev.type == SRT_EV_NOTE && ev.kind == SRT_NOTE_TONE && ev.freq[0] < SRT_FREQ_LIMIT)
			return true;
	return false;
}

static int o_stock_tone(unsigned int number, const uint8_t **data, size_t *size) {
	const uint8_t *table, *words;
	size_t len, n;
	int err = audio_route_srt_table(&table, &len);

	for (unsigned int i = 0; !err; i++) {
		err = tone_at(table, len, i, &words, &n);
		if (!err && sounds(words, n) && --number == 0) {
			*data = words - 8; /* the record's head */
			*size = 8 + n * 2;
			return 0;
		}
	}
	return -ENOENT;
}

static void play(void) {
	if (srt_player_start(&srt.player, srt.words, srt.n, &srt.route, &srt_out, NULL))
		return;
	uint32_t base = now_ms();

	while (srt.player.active) {
		pthread_mutex_lock(&srt.mu);
		bool interrupted = srt.stop;
		pthread_mutex_unlock(&srt.mu);
		if (interrupted)
			break;
		uint32_t now = now_ms() - base, next = srt_player_next_deadline(&srt.player);

		if (!next || now >= next) {
			srt_player_clock(&srt.player, now, 64);
			continue;
		}
		struct timespec until;

		clock_gettime(CLOCK_MONOTONIC, &until);
		until.tv_sec += (next - now) / 1000;
		until.tv_nsec += (long)((next - now) % 1000) * 1000000L;
		if (until.tv_nsec >= 1000000000L) {
			until.tv_sec++;
			until.tv_nsec -= 1000000000L;
		}
		pthread_mutex_lock(&srt.mu);
		if (!srt.stop)
			pthread_cond_timedwait(&srt.cv, &srt.mu, &until);
		pthread_mutex_unlock(&srt.mu);
	}
	srt_player_stop(&srt.player);
}

static void *srt_thread(void *arg) {
	(void)arg;
	pthread_mutex_lock(&srt.mu);
	for (;;) {
		while (!srt.pending)
			pthread_cond_wait(&srt.cv, &srt.mu);
		srt.pending = false;
		pthread_mutex_unlock(&srt.mu);
		play();
		pthread_mutex_lock(&srt.mu);
		srt.active = false;
		pthread_cond_broadcast(&srt.cv);
	}
	return NULL;
}

static void srt_start(void) {
	static bool started;

	if (started)
		return;
	started = true;
	pthread_mutex_init(&srt.mu, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC); /* play()'s deadlines */
	pthread_cond_init(&srt.cv, &attr);
	pthread_condattr_destroy(&attr);
	if (pthread_create(NULL, NULL, srt_thread, NULL))
		abort();
}

static int tone_stop(void) {
	pthread_mutex_lock(&srt.mu);
	srt.stop = true;
	pthread_cond_broadcast(&srt.cv);
	while (srt.active)
		pthread_cond_wait(&srt.cv, &srt.mu);
	srt.stop = false;
	pthread_mutex_unlock(&srt.mu);
	return audio_route_tone_close();
}

/* The generator's volume in percent (srt.md fact 26). The stock plays a tone in a call at 10; the
 * tone's own route halves it, so 20 is the same there, for the ear. */
static uint8_t tone_volume(const struct player_tone *t, bool in_call) {
	return in_call ? 10 : t->output == AUDIOD_OUT_SPEAKER ? 100 : 20;
}

static int o_tone(void *ctx, const struct player_tone *t) {
	(void)ctx;
	srt_start();
	int err = tone_stop();

	if (!t)
		return err;
	srt.route = (struct srt_route){.target = (enum srt_target)t->target, .rise = true};
	srt.words = (const uint8_t *)t->words;
	srt.n = t->n;
	if (!t->words) {
		const uint8_t *table;
		size_t size;

		if (audio_route_srt_table(&table, &size)) {
			printf("audiod: srt: the image carries no stock tones\n");
			return -ENOENT;
		}
		if (!t->number || tone_at(table, size, t->number - 1u, &srt.words, &srt.n)) {
			printf("audiod: srt: no tone %u\n", t->number);
			return -ENOENT;
		}
	}
	const unsigned int step = t->call ? audio_call_step(t->step) : t->step;

	srt.route.gain = audio_route_gain(AUDIO_SPEAKER, step); /* mute for a step out of range */
	if (t->target != SRT_TARGET_RINGER) {
		struct audio_tone gen;

		err = audio_route_tone_open(
		        t->output == AUDIOD_OUT_EARPIECE ? AUDIO_EARPIECE : route(t->output), step, &gen);
		if (err)
			return err;
		srt.route.dsp_param[0] = gen.param[0];
		srt.route.dsp_param[1] = gen.param[1];
		srt.route.dsp_rate = gen.rate;
		srt.route.dsp_volume = tone_volume(t, gen.in_call);
	}
	pthread_mutex_lock(&srt.mu);
	srt.pending = srt.active = true;
	pthread_cond_broadcast(&srt.cv);
	pthread_mutex_unlock(&srt.mu);
	return 0;
}

static bool o_tone_active(void *ctx) {
	(void)ctx;
	pthread_mutex_lock(&srt.mu);
	bool active = srt.active;
	pthread_mutex_unlock(&srt.mu);
	return active;
}

static int o_key_click(void *ctx) {
	(void)ctx;
	return audio_route_key_click();
}

/* --- The microphone (platform/dsp mic.c) ------------------------------------------------------ */

static int o_capture_start(void *ctx, unsigned int rate, unsigned int output) {
	(void)ctx;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	int err = dsp_mic_start(rate, route(output));
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static int o_capture_read(
        void *ctx, int16_t *pcm, size_t cap, uint64_t *t_us, unsigned int timeout_ms) {
	(void)ctx;
	uint32_t age = 0;
	int n = dsp_mic_read(pcm, cap, &age, timeout_ms);
	if (n > 0) {
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		*t_us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u - age;
	}
	return n;
}

static int o_capture_stop(void *ctx) {
	(void)ctx;
	int err = dsp_mic_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static struct player_out_ops dsp_ops = {
        .voice = o_voice,
        .start = o_start,
        .block = o_block,
        .aac_source = bt_aac_source,
        .aac_limit = sink_aac_limit,
        .preferred_rate = sink_rate,
        .local = o_local,
        .direct_eq = o_direct_eq,
        .digital_gain = digital_gain,
        .write = o_write,
        .volume = o_volume,
        .stop = o_stop,
        .queued = o_queued,
        .ahead_ms = o_ahead_ms,
        .full = o_full,
        .take_back = o_take_back,
        .live = o_live,
        .back_max = DSP_PCM_DEPTH_MAX * 640u,
        .report = o_report,
        .midi_bank = o_midi_bank,
        .midi_start = o_midi_start,
        .midi_write = o_midi_write,
        .midi_stop = o_midi_stop,
        .key_click = o_key_click,
        .tone = o_tone,
        .tone_active = o_tone_active,
        .stock_tone = o_stock_tone,
        .capture_start = o_capture_start,
        .capture_read = o_capture_read,
        .capture_stop = o_capture_stop,
};

static int detect(void *ctx) {
	(void)ctx;
	if (accessory_detect() != ACCESSORY_HEADSET)
		return AUDIOD_OUT_SPEAKER;
	static const enum audio_headset kinds[] = {[ACCESSORY_STEREO_HEADSET] = AUDIO_HEADSET_STEREO,
	        [ACCESSORY_MONO_HEADSET] = AUDIO_HEADSET_MONO,
	        [ACCESSORY_MUSIC_CABLE] = AUDIO_HEADSET_CABLE};
	audio_route_headset(kinds[accessory_headset_type()]);
	return AUDIOD_OUT_HEADSET;
}

static enum audiod_headset headset(void *ctx) {
	(void)ctx;
	switch (accessory_headset()) {
		case ACCESSORY_HEADSET_IN:
			return AUDIOD_HEADSET_IN;
		case ACCESSORY_HEADSET_PRESSED:
			return AUDIOD_HEADSET_PRESSED;
		default:
			return AUDIOD_HEADSET_GONE;
	}
}

#ifdef DEC_HAVE_FLAC
static long flac_frame(void *ctx, const struct dec_flac_frame *f, int16_t *pcm) {
	const struct dsp_flac_frame d = {
	        .data = f->data,
	        .len = f->len,
	        .header_len = f->header_len,
	        .blocksize = f->blocksize,
	        .assignment = f->assignment,
	        .channels = f->channels,
	        .bps = f->bps,
	};

	(void)ctx;
	if (!dsp_jobs)
		return DEC_ERR_UNSUPPORTED;
	long n = dsp_flac_decode(&d, pcm);
	return n >= 0 ? n : DEC_ERR_UNSUPPORTED;
}
#endif

#if defined(DEC_HAVE_MP3) && defined(FW89_HELIX)
static int mp3_granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned int *cookie) {
	return dsp_jobs ? dsp_mp3_granule(job, words, pcm, samples, cookie) : -ENOTSUP;
}
#endif

#if defined(DEC_HAVE_AAC) && defined(FW89_HELIX)
static int aac_frame(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned int *cookie) {
	return dsp_jobs ? dsp_aac_frame(job, words, pcm, samples, cookie) : -ENOTSUP;
}
#endif

#ifdef FW89_DEBUG
/* No sscanf scansets: NuttX is built without CONFIG_LIBC_SCANSET. */
static void read_test_cfg(const char *path, long *dsp_decoders) {
	static const char key[] = "audio.dsp_decoders";
	FILE *f = fopen(path, "r");
	char line[96];

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		const char *p = line + strspn(line, " \t");

		if (strncmp(p, key, sizeof(key) - 1))
			continue;
		p += sizeof(key) - 1;
		p += strspn(p, " \t");
		if (*p == '=')
			*dsp_decoders = strtol(p + 1, NULL, 10);
	}
	fclose(f);
}
#endif

static void direct_on(long mode) {
	/* Direct output (doc/mp3-dsp.md); audio.dsp_decoders = 3 keeps it off. */
	if (mode == 3)
		return;
	dsp_ops.direct_start = o_direct_start;
	dsp_ops.direct_granule = o_direct_granule;
	dsp_ops.direct_gain = o_direct_gain;
	dsp_ops.direct_ready = o_direct_ready;
	dsp_ops.direct_end = o_direct_end;
	dsp_ops.direct_left = o_direct_left;
	dsp_ops.history = o_history;
	dsp_ops.history = o_history;
}

static void register_dsp_decoders(void) {
	long mode = 1;
	const char *flac = "", *mp3 = "", *aac = "";

#ifdef FW89_DEBUG
	read_test_cfg(FW89_VAR "/fw89-test.cfg", &mode);
	read_test_cfg("/card/fw89-test.cfg", &mode);
#endif
	bool enabled = mode != 0;
	dec_set_force_dsp_codecs(mode == 2);
	dsp_jobs = mode == 2 || mode == 3;
	wired_direct = mode == 2 || mode == 4;
	/* Its jobs cost more than decoding on the ARM (doc/audiod.md, "CPU"). */
	dsp_ops.direct_flac = wired_direct;
#ifdef DEC_HAVE_FLAC
	static const struct dec_flac_dsp_ops flac_ops = {.frame = flac_frame};

	if (enabled && dsp_flac_available()) {
		dec_flac_dsp_init(&flac_ops);
		if (dec_register(&dec_backend_flac_dsp) == DEC_OK) {
			flac = " flac-dsp";
			direct_on(mode);
		}
	}
#endif
#if defined(DEC_HAVE_MP3) && defined(FW89_HELIX)
	if (enabled && dsp_mp3_available()) {
		dec_mp3_dsp_init(mp3_granule);
		if (dec_register(&dec_backend_mp3_dsp) == DEC_OK) {
			mp3 = " mp3-dsp";
			direct_on(mode);
		}
	}
#endif
#if defined(DEC_HAVE_AAC) && defined(FW89_HELIX)
	/* AAC-LC as MP3 (D122); HE-AAC and ADIF stay on PacketVideo (D106). */
	if (enabled && dsp_aac_available()) {
		dec_aac_dsp_init(aac_frame);
		if (dec_register(&dec_backend_aac_dsp) == DEC_OK &&
		        dec_register(&dec_backend_m4a_dsp) == DEC_OK) {
			aac = " aac-dsp m4a-dsp";
			direct_on(mode);
		}
	}
#endif
	dsp_codec_filters_enable(enabled);
	dsp_ops.fir = enabled ? dsp_fir_upsample : NULL;
	printf("audiod: dsp decoders%s%s%s%s\n", *flac || *mp3 || *aac ? "" : " none", flac, mp3,
	        aac);
}

#ifdef FW89_DEBUG
void audiod_bench_mode(bool arm_filter, bool force_codec) {
	dec_set_force_dsp_codecs(force_codec);
	dsp_jobs = wired_direct = force_codec;
	/* The bench put functions of its own in. */
#if defined(DEC_HAVE_MP3) && defined(FW89_HELIX)
	dec_mp3_dsp_init(mp3_granule);
#endif
#if defined(DEC_HAVE_AAC) && defined(FW89_HELIX)
	dec_aac_dsp_init(aac_frame);
#endif
	dsp_codec_filters_enable(!arm_filter);
	dsp_ops.fir = arm_filter ? NULL : dsp_fir_upsample;
}
#endif

int audiod_platform_config(struct audiod_config *cfg) {
	struct dsp_info info;

	dsp_get_info(&info);
	if (info.state)
		return info.state;
	memset(cfg, 0, sizeof(*cfg));
	cfg->out = &dsp_ops;
	cfg->priorities = true;
	cfg->accessory = detect;
	cfg->headset = headset;
	cfg->call_volume = audio_route_call_default();
	_Static_assert(AUDIO_CALL_LEVELS == AUDIOD_CALL_VOLUME_MAX, "the calls' levels");
	accessory_init();
	/* A PMIC gain code is 1.5 dB (doc/hw/dsp-audio-el71.md fact 39); step 1 mutes. */
	for (unsigned int o = 0; o < 2; o++) {
		uint8_t top = audio_route_gain(route(o), AUDIO_VOLUME_STEPS);

		cfg->step_db10[o][0] = cfg->step_db10[o][1] = -1000;
		for (unsigned int s = 2; s <= AUDIO_VOLUME_STEPS; s++)
			cfg->step_db10[o][s] = (int16_t)(-15 * ((int)audio_route_gain(route(o), s) - top));
	}
	register_dsp_decoders();
	return 0;
}
