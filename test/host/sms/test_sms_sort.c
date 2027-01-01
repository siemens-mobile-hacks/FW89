/* SPDX-License-Identifier: MIT */
/* The purpose of an incoming message, rule by rule, and with input no network should send. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "sms_sort.h"

#define VOICE TELEPHONY_SMS_WAITING_VOICE

/* An SMS-DELIVER in memory of exactly its length, so that the sanitizer sees every read past it. */
static struct sms_sort sort(uint8_t first, const char *from, size_t from_n, uint8_t pid, uint8_t dcs,
        uint8_t udl, const void *ud, size_t n) {
	struct sms_sort out;
	size_t len = 1 + from_n + 2 + 7 + 1 + n, i = 0;
	uint8_t *p = malloc(len);

	assert(p);
	p[i++] = first;
	memcpy(p + i, from, from_n);
	i += from_n;
	p[i++] = pid;
	p[i++] = dcs;
	memset(p + i, 0, 7);
	i += 7;
	p[i++] = udl;
	if (n)
		memcpy(p + i, ud, n);
	sms_sort(p, len, &out);
	free(p);
	return out;
}

#define NUMBER "\x04\x91\x21\x43", 4
#define PLAIN(pid, dcs) sort(0, NUMBER, pid, dcs, 1, "A", 1)
#define CPHS(on, about, udl, ud, n) sort(0, "\x04\xd0" on about, 4, 0, 0, udl, ud, n)
#define UDH(dcs, ud) sort(0x40, NUMBER, 0, dcs, sizeof(ud) - 1, ud, sizeof(ud) - 1)

int main(void) {
	struct sms_sort s = PLAIN(0, 0);
	assert(!s.kinds && !s.drop && !s.flash && !s.replace);

	/* By the coding: C discards the text, D and E keep it; bit 2 must be 0. */
	s = PLAIN(0, 0xc8);
	assert(s.kinds == 1 << VOICE && s.count[VOICE] == 0xff && s.drop);
	s = PLAIN(0, 0xc0);
	assert(s.kinds == 1 << VOICE && !s.count[VOICE] && s.drop);
	s = PLAIN(0, 0xda);
	assert(s.kinds == 1 << 2 && s.count[2] == 0xff && !s.drop);
	assert(!PLAIN(0, 0xe9).drop && PLAIN(0, 0xe9).kinds == 2);
	assert(!PLAIN(0, 0xcc).kinds && !PLAIN(0, 0xcc).drop);

	/* By the user data header: several, with counts. Unknown kinds and short elements don't count. */
	s = UDH(4, "\x08\x01\x02\x00\x03\x01\x02\x82\x07x");
	assert(s.kinds == (1 | 4) && s.count[0] == 3 && s.count[2] == 7 && !s.drop);
	assert(UDH(4, "\x04\x01\x02\x00\x00").drop);
	assert(!UDH(4, "\x04\x01\x02\x04\x05").kinds && !UDH(4, "\x04\x01\x02\x04\x05").drop);
	assert(!UDH(4, "\x03\x01\x01\x00").kinds);
	assert(!UDH(0xc8, "\x04\x01\x02\x80\x02").drop); /* one says to keep it */
	assert(UDH(0xc8, "\x04\x01\x02\x00\x02").count[VOICE] == 2);
	/* Lengths past the element, the header and the message. */
	assert(!UDH(4, "\x04\x01\x20\x00\x03").kinds);
	assert(!UDH(4, "\x40\x01\x02\x00\x03").kinds);
	assert(!UDH(4, "\xff").kinds && !UDH(4, "\x01\x01").kinds);
	assert(!sort(0x40, NUMBER, 0, 4, 0, NULL, 0).kinds);

	/* CPHS: a sender of two octets; no text or a space is not kept; line 2 is nobody's here. */
	s = CPHS("\x11", "\x00", 0, NULL, 0);
	assert(s.kinds == 1 && s.count[VOICE] == 0xff && s.drop);
	s = CPHS("\x10", "\x80", 1, " ", 1);
	assert(s.kinds == 1 && !s.count[VOICE] && s.drop);
	assert(!CPHS("\x11", "\x00", 1, "A", 1).drop && CPHS("\x11", "\x00", 1, "A", 1).kinds == 1);
	assert(CPHS("\x11", "\x00", 1, NULL, 0).drop); /* the text is cut off */
	assert(!CPHS("\x91", "\x00", 0, NULL, 0).kinds && CPHS("\x91", "\x00", 0, NULL, 0).drop);
	assert(!CPHS("\x11", "\x01", 0, NULL, 0).kinds && !CPHS("\x12", "\x00", 0, NULL, 0).kinds);

	/* Class 0. */
	static const uint8_t flash[] = {0x10, 0x18, 0x30, 0x50, 0x70, 0xf0, 0xf4};
	static const uint8_t other[] = {0, 1, 3, 8, 0x11, 0x13, 0x40, 0x80, 0x90, 0xb0, 0xc0, 0xf1, 0xf2};
	for (unsigned i = 0; i < sizeof(flash); i++)
		assert(PLAIN(0, flash[i]).flash);
	for (unsigned i = 0; i < sizeof(other); i++)
		assert(!PLAIN(0, other[i]).flash);

	for (unsigned pid = 0; pid < 256; pid++)
		assert(PLAIN(pid, 0).replace == ((pid >= 0x41 && pid <= 0x47) || pid == 0x5f));

	/* Not an SMS-DELIVER, and any octets of any length. */
	assert(!sort(2, NUMBER, 0, 0xc8, 1, "A", 1).kinds);
	srand(1);
	for (unsigned i = 0; i < 200000; i++) {
		size_t n = (size_t)rand() % 40;
		uint8_t *p = malloc(n ? n : 1);
		assert(p);
		for (size_t k = 0; k < n; k++)
			p[k] = (uint8_t)rand();
		if (n > 1 && i % 2) {
			p[0] = 0x40;
			p[1] = 4;
		}
		sms_sort(p, n, &s);
		assert(!(s.kinds >> TELEPHONY_SMS_WAITING_KINDS));
		free(p);
	}
	return 0;
}
