/* SPDX-License-Identifier: MIT */
#include "port.h"
#include <stdlib.h>

static void close_pcm(void *arg) {
	struct game *g = arg;
	if (g->feed)
		fw89_audio_stream_finish(g->feed);
	g->feed = NULL;
}

static int open_pcm(void *arg, int rate, int channels) {
	struct game *g = arg;
	close_pcm(g);
	if (rate <= 0 || fw89_audio_stream_open(rate, channels, &g->feed))
		return -1;
	g->channels = channels;
	g->rate = rate;
	return 0;
}

static int queued(void *arg) {
	struct game *g = arg;
	return g->feed ? (int)fw89_audio_stream_queued_frames(g->feed) : 0;
}

static int room(void *arg) {
	struct game *g = arg;
	/* Nano can resume after close. Advertise a first chunk until write
	 * reopens the stream and returns the number actually accepted. */
	if (!g->feed)
		return g->rate ? 4096 : 0;
	int frames = (int)fw89_audio_stream_writable_frames(g->feed);
	/* Nano retries a full queue forever. On interruption let the next
	 * write report the failure to the player. */
	if (!frames && fw89_audio_stream_write(g->feed, NULL, 0) < 0)
		return 1;
	return frames;
}

static int write_pcm(void *arg, const nj_s2 *samples, int frames) {
	struct game *g = arg;
	if (frames < 0 || (!g->feed && open_pcm(g, g->rate, g->channels)))
		return -1;
	int written = fw89_audio_stream_write(g->feed, samples, frames);
	return written < 0 ? -1 : written;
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
			unsigned hz = t.freq_hz > 16000 ? 16000 : t.freq_hz;
			unsigned ms = t.duration_ms > 4095 ? 4095 : t.duration_ms;
			fw89_audio_play_tone(hz, ms, 1 + t.volume * (FW89_VOLUME_MAX - 1) / 100);
		}
	}
}
static int tones(void *arg, const nj_audio_tone *seq, int count) {
	struct game *g = arg;
	stop_tones(g);
	if (count <= 0 || count > 4096)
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
		fw89_audio_stream_close(g->feed);
		g->feed = NULL;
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
