/* SPDX-License-Identifier: MIT */
/* MIDI files through lib/midi's ARM synth, for outputs without a DSP synth (the SGOLD speaker). */
#include <errno.h>
#include <stdlib.h>

#include "internal.h"
#include "midi/midi.h"

#define MIDI_PCM_RATE 16000u

struct midi_dec {
	struct midi_pcm *pcm;
	uint8_t *data;
	uint32_t duration_ms;
};

static void midi_dec_close(void *state) {
	struct midi_dec *m = state;

	free(m->pcm);
	free(m->data);
	m->pcm = NULL;
	m->data = NULL;
}

static int midi_dec_open(void *state, const struct dec_reader *rd, const struct dec_probe *probe) {
	struct midi_dec *m = state;
	uint64_t size = probe->size;
	struct midi_info info;

	if (size == 0 || size > MIDI_FILE_MAX)
		return DEC_ERR_UNSUPPORTED;
	m->data = malloc((size_t)size);
	m->pcm = malloc(sizeof(*m->pcm));
	if (!m->data || !m->pcm) {
		midi_dec_close(m);
		return DEC_ERR_NOMEM;
	}
	if (!dec_pread(rd, m->data, (size_t)size, 0)) {
		midi_dec_close(m);
		return DEC_ERR_IO;
	}
	int err = midi_pcm_open(m->pcm, m->data, (size_t)size, MIDI_PCM_RATE);
	if (err == 0)
		err = midi_info(m->data, (size_t)size, &info);
	if (err) {
		midi_dec_close(m);
		return err == -ENOTSUP ? DEC_ERR_UNSUPPORTED : DEC_ERR_FORMAT;
	}
	m->duration_ms = info.duration_ms;
	return DEC_OK;
}

static void midi_dec_info(void *state, struct dec_info *out) {
	const struct midi_dec *m = state;

	*out = (struct dec_info){.format = TAGS_FMT_MIDI,
	        .channels = 1,
	        .seekable = true,
	        .sample_rate = MIDI_PCM_RATE,
	        .duration_ms = m->duration_ms};
}

static long midi_dec_decode(void *state, int16_t *pcm, size_t max_frames) {
	return (long)midi_pcm_render(((struct midi_dec *)state)->pcm, pcm, max_frames);
}

static long midi_dec_seek(void *state, uint32_t ms) {
	struct midi_dec *m = state;

	midi_pcm_seek(m->pcm, ms);
	return (long)midi_pcm_position_ms(m->pcm);
}

const struct dec_backend dec_backend_midi = {
        .name = "midi-arm",
        .format = TAGS_FMT_MIDI,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct midi_dec),
        .open = midi_dec_open,
        .info = midi_dec_info,
        .decode = midi_dec_decode,
        .seek = midi_dec_seek,
        .close = midi_dec_close,
};
