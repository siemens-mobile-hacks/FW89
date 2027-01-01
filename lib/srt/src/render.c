/* SPDX-License-Identifier: MIT */
#include <string.h>
#include <stdlib.h>

#include <srt/render.h>

#define AMPLITUDE 9000 /* one voice; as loud as music that isn't pressed to the limit */
#define EDGE_MS   2u   /* a note fades in and out, so that it doesn't click */

/* The next note; false at the end. */
static bool next_note(struct srt_render *r, uint32_t *note_ms) {
	if (r->song) {
		if (r->index >= r->song->count)
			return false;
		const struct imy_event *e = r->song->events + r->index++;
		*note_ms = e->ms;
		r->voices = e->hz && e->hz < r->rate / 2;
		r->volume = e->volume;
		r->phase[0] = 0;
		r->step[0] = (uint32_t)(((uint64_t)e->hz << 32) / r->rate);
		return true;
	}
	struct srt_event ev;
	const uint32_t loops = r->reader.loops;

	if (r->ended || r->ms >= SRT_RENDER_MAX_MS || srt_next(&r->reader, &ev) != 1 ||
	        ev.type != SRT_EV_NOTE || (r->reader.loops != loops && r->ms >= SRT_ENDLESS_MS) ||
	        r->reader.commands > SRT_RENDER_MAX_COMMANDS) {
		r->ended = true;
		return false;
	}
	*note_ms = srt_note_ms(ev.duration);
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

/* iMelody's articulation can split each beat into two fractional sample
 * lengths. Use their absolute boundaries so rounding never accumulates. */
static uint32_t samples(const struct srt_render *r, uint32_t ms) {
	if (!r->song)
		return (uint32_t)((uint64_t)ms * r->rate / 1000u);
	return (uint32_t)((uint64_t)r->ms * r->rate / 1000u - (uint64_t)(r->ms - ms) * r->rate / 1000u);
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
			r->len = samples(r, ms);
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
			if (r->song)
				v *= r->volume / 15.0f;
			pcm[done] = (int16_t)(v * (AMPLITUDE * 1.0f));
		}
	}
	return done;
}

