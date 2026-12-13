/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>

#include "audiod/audiod.h"

int audiod_client_call(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *status, int timeout_ms) {
	struct bus_msg reply;
	int n = bus_call(b, BUS_EP_AUDIOD, type, m, m ? len : 0, &reply, timeout_ms);

	if (n < 0)
		return n;
	if (status && reply.h.status == 0 && (size_t)n >= sizeof(*status))
		memcpy(status, reply.data, sizeof(*status));
	return reply.h.status;
}

int audiod_client_open(struct bus *b, const char *path, unsigned int slot, uint32_t start_ms,
        int play, int timeout_ms) {
	if (slot > 1)
		return -EINVAL;
	struct audiod_open open = {.slot = (uint8_t)slot, .play = play != 0};
	if (!slot)
		open.start_ms = start_ms;
	return audiod_client_open_slot(b, path, &open, NULL, timeout_ms);
}

int audiod_client_open_slot(struct bus *b, const char *path, const struct audiod_open *open,
        struct audiod_status *status, int timeout_ms) {
	size_t len = strlen(path), off = 0;
	unsigned int slot = open->slot;
	struct audiod_msg m;
	int err;

	if (len == 0 || len >= AUDIOD_PATH_MAX || slot > 1)
		return -EINVAL;
	while (off < len) {
		size_t k = len - off < AUDIOD_PART_MAX ? len - off : AUDIOD_PART_MAX;

		memset(&m, 0, sizeof(m));
		m.u.part.slot = (uint8_t)slot;
		m.u.part.len = (uint8_t)k;
		m.u.part.offset = (uint16_t)off;
		memcpy(m.u.part.data, path + off, k);
		err = audiod_client_call(b, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL, timeout_ms);
		if (err)
			return err;
		off += k;
	}
	memset(&m, 0, sizeof(m));
	m.u.open = *open;
	return audiod_client_call(b, AUDIOD_REQ_OPEN, &m, sizeof(m.u.open), status, timeout_ms);
}
