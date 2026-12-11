/* SPDX-License-Identifier: MIT */
/* The scheduler: a file's events into 5 ms slots, four slots per frame (doc/hw/dsp-midi.md fact 7). */
#include <string.h>

#include "midi/midi.h"

static uint64_t slot_us(const struct midi_player *p, int64_t slot) {
	return p->lead_us + (slot <= p->origin ? 0 : (uint64_t)(slot - p->origin) * MIDI_SLOT_US);
}

/* The stock starts at the first note: the silence before it is skipped. */
static uint64_t first_note_us(struct midi_file *f) {
	struct midi_event ev;
	uint64_t us = 0;

	midi_rewind(f);
	while (midi_next(f, &ev) > 0)
		if (ev.kind == MIDI_EV_CHANNEL && (ev.status & 0xF0) == 0x90 && ev.d2) {
			us = ev.us;
			break;
		}
	midi_rewind(f);
	return us;
}

int midi_player_open(struct midi_player *p, const uint8_t *data, size_t len,
        const struct midi_bank *bank) {
	memset(p, 0, sizeof(*p));
	midi_synth_init(&p->synth, bank);
	p->loops = 1;
	int err = midi_open(&p->file, data, len);

	if (!err)
		p->lead_us = p->skip_us = first_note_us(&p->file);
	return err;
}

static void fetch(struct midi_player *p) {
	if (p->have_ev || p->file_done)
		return;
	if (midi_next(&p->file, &p->ev) > 0)
		p->have_ev = true;
	else
		p->file_done = true;
}

/* The file has played to its end and every record has gone out. */
static bool at_end(const struct midi_player *p) {
	return p->file_done && !midi_synth_pending(&p->synth) && slot_us(p, p->slot) >= p->end_us;
}

static void restart(struct midi_player *p) {
	uint8_t master = p->synth.master;

	midi_rewind(&p->file);
	midi_synth_reset(&p->synth);
	p->synth.master = master;
	p->have_ev = p->file_done = false;
	p->end_us = 0;
	p->origin = p->slot;
	p->lead_us = p->skip_us;
}

bool midi_player_frame(struct midi_player *p, uint16_t frame[MIDI_FRAME_WORDS]) {
	bool any = false;

	for (unsigned int k = 0; k < MIDI_LANES; k++) {
		uint64_t until = slot_us(p, p->slot) + MIDI_SLOT_US;

		for (;;) {
			fetch(p);
			if (!p->have_ev || p->ev.us >= until)
				break;
			if (p->ev.us > p->end_us)
				p->end_us = p->ev.us;
			midi_synth_event(&p->synth, &p->ev);
			p->have_ev = false;
		}
		midi_synth_lane(&p->synth, &frame[k * MIDI_LANE_WORDS]);
		if (frame[k * MIDI_LANE_WORDS] != MIDI_LANE_EMPTY)
			any = true;
		p->slot++;
		if (at_end(p) && p->loops != 1) {
			if (p->loops > 1)
				p->loops--;
			restart(p);
		}
	}
	return any || !at_end(p);
}

void midi_player_seek(struct midi_player *p, uint32_t ms) {
	uint64_t target = (uint64_t)ms * 1000;

	restart(p);
	p->synth.silent = true;
	for (;;) {
		fetch(p);
		if (!p->have_ev || p->ev.us >= target)
			break;
		if (p->ev.us > p->end_us)
			p->end_us = p->ev.us;
		midi_synth_event(&p->synth, &p->ev);
		p->have_ev = false;
	}
	p->synth.silent = false;
	p->lead_us = 0;
	p->origin = p->slot - (int64_t)(target / MIDI_SLOT_US);
}

uint32_t midi_player_position_ms(const struct midi_player *p) {
	return (uint32_t)(slot_us(p, p->slot) / 1000);
}
