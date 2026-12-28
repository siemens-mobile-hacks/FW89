/* SPDX-License-Identifier: MIT */
#include "port.h"
#include <audiod/audiod.h>
#include <audiod/feed.h>
#include <errno.h>
#include <stdlib.h>

struct bus *javad_bus(void);
#define QUEUE_BYTES 32768

static int begin(struct game *g) {
	if (g->playing)
		return 0;
	struct audiod_msg msg = {0};
	msg.u.feed.feed = (uintptr_t)g->feed;
	msg.u.feed.play = 1;
	int err =
	        audiod_client_call(javad_bus(), AUDIOD_REQ_FEED, &msg, sizeof(msg.u.feed), NULL, 2000);
	g->playing = !err;
	return err;
}

static void close_pcm(void *arg) {
	struct game *g = arg;
	if (!g->feed)
		return;
	audiod_feed_end(g->feed);
	if (!g->playing && audiod_feed_queued(g->feed) > 44)
		begin(g);
	audiod_feed_unref(g->feed);
	g->feed = NULL;
	g->playing = false;
}

static int open_pcm(void *arg, int rate, int channels) {
	struct game *g = arg;
	close_pcm(g);
	if (!javad_bus() || rate <= 0 || channels < 1 || channels > 2)
		return -1;
	struct audiod_feed_info info = {
	        .format = TAGS_FMT_WAV, .channels = channels, .sample_rate = rate};
	g->feed = audiod_feed_create(AUDIOD_FEED_BACK + QUEUE_BYTES, &info);
	if (!g->feed)
		return -1;
	g->frame_size = channels * 2;
	g->rate = rate;
	uint8_t header[44];
	audiod_feed_pcm_header(header, rate, channels);
	return audiod_feed_put(g->feed, header, sizeof(header), NULL, 0);
}

static int queued(void *arg) {
	struct game *g = arg;
	if (!g->feed || !g->playing)
		return 0;
	size_t bytes = audiod_feed_queued(g->feed);
	return bytes / g->frame_size;
}

static int room(void *arg) {
	struct game *g = arg;
	if (!g->rate)
		return 0;
	size_t bytes = g->feed ? audiod_feed_queued(g->feed) : 0;
	return (QUEUE_BYTES - bytes) / g->frame_size;
}

static int write_pcm(void *arg, const nj_s2 *samples, int frames) {
	struct game *g = arg;
	if (!g->feed && g->rate && open_pcm(g, g->rate, g->frame_size / 2))
		return -1;
	if (!g->feed || frames < 0)
		return -1;
	int available = room(g);
	if (frames > available)
		frames = available;
	int rc = audiod_feed_put(g->feed, NULL, 0, samples, frames * g->frame_size);
	if (rc)
		return rc == -EAGAIN ? 0 : -1;
	if (audiod_feed_queued(g->feed) >= AUDIOD_FEED_LOOKAHEAD && begin(g))
		return -1;
	return frames;
}

static void stop_tones(void *arg) {
	struct game *g = arg;
	free(g->tones);
	g->tones = NULL;
	g->tone_count = 0;
}

void nano_audio_tick(struct game *g, nj_u4 now) {
	while (g->tone_count && (int32_t)(now - g->next_tone) >= 0) {
		nj_audio_tone t = g->tones[g->tone_idx++];
		g->tone_count--;
		g->next_tone += t.duration_ms;
		if (t.freq_hz && t.duration_ms && t.volume) {
			struct audiod_msg msg = {0};
			unsigned hz = t.freq_hz > 16000 ? 16000 : t.freq_hz;
			unsigned ms = t.duration_ms > 4095 ? 4095 : t.duration_ms;
			msg.u.value = AUDIOD_TONE(hz, ms, 1 + t.volume * (AUDIOD_BEEP_LEVELS - 1) / 100);
			bus_send(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_TONE, &msg, sizeof(msg.u.value));
		}
	}
}
static int tones(void *arg, const nj_audio_tone *seq, int count) {
	struct game *g = arg;
	stop_tones(g);
	if (!javad_bus() || count <= 0 || count > 4096)
		return -1;
	g->tones = malloc(count * sizeof(*seq));
	if (!g->tones)
		return -1;
	memcpy(g->tones, seq, count * sizeof(*seq));
	g->tone_idx = 0;
	g->tone_count = count;
	g->next_tone = nano_ms(g);
	nano_audio_tick(g, g->next_tone);
	return 0;
}

void nano_audio_end(struct game *g) {
	stop_tones(g);
	if (g->feed) {
		audiod_feed_abort(g->feed);
		audiod_feed_unref(g->feed);
		g->feed = NULL;
		g->playing = false;
	}
}
void nano_audio(nj_port *port) {
	port->pcm_open = open_pcm;
	port->pcm_write = write_pcm;
	port->pcm_close = close_pcm;
	port->pcm_free = room;
	port->pcm_queued = queued;
	port->tone_play = tones;
	port->tone_stop = stop_tones;
}
