/* SPDX-License-Identifier: MIT */
/* The stock's tones as files (lib/srt): only how long one plays. */
#include <stdlib.h>
#include <string.h>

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
	if (rd_read(&c->rd, off, data, len) == len) {
		if (size == len && !memcmp(data, "BEGIN:", 6)) {
			struct imy_song song;
			if (imy_parse(&song, data, len)) {
				c->t->format = TAGS_FMT_IMY;
				c->t->duration_ms = song.duration;
				const uint8_t *name = (const uint8_t *)song.name;
				const size_t k = strlen(song.name);

				set_text(c, F_TITLE, legacy_enc(c, name, k), name, k);
				free(song.events);
			}
		} else if (!srt_file(data, len, &words, &n)) {
			c->t->format = TAGS_FMT_SRT;
			c->t->duration_ms = srt_render_length(words, n);
		}
	}
	free(data);
}