uint32_t srt_render_seek(struct srt_render *r, uint32_t ms) {
	uint32_t note;

	const struct imy_song *song = r->song;
	srt_render_init(r, r->words, r->n, r->rate);
	r->song = song;
	while (next_note(r, &note)) {
		if (r->ms + note > ms) {
			const uint32_t at = r->ms;

			r->ms += note;
			r->len = samples(r, note);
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

/* iMelody CLASS1.0. Bound both the number of decoded events and the work
 * performed by loops containing only control instructions. */
static int number(char **at) {
	char *s = *at;
	if (*s < '0' || *s > '9')
		return -1;
	int v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + *s++ - '0';
		if (v > 65535)
			return -1;
	}
	*at = s;
	return v;
}
static bool emit(struct imy_song *song, unsigned hz, unsigned ms, unsigned volume) {
	if (!ms)
		return true;
	if (song->count >= 8192 || ms > SRT_RENDER_MAX_MS - song->duration)
		return false;
	if (!(song->count % 128)) {
		void *events = realloc(song->events, (song->count + 128) * sizeof(struct imy_event));
		if (!events)
			return false;
		song->events = events;
	}
	song->events[song->count++] = (struct imy_event){hz, ms, volume};
	song->duration += ms;
	return true;
}
static int level(char **p, int old) {
	if (**p == '+') {
		(*p)++;
		return old < 15 ? old + 1 : 15;
	}
	if (**p == '-') {
		(*p)++;
		return old ? old - 1 : 0;
	}
	return number(p);
}
bool imy_parse(struct imy_song *song, uint8_t *data, size_t size) {
	memset(song, 0, sizeof(*song));
	if (size < 26 || size > SRT_FILE_MAX || memcmp(data, "BEGIN:IMELODY", 13) ||
	        memchr(data, 0, size))
		return false;
	char *buf = (char *)data;
	while (size && (buf[size - 1] == '\n' || buf[size - 1] == '\r'))
		size--;
	if (size < 12 || memcmp(buf + size - 12, "\nEND:IMELODY", 12))
		return false;
	buf[size - 12] = 0;
	int beat = 120, style = 0, volume = 10;
	char *p = buf;
	while (p) {
		if (!strncmp(p, "MELODY:", 7)) {
			p += 7;
			break;
		}
		char *line = p;
		p = strchr(p, '\n');
		if (p)
			*p++ = 0;
		if (!strncmp(line, "NAME:", 5)) {
			size_t n = strcspn(line + 5, "\r");
			if (n >= sizeof(song->name))
				n = sizeof(song->name) - 1;
			memcpy(song->name, line + 5, n);
		} else if (!strncmp(line, "BEAT:", 5)) {
			line += 5;
			beat = number(&line);
		} else if (!strncmp(line, "STYLE:", 6)) {
			line += 6;
			if (*line == 'S')
				line++;
			style = number(&line);
		} else if (!strncmp(line, "VOLUME:", 7)) {
			line += 7;
			if (*line == 'V')
				line++;
			volume = level(&line, volume);
		}
	}
	if (!p || beat < 25 || beat > 900 || style < 0 || style > 2 || volume < 0 || volume > 15)
		return false;
	char *out = p;
	for (char *s = p; *s; s++)
		if (*s != '\r' && *s != '\n' && *s != ' ' && *s != '\t')
			*out++ = *s;
	*out = 0;
	char *loop = NULL;
	int repeats = -1;
	unsigned steps = 0, started = 0;
	while (*p) {
		if (++steps > 32768)
			goto fail;
		if (*p == '(') {
			if (loop)
				goto fail;
			loop = ++p;
			started = song->duration;
			continue;
		}
		if (*p == '@') {
			if (!loop || started == song->duration)
				goto fail;
			p++;
			int count = number(&p);
			if (count < 0)
				goto fail;
			if (*p == 'V') {
				p++;
				volume = level(&p, volume);
				if (volume < 0 || volume > 15)
					goto fail;
			}
			if (*p++ != ')')
				goto fail;
			if (repeats < 0)
				repeats = count;
			if (count ? --repeats > 0 : song->duration < SRT_ENDLESS_MS)
				p = loop;
			else {
				loop = NULL;
				repeats = -1;
			}
			continue;
		}
		if (*p == 'V') {
			p++;
			volume = level(&p, volume);
			if (volume < 0 || volume > 15)
				goto fail;
			continue;
		}
		static const char *const commands[] = {
		        "ledoff", "ledon", "vibeon", "vibeoff", "backon", "backoff"};
		unsigned i = 0;
		for (; i < 6; i++)
			if (!strncmp(p, commands[i], strlen(commands[i]))) {
				p += strlen(commands[i]);
				break;
			}
		if (i < 6)
			continue;
		int octave = 4;
		if (*p == '*') {
			p++;
			octave = *p++ - '0';
			if (octave < 0 || octave > 8)
				goto fail;
		}
		int shift = *p == '#' ? 1 : *p == '&' ? -1 : 0;
		if (shift)
			p++;
		unsigned hz = 0;
		if (*p != 'r') {
			static const int semitones[] = {9, 11, 0, 2, 4, 5, 7};
			static const unsigned top[] = {16744, 17740, 18795, 19912, 21096, 22351, 23680, 25088,
			        26580, 28160, 29834, 31609};
			if (*p < 'a' || *p > 'g')
				goto fail;
			int pitch = semitones[*p - 'a'] + shift;
			if (pitch < 0 || pitch > 11)
				goto fail;
			unsigned div = 1u << (9 - octave);
			hz = (top[pitch] + div / 2) / div;
		}
		p++;
		int length = *p++ - '0';
		if (length < 0 || length > 5)
			goto fail;
		unsigned denominator = (unsigned)beat << length, unit = 240000;
		if (*p == '.') {
			unit = 360000;
			p++;
		} else if (*p == ':') {
			unit = 420000;
			p++;
		} else if (*p == ';') {
			unit = 160000;
			p++;
		}
		unsigned ms = (unit + denominator / 2) / denominator;
		unsigned gap = hz ? (style == 0 ? ms / 21 : style == 2 ? ms / 2 : 0) : 0;
		if (!emit(song, hz, ms - gap, volume) || !emit(song, 0, gap, 0))
			goto fail;
	}
	if (!loop && song->count)
		return true;
fail:
	free(song->events);
	song->events = NULL;
	return false;
}
