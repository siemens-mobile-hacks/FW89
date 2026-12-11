/* SPDX-License-Identifier: MIT */
/* Standard MIDI Files: the first track's name as the title, and the duration (lib/midi). */
#include <stdlib.h>
#include <string.h>

#include <midi/midi.h>

#include "internal.h"

void midi_parse(struct ctx *c, uint64_t off) {
	uint64_t size = c->audio_end > off ? c->audio_end - off : 0;
	struct midi_info info;

	if (size < 14 || size > MIDI_FILE_MAX)
		return;
	uint8_t *data = malloc((size_t)size);

	if (!data)
		return;
	if (rd_read(&c->rd, off, data, (size_t)size) == size &&
	        midi_info(data, (size_t)size, &info) == 0) {
		size_t n = strlen(info.title);

		c->t->format = TAGS_FMT_MIDI;
		c->t->duration_ms = info.duration_ms;
		if (n)
			set_text(c, F_TITLE, legacy_enc(c, (const uint8_t *)info.title, n),
			        (const uint8_t *)info.title, n);
	}
	free(data);
}
