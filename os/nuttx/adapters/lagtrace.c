/* SPDX-License-Identifier: MIT */
/*
 * The key-to-screen latency trace (platform/lagtrace.h). Marks come from the UI, mediad and audiod
 * threads and from the display's DMA interrupt; each is a single store, and the UI thread alone
 * starts and prints a trace.
 */
#include <stdint.h>
#include <stdio.h>

#include <hal/stm.h>
#include <platform/lagtrace.h>

static const char *const names[LAG_STEPS] = {"key", "call", "mediad", "now_sent", "reply", "now_in",
        "song", "cover", "update", "draw", "flushed", "open", "preload", "playing", "ring"};

static volatile uint32_t key_us, start_us;
static volatile uint32_t at[LAG_STEPS];
static volatile bool set[LAG_STEPS];
static volatile bool armed;
static volatile enum lag_kind kind;
static volatile unsigned rebuilds, frames;

void lag_key(void) {
	key_us = hal_stm_us();
}

void lag_start(enum lag_kind k) {
	armed = false;
	for (unsigned i = 0; i < LAG_STEPS; i++)
		set[i] = false;
	rebuilds = frames = 0;
	kind = k;
	start_us = k == LAG_AUTO ? hal_stm_us() : key_us;
	armed = true;
	if (k == LAG_AUTO) {
		lag_mark(LAG_MEDIAD);
		return;
	}
	at[LAG_KEY] = key_us;
	set[LAG_KEY] = true;
	lag_mark(LAG_CALL);
}

void lag_mark(enum lag_step step) {
	if (!armed || set[step])
		return;
	at[step] = hal_stm_us();
	set[step] = true;
}

bool lag_marked(enum lag_step step) {
	return armed && set[step];
}

bool lag_update_due(void) {
	return armed && set[kind == LAG_FILE ? LAG_REPLY : LAG_NOW_IN];
}

void lag_count_rebuild(void) {
	if (armed)
		rebuilds++;
}

void lag_count_frame(void) {
	if (armed && set[LAG_UPDATE])
		frames++;
}

void lag_report(void) {
	if (!armed)
		return;
	bool done = set[LAG_FLUSHED] && set[LAG_PLAYING] &&
	            (kind == LAG_AUTO || kind == LAG_FILE || (set[LAG_OPEN] && set[LAG_RING]));
	if (!done && hal_stm_us() - start_us < LAG_WAIT_MS * 1000u)
		return;
	armed = false;
	char line[320];
	static const char *const kinds[] = {"next", "prev", "auto", "file"};
	int n = snprintf(line, sizeof(line), "lag: %s", kinds[kind]);
	for (unsigned i = 0; i < LAG_STEPS && n < (int)sizeof(line); i++) {
		if (!set[i]) {
			n += snprintf(line + n, sizeof(line) - n, " %s -", names[i]);
			continue;
		}
		uint32_t us = at[i] - start_us;
		n += snprintf(line + n, sizeof(line) - n, " %s %u.%u", names[i], (unsigned)(us / 1000),
		        (unsigned)(us % 1000 / 100));
	}
	if (n < (int)sizeof(line))
		snprintf(line + n, sizeof(line) - n, " ms rebuilds %u frames %u", rebuilds, frames);
	printf("%s\n", line);
	fflush(stdout);
}
