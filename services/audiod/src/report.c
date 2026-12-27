/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include <platform/cpu.h>

#include "report.h"

void report_ms(char *s, size_t size, uint32_t ms) {
	if (ms == UINT32_MAX)
		snprintf(s, size, "-");
	else
		snprintf(s, size, "%lu", (unsigned long)ms);
}

void report_local(const struct player_levels *lv, const struct local_report *r) {
	static const char *const outputs[] = {[AUDIOD_OUT_SPEAKER] = "speaker", [AUDIOD_OUT_HEADSET] = "headset"};
	char ring[12], low[12];

	report_ms(ring, sizeof(ring), lv->ring_ms);
	report_ms(low, sizeof(low), r->low_ms);
	printf("audiod: local ms=%lu played=%lu %s gaps=%lu gap_ms=%lu short=%lu low=%s ring=%s read=%lu "
	       "cpu=%u%% out=%s vol=%u peak=%u\n",
	        (unsigned long)lv->ms, (unsigned long)r->played_ms, r->path, (unsigned long)r->gaps,
	        (unsigned long)(r->gap_ms + lv->short_ms), (unsigned long)lv->shorts, low, ring,
	        (unsigned long)lv->read_ms, r->cpu, outputs[lv->output], lv->volume, lv->peak);
}

void report_threads(void) {
	char threads[160];

	cpu_threads(threads, sizeof(threads));
	if (*threads)
		printf("audiod: threads %s\n", threads);
}
