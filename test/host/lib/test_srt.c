/* SPDX-License-Identifier: MIT */
/*
 * lib/srt: the tokenizer of the stock's SRT tone streams (doc/hw/srt.md, facts 1-5) on synthetic
 * streams: notes of one to three voices, the vibration motor and nothing, the commands with
 * their arguments, and the ends.
 */
#include <errno.h>

#include "check.h"
#include "srt/srt.h"

/* Reads every event to the end; the types it saw, in order. */
static size_t types(const uint16_t *w, size_t n, enum srt_event_type *out, size_t cap,
                    struct srt_event *last) {
	struct srt_reader r;
	struct srt_event ev;
	size_t k = 0;

	srt_reader_init(&r, w, n);
	while (k < cap && srt_next(&r, &ev) == 1) {
		out[k++] = ev.type;
		if (last)
			*last = ev;
	}
	CHECK_INT(srt_next(&r, &ev), 0);
	return k;
}

static void test_notes(void) {
	static const uint16_t one[] = {4, 40, 0xFFFB};
	static const uint16_t three[] = {0xFFF6, 3, 4, 8, 12, 40, 0xFFF6, 2, 5, 9, 30, 0xFFFC};
	enum srt_event_type t[8];
	struct srt_event ev;

	CHECK_INT(types(one, 3, t, 8, &ev), 2);
	CHECK_INT(t[0], SRT_EV_NOTE);
	CHECK_INT(t[1], SRT_EV_END);
	CHECK_INT(ev.type, SRT_EV_END);
	CHECK_INT(ev.arg, 0xFFFB);
	CHECK_INT(ev.at, 2);

	CHECK_INT(types(three, 12, t, 8, &ev), 5);
	CHECK_INT(t[0], SRT_EV_TARGET);
	CHECK_INT(t[1], SRT_EV_NOTE);
	CHECK_INT(t[2], SRT_EV_TARGET);
	CHECK_INT(t[3], SRT_EV_NOTE);
	CHECK_INT(t[4], SRT_EV_END);

}

static void test_voices(void) {
	static const uint16_t three[] = {0xFFF6, 3, 4, 8, 12, 40};
	static const uint16_t two[] = {0xFFF6, 2, 5, 9, 30, 7, 11, 20};
	static const uint16_t vibra[] = {0xFFF1, 30, 1, 10, 0xFFFB};
	static const uint16_t nothing[] = {0xFFFF, 5, 0xFFFB};
	struct srt_reader r;
	struct srt_event ev;

	srt_reader_init(&r, three, 6);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_TARGET);
	CHECK_INT(ev.arg, 3);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.voices, 3);
	CHECK_INT(ev.freq[0], 4);
	CHECK_INT(ev.freq[1], 8);
	CHECK_INT(ev.freq[2], 12);
	CHECK_INT(ev.duration, 40);

	srt_reader_init(&r, two, 8);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.voices, 2);
	CHECK_INT(ev.freq[1], 9);
	CHECK_INT(ev.freq[2], 0);
	CHECK_INT(ev.duration, 30);
	CHECK_INT(ev.at, 2);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.voices, 2);
	CHECK_INT(ev.freq[0], 7);
	CHECK_INT(ev.freq[1], 11);
	CHECK_INT(ev.duration, 20);
	CHECK_INT(srt_next(&r, &ev), 0);

	/* A note with fewer words than the voice count asks for ends the tone. */
	srt_reader_init(&r, two, 7);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), -EBADMSG);

	srt_reader_init(&r, vibra, 5);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.freq[0], SRT_VIBRA);
	CHECK_INT(ev.duration, 30);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.freq[0], 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);

	srt_reader_init(&r, nothing, 3);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.freq[0], SRT_NOTHING);
}

static void test_commands(void) {
	static const uint16_t loop[] = {0xFFFA, 4, 20, 0xFFF7, 3, 0xFFF6, 1, 5, 25, 0xFFF8, 0xFFF9,
	                                0xFFF5, 0xFFFD};
	static const uint16_t bad_target[] = {0xFFF6, 7};
	static const uint16_t bad_command[] = {1, 10, 0xFFF2, 0};
	static const uint16_t short_note[] = {0xFFF6, 3, 4, 8};
	static const uint16_t late_command[] = {0xFFF6, 2, 4, 0xFFF6, 10};
	struct srt_reader r;
	struct srt_event ev;

	srt_reader_init(&r, loop, 13);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_MARKER);
	CHECK_INT(ev.at, 0);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_REPEAT);
	CHECK_INT(ev.arg, 3);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_TARGET);
	CHECK_INT(ev.arg, 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.voices, 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_JUMP);
	CHECK_INT(ev.arg, SRT_JUMP_BACK);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.arg, SRT_JUMP_END);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_BLOCK_END);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);
	CHECK_INT(ev.arg, 0xFFFD);
	CHECK_INT(srt_next(&r, &ev), 0);

	srt_reader_init(&r, bad_target, 2);
	CHECK_INT(srt_next(&r, &ev), -EBADMSG);
	CHECK_INT(ev.type, SRT_EV_BAD);
	CHECK_INT(ev.arg, 7);
	CHECK_INT(srt_next(&r, &ev), 0);

	srt_reader_init(&r, bad_command, 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), -EBADMSG);
	CHECK_INT(ev.arg, 0xFFF2);

	srt_reader_init(&r, short_note, 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), -EBADMSG);
	CHECK_INT(ev.type, SRT_EV_BAD);

	srt_reader_init(&r, late_command, 5);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), -EBADMSG);
	CHECK_INT(ev.arg, 0xFFF6);
	CHECK_INT(ev.at, 2);
}

int main(void) {
	test_notes();
	test_voices();
	test_commands();
	return check_result("test_srt");
}
