/* SPDX-License-Identifier: MIT */
/*
 * `fw89 media ...`: mediad's bus API from the console (debug builds), for the emulator tests
 * (test/emu/player_test.py). mediad itself prints only scans that fail.
 *
 *   fw89 media status     library: songs, files scanned, scanning, index generation
 *   fw89 media now        the queue: track, position in it, length, state, shuffle, repeat
 *   fw89 media rescan     scans /card, /data/music and /data/Sounds again
 *   fw89 media all N      plays All songs from song N (0 is the first)
 *   fw89 media next|prev|resume|stop   (stop: where it is, resume goes on from there)
 *
 * Each prints its result and then "media: <sub> <error>".
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bus/bus.h"
#include "debug_cmd.h"
#include "mediad/index.h"
#include "mediad/mediad.h"
#include "mediad/msg.h"

#define TIMEOUT_MS 5000

static int call(uint16_t type, struct mediad_msg *m) {
	static struct bus *b;
	struct bus_msg r;

	if (!b)
		b = bus_open(BUS_EP_TEST3, 0);
	if (!b)
		return -ENOMEM;
	m->type = type;
	int n = bus_call(b, BUS_EP_MEDIAD, type, m, sizeof(*m), &r, TIMEOUT_MS);
	if (n < 0)
		return n;
	memset(m, 0, sizeof(*m));
	memcpy(m, r.data, (size_t)n < sizeof(*m) ? (size_t)n : sizeof(*m));
	return r.h.status;
}

static const char *state_name(unsigned int s) {
	return s == MEDIAD_PLAYING ? "playing" : s == MEDIAD_PAUSED ? "paused" : "stopped";
}

int media_cmd(int argc, char *argv[]) {
	struct mediad_msg m;
	const char *sub = argc > 1 ? argv[1] : "status";
	int err;

	memset(&m, 0, sizeof(m));
	if (!strcmp(sub, "status")) {
		err = call(MEDIAD_REQ_STATUS, &m);
		if (!err)
			printf("media: status songs=%lu scanned=%lu scanning=%u generation=%lu\n",
			        (unsigned long)m.u.status.tracks, (unsigned long)m.u.status.scanned,
			        m.u.status.scanning, (unsigned long)m.u.status.generation);
	} else if (!strcmp(sub, "now")) {
		err = call(MEDIAD_REQ_NOW, &m);
		if (!err)
			printf("media: now track=%ld pos=%ld len=%lu state=%s position=%lu shuffle=%u "
			       "repeat=%u\n",
			        m.u.now.track == MDX_NONE ? -1L : (long)m.u.now.track,
			        m.u.now.pos == MDX_NONE ? -1L : (long)m.u.now.pos, (unsigned long)m.u.now.len,
			        state_name(m.u.now.state), (unsigned long)m.u.now.position_ms, m.u.now.shuffle,
			        m.u.now.repeat);
	} else if (!strcmp(sub, "rescan")) {
		err = call(MEDIAD_REQ_RESCAN, &m);
	} else if (!strcmp(sub, "all") && argc > 2) {
		m.u.query.view = MDX_V_SONGS;
		m.u.query.parent = MDX_NONE;
		m.u.query.offset = (uint32_t)strtoul(argv[2], NULL, 0);
		err = call(MEDIAD_REQ_QUEUE_SET, &m);
	} else if (!strcmp(sub, "next")) {
		err = call(MEDIAD_REQ_NEXT, &m);
	} else if (!strcmp(sub, "prev")) {
		err = call(MEDIAD_REQ_PREV, &m);
	} else if (!strcmp(sub, "resume")) {
		err = call(MEDIAD_REQ_PLAY, &m);
	} else if (!strcmp(sub, "stop")) {
		err = call(MEDIAD_REQ_STOP, &m);
	} else {
		printf("usage: fw89 media status|now|rescan|all N|next|prev|resume|stop\n");
		return 1;
	}
	printf("media: %s %d\n", sub, err);
	return err ? 1 : 0;
}
