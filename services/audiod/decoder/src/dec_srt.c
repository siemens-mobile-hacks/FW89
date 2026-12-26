/* SPDX-License-Identifier: MIT */
/* The stock's tones as files (doc/hw/srt.md, "Files"), whole in memory. */
#include <stdlib.h>

#include <srt/render.h>

#include "internal.h"

#define SRT_RATE 44100

struct srt {
	uint8_t *data;
	uint32_t length_ms;
	struct srt_render render;
};

static int srt_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct srt *s = state;
	const uint8_t *words;
	uint8_t head[8];
	size_t n;

	if (!dec_pread(rd, head, sizeof(head), p->audio_start))
		return DEC_ERR_IO;
	const size_t size = sizeof(head) + dec_le16(head + 6);

	s->data = malloc(size);
	if (!s->data)
		return DEC_ERR_NOMEM;
	int ret = !dec_pread(rd, s->data, size, p->audio_start) ? DEC_ERR_IO
	          : srt_record_at(s->data, size, 0, &words, &n) ? DEC_ERR_FORMAT
	                                                        : DEC_OK;

	if (ret == DEC_OK) {
		s->length_ms = srt_render_length(words, n);
		srt_render_init(&s->render, words, n, SRT_RATE);
		if (!s->length_ms)
			ret = DEC_ERR_CORRUPT;
	}
	if (ret != DEC_OK)
		free(s->data);
	return ret;
}

static void srt_info(void *state, struct dec_info *out) {
	const struct srt *s = state;

	*out = (struct dec_info){.format = TAGS_FMT_SRT,
	        .channels = 1,
	        .seekable = true,
	        .sample_rate = SRT_RATE,
	        .duration_ms = s->length_ms};
}

static long srt_decode(void *state, int16_t *pcm, size_t max_frames) {
	return (long)srt_render(&((struct srt *)state)->render, pcm, max_frames);
}

static long srt_seek(void *state, uint32_t ms) {
	return (long)srt_render_seek(&((struct srt *)state)->render, ms);
}

static void srt_close(void *state) {
	free(((struct srt *)state)->data);
}

const struct dec_backend dec_backend_srt = {.name = "srt",
        .format = TAGS_FMT_SRT,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct srt),
        .open = srt_open,
        .info = srt_info,
        .decode = srt_decode,
        .seek = srt_seek,
        .close = srt_close};
