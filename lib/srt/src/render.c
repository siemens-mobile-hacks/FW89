/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <srt/render.h>

#define AMPLITUDE 9000 /* one voice; as loud as music that isn't pressed to the limit */
#define EDGE_MS   2u   /* a note fades in and out, so that it doesn't click */

/* The next note; false at the end. */
static bool next_note(struct srt_render *r, uint32_t *note_ms) {
	struct srt_event ev;
	const uint32_t loops = r->reader.loops;

	if (r->ended || r->ms >= SRT_RENDER_MAX_MS || srt_next(&r->reader, &ev) != 1 ||
	        ev.type != SRT_EV_NOTE || (r->reader.loops != loops && r->ms >= SRT_ENDLESS_MS)) {
		r->ended = true;
		return false;
	}
	*note_ms = srt_note_ticks(ev.duration) * 60u / 13u;
	if (*note_ms > SRT_RENDER_MAX_MS - r->ms)
		*note_ms = SRT_RENDER_MAX_MS - r->ms;
	r->voices = 0;
	memset(r->phase, 0, sizeof(r->phase));
	for (unsigned int i = 0; ev.kind == SRT_NOTE_TONE && i < ev.voices; i++) {
		if (ev.freq[i] >= SRT_FREQ_LIMIT) {
			r->voices = 0;
			break;
		}
		if (ev.freq[i] > 50u) /* as the DSP's generator (fact 20) */
			r->step[r->voices++] = (uint32_t)(((uint64_t)ev.freq[i] << 32) / r->rate);
	}
	return true;
}

void srt_render_init(struct srt_render *r, const uint8_t *words, size_t n, uint32_t rate) {
	memset(r, 0, sizeof(*r));
	r->words = words;
	r->n = n;
	r->rate = rate;
	srt_reader_init(&r->reader, words, n);
}

/* What rounds a step of the square wave off so that it holds nothing above the rate's half
 * (PolyBLEP): t is the phase after the step, dt the phase of a frame, both of 2^32. */
static float rounding(uint32_t t, uint32_t dt) {
	if (t < dt) {
		const float x = (float)t / (float)dt;
		return x + x - x * x - 1.0f;
	}
	if (t > 0u - dt) {
		const float x = (float)(0u - t) / (float)dt;
		return x * x - x - x + 1.0f;
	}
	return 0.0f;
}

static float square(uint32_t phase, uint32_t step) {
	return (phase < 0x80000000u ? 1.0f : -1.0f) + rounding(phase, step) -
	       rounding(phase + 0x80000000u, step);
}

size_t srt_render(struct srt_render *r, int16_t *pcm, size_t max) {
	const uint32_t edge = EDGE_MS * r->rate / 1000u;
	size_t done = 0;

	while (done < max) {
		if (r->pos == r->len) {
			uint32_t ms;

			if (!next_note(r, &ms))
				break;
			r->ms += ms;
			r->pos = 0;
			r->len = (uint32_t)((uint64_t)ms * r->rate / 1000u);
		}
		for (; done < max && r->pos < r->len; r->pos++, done++) {
			const uint32_t left = r->len - r->pos, near = r->pos < left ? r->pos : left;
			float v = 0;

			for (unsigned int i = 0; i < r->voices; i++) {
				v += square(r->phase[i], r->step[i]);
				r->phase[i] += r->step[i];
			}
			if (near < edge)
				v *= (float)near / (float)edge;
			pcm[done] = (int16_t)(v * (AMPLITUDE * 1.0f));
		}
	}
	return done;
}

uint32_t srt_render_seek(struct srt_render *r, uint32_t ms) {
	uint32_t note;

	srt_render_init(r, r->words, r->n, r->rate);
	while (next_note(r, &note)) {
		if (r->ms + note > ms) {
			const uint32_t at = r->ms;

			r->ms += note;
			r->len = (uint32_t)((uint64_t)note * r->rate / 1000u);
			return at;
		}
		r->ms += note;
	}
	return r->ms;
}

uint32_t srt_render_length(const uint8_t *words, size_t n) {
	struct srt_render r;
	uint32_t note;

	srt_render_init(&r, words, n, 8000);
	while (next_note(&r, &note))
		r.ms += note;
	return r.ms;
}
