/* SPDX-License-Identifier: MIT */
#include "avrcp.h"
#include <stdio.h>
#include <string.h>

static int (*volume_send)(unsigned);
static int (*media_send)(enum bt_media_key);

void bt_volume_handler(int (*send)(unsigned)) {
	volume_send = send;
}

void bt_media_handler(int (*send)(enum bt_media_key)) {
	media_send = send;
}

int avrcp_set_level(unsigned level) {
	return volume_send ? volume_send(level) : -1;
}

bool avrcp_has_levels(void) {
	return volume_send;
}

int avrcp_metadata(uint8_t *out, unsigned label, unsigned type, unsigned pdu, const uint8_t *params, size_t n) {
	memcpy(out, (uint8_t[]){label, 0x11, 0x0e, type, 0x48, 0, 0, 0x19, 0x58, pdu, 0, n >> 8, n}, AVRCP_HEADER);
	memmove(out + AVRCP_HEADER, params, n);
	return AVRCP_HEADER + n;
}

/* AVCTP single command. Echo the transaction label and operation, including the release bit.
 * Never send a release to the player. */
int avrcp_target(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY],
        int (*metadata)(const uint8_t *p, size_t n, uint8_t *out), bool (*takes)(unsigned key)) {
	if (n < 3 || (p[0] & 15))
		return 0;
	memcpy(out, p, n < 11 ? n : 11);
	out[0] |= 2;
	if (p[1] != 0x11 || p[2] != 0x0e) {
		out[0] |= 1;
		return 3;
	}
	if (n < 6)
		return 0;
	if (n >= AVRCP_HEADER && !memcmp(p + 4, (uint8_t[]){0x48, 0, 0, 0x19, 0x58}, 5)) {
		int len = metadata(p, n, out);
		if (len)
			return len;
	}
	out[3] = UNKNOWN;
	if (n == 11 && p[3] == INQUIRE && p[4] == 0xff && (p[5] == 0x30 || p[5] == 0x31)) {
		out[3] = STABLE; /* one panel subunit */
		memset(out + 6, 0xff, 5);
		out[6] = 7;
		out[7] = 0x48;
	} else if (n == 8 && !p[3] && p[4] == 0x48 && p[5] == 0x7c && !p[7] && takes(p[6] & 127)) {
		unsigned key = p[6] & 127;
		if (!(p[6] & 128))
			printf("bluetooth: headset key %02x\n", key);
		out[3] = (p[6] & 128) || (media_send && !media_send(key)) ? ACCEPTED : REJECTED;
	}
	return n < 11 ? n : 11;
}
