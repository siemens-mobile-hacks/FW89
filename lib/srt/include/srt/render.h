/* SPDX-License-Identifier: MIT */
/*
 * An SRT tone as PCM, for playing it like other music (doc/hw/srt.md, "Files"): each voice is a
 * square wave, as the ringer makes it, without what lies above the rate's half; vibration notes are
 * pauses. A tone that would never end is played for SRT_ENDLESS_MS, to the end of a pass.
 */
#pragma once

#include <srt/srt.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SRT_FILE_MAX      (8u + 0xFFFEu) /* a record: its head and the longest stream */
#define SRT_ENDLESS_MS    20000u
#define SRT_RENDER_MAX_MS 600000u /* a longer tone ends here */
/* So does one after this many commands: ten minutes of the shortest notes with six for each. */
#define SRT_RENDER_MAX_COMMANDS 1000000u

struct imy_event {
	uint16_t hz, ms;
	uint8_t volume;
};
struct imy_song {
	struct imy_event *events;
	unsigned count, duration;
	char name[64];
};
/* Input is modified. The caller frees events on success. */
bool imy_parse(struct imy_song *song, uint8_t *data, size_t size);
struct srt_render {
	const struct imy_song *song;
	unsigned index, volume;
	const uint8_t *words;
	size_t n;
	uint32_t rate;
	struct srt_reader reader;
	uint32_t ms;                /* of the notes before the current one */
	uint32_t pos, len;          /* of the current note, in frames */
	uint8_t voices;             /* that sound */
	uint32_t phase[3], step[3]; /* of 2^32 a period */
	bool ended;
};

void srt_render_init(struct srt_render *r, const uint8_t *words, size_t n, uint32_t rate);
/* Mono frames into pcm: how many, 0 at the end. */
size_t srt_render(struct srt_render *r, int16_t *pcm, size_t max);
/* Goes to the note that sounds at ms; the time reached, its start (at the end: the tone's length).
 */
uint32_t srt_render_seek(struct srt_render *r, uint32_t ms);
/* The whole tone's length in ms; 0 if it has no note. */
uint32_t srt_render_length(const uint8_t *words, size_t n);

#ifdef __cplusplus
}
#endif
