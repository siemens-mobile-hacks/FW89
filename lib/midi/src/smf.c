/* SPDX-License-Identifier: MIT */
/* Standard MIDI File reader: format 0 and 1, tracks merged in time order. */
#include <errno.h>
#include <string.h>

#include "midi/midi.h"

#define DEFAULT_TEMPO 500000u

static uint32_t be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint16_t be16(const uint8_t *p) {
	return (uint16_t)(p[0] << 8 | p[1]);
}

/* A variable-length quantity of up to 4 bytes; false if it runs past end. */
static bool vlq(const uint8_t **pp, const uint8_t *end, uint32_t *out) {
	const uint8_t *p = *pp;
	uint32_t v = 0;

	for (int i = 0; i < 4; i++) {
		if (p >= end)
			return false;
		uint8_t b = *p++;

		v = v << 7 | (b & 0x7Fu);
		if (!(b & 0x80)) {
			*pp = p;
			*out = v;
			return true;
		}
	}
	return false;
}

/* As the stock, wherever it is: in a RIFF file, or after a ringtone's own header. */
static size_t header(const uint8_t *data, size_t len) {
	size_t at = 0;

	while (at + 14 <= len && memcmp(data + at, "MThd", 4))
		at++;
	return at;
}

bool midi_is_smf(const uint8_t *data, size_t len) {
	return data && header(data, len) + 14 <= len;
}

/* Reads the delta time before the track's next event, or ends the track. */
static void next_delta(struct midi_track *t) {
	uint32_t delta;

	if (t->done)
		return;
	if (t->p >= t->end || !vlq(&t->p, t->end, &delta))
		t->done = true;
	else
		t->tick += delta;
}

void midi_rewind(struct midi_file *f) {
	const uint8_t *p = f->data + 8 + be32(f->data + 4), *end = f->data + f->len;
	unsigned int n = 0;

	while (n < f->n_tracks && end - p >= 8) {
		uint32_t size = be32(p + 4);
		const uint8_t *body = p + 8;
		const uint8_t *body_end = (size_t)(end - body) < size ? end : body + size;

		if (memcmp(p, "MTrk", 4) == 0) {
			struct midi_track *t = &f->tracks[n++];

			memset(t, 0, sizeof(*t));
			t->p = body;
			t->end = body_end;
			next_delta(t);
		}
		p = body_end;
	}
	f->n_tracks = (uint16_t)n;
	f->tempo = DEFAULT_TEMPO;
	f->base_tick = 0;
	f->base_us = 0;
}

int midi_open(struct midi_file *f, const uint8_t *data, size_t len) {
	memset(f, 0, sizeof(*f));
	const size_t at = data ? header(data, len) : 0;
	if (!data || at + 14 > len)
		return -EINVAL;
	if (len > MIDI_FILE_MAX)
		return -EFBIG;

	data += at;
	len -= at;
	uint32_t hlen = be32(data + 4);

	if (hlen < 6 || hlen > len - 8)
		return -EINVAL;
	f->data = data;
	f->len = len;
	f->format = be16(data + 8);
	f->n_tracks = be16(data + 10);
	f->division = be16(data + 12);
	if (f->division & 0x8000 || f->format > 1)
		return -ENOTSUP;
	if (f->division == 0 || f->n_tracks == 0)
		return -EINVAL;
	if (f->n_tracks > MIDI_TRACKS_MAX)
		f->n_tracks = MIDI_TRACKS_MAX;
	midi_rewind(f);
	return f->n_tracks ? 0 : -EINVAL;
}

static uint64_t tick_us(const struct midi_file *f, uint32_t tick) {
	return f->base_us + (uint64_t)(tick - f->base_tick) * f->tempo / f->division;
}

/* Decodes the event at t->p into ev; false (and the track ends) when it's damaged. */
static bool decode(struct midi_track *t, struct midi_event *ev) {
	const uint8_t *p = t->p, *end = t->end;
	uint32_t len;

	if (p >= end)
		return false;
	uint8_t b = *p;
	if (b >= 0xF0) {
		p++;
		if (b == 0xFF) {
			if (p >= end)
				return false;
			ev->kind = MIDI_EV_META;
			ev->status = *p++;
		} else if (b == 0xF0 || b == 0xF7) {
			ev->kind = MIDI_EV_SYSEX;
			ev->status = b;
		} else {
			return false;
		}
		if (!vlq(&p, end, &len) || len > (size_t)(end - p))
			return false;
		ev->data = p;
		ev->len = len;
		t->p = p + len;
		return true;
	}
	if (b & 0x80) {
		t->status = b;
		p++;
	} else if (!t->status) {
		return false;
	}
	unsigned int n = (t->status & 0xE0) == 0xC0 ? 1 : 2;

	if ((size_t)(end - p) < n)
		return false;
	ev->kind = MIDI_EV_CHANNEL;
	ev->status = t->status;
	ev->d1 = p[0] & 0x7F;
	ev->d2 = n == 2 ? (p[1] & 0x7F) : 0;
	t->p = p + n;
	return true;
}

int midi_next(struct midi_file *f, struct midi_event *ev) {
	for (;;) {
		struct midi_track *t = NULL;

		for (unsigned int i = 0; i < f->n_tracks; i++) {
			struct midi_track *c = &f->tracks[i];

			if (!c->done && (!t || c->tick < t->tick))
				t = c;
		}
		if (!t)
			return 0;
		memset(ev, 0, sizeof(*ev));
		ev->us = tick_us(f, t->tick);
		ev->track = (uint8_t)(t - f->tracks);
		if (!decode(t, ev)) {
			t->done = true;
			continue;
		}
		if (ev->kind == MIDI_EV_META && ev->status == MIDI_META_END) {
			t->done = true;
		} else {
			if (ev->kind == MIDI_EV_META && ev->status == MIDI_META_TEMPO && ev->len >= 3) {
				uint32_t tempo = (uint32_t)ev->data[0] << 16 | ev->data[1] << 8 | ev->data[2];

				if (tempo) {
					f->base_us = ev->us;
					f->base_tick = t->tick;
					f->tempo = tempo;
				}
			}
			next_delta(t);
		}
		return 1;
	}
}

int midi_info(const uint8_t *data, size_t len, struct midi_info *info) {
	struct midi_file f;
	struct midi_event ev;
	int err = midi_open(&f, data, len);

	memset(info, 0, sizeof(*info));
	if (err)
		return err;
	info->format = f.format;
	info->n_tracks = f.n_tracks;
	while (midi_next(&f, &ev) > 0) {
		if (ev.us / 1000 > info->duration_ms)
			info->duration_ms = (uint32_t)(ev.us / 1000);
		if (ev.kind == MIDI_EV_META && ev.status == MIDI_META_TITLE && !info->title[0] &&
		        ev.track == 0) {
			size_t n = ev.len < MIDI_TITLE_MAX - 1 ? ev.len : MIDI_TITLE_MAX - 1;

			memcpy(info->title, ev.data, n);
			info->title[n] = '\0';
			while (n && (info->title[n - 1] == ' ' || info->title[n - 1] == '\0'))
				info->title[--n] = '\0';
		}
	}
	return 0;
}
