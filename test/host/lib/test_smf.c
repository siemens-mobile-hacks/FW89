/* SPDX-License-Identifier: MIT */
/* lib/midi's SMF reader on damaged files, each in a buffer of its exact size so that ASan sees
 * a read past the end. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "midi/midi.h"

static uint8_t *copy(const uint8_t *in, size_t len) {
	uint8_t *buf = malloc(len);
	if (!buf)
		abort();
	memcpy(buf, in, len);
	return buf;
}

/* A track whose last delta time ends exactly at the end of the file: no event follows it. */
static void delta_at_end(void) {
	static const uint8_t in[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
	                             'M', 'T', 'r', 'k', 0, 0, 0, 1, 0x00};
	uint8_t *buf = copy(in, sizeof(in));
	struct midi_file f;
	struct midi_event ev;
	struct midi_info info;

	CHECK_INT(midi_open(&f, buf, sizeof(in)), 0);
	CHECK_INT(midi_next(&f, &ev), 0);
	CHECK_INT(midi_info(buf, sizeof(in), &info), 0);
	CHECK_INT(info.duration_ms, 0);
	free(buf);
}

int main(void) {
	delta_at_end();
	return check_result("test_smf");
}
