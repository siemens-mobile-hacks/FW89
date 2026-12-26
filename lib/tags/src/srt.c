/* SPDX-License-Identifier: MIT */
/* The stock's tones as files (lib/srt): only how long one plays. */
#include <stdlib.h>

#include <srt/render.h>

#include "internal.h"

void srt_parse(struct ctx *c, uint64_t off) {
	const uint64_t size = c->audio_end > off ? c->audio_end - off : 0;
	const uint8_t *words;
	size_t n;

	if (size < 10)
		return;
	const size_t len = size < SRT_FILE_MAX ? (size_t)size : SRT_FILE_MAX;
	uint8_t *data = malloc(len);

	if (!data)
		return;
	if (rd_read(&c->rd, off, data, len) == len && srt_record_at(data, len, 0, &words, &n) == 0) {
		c->t->format = TAGS_FMT_SRT;
		c->t->duration_ms = srt_render_length(words, n);
	}
	free(data);
}
