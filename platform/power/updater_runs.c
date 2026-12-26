/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include <platform/updater_runs.h>

static void add(uint32_t (*runs)[2], unsigned *n, uint32_t start, uint32_t end) {
	unsigned at = *n;

	for (; at && runs[at - 1][0] > start; at--)
		memcpy(runs[at], runs[at - 1], sizeof(runs[0]));
	runs[at][0] = start;
	runs[at][1] = end;
	++*n;
}

unsigned updater_sgold_runs(const struct fw89_sgold_map *map, uint32_t runs[UPDATER_SGOLD_RUNS][2]) {
	unsigned n = 0, out = 0;

	add(runs, &n, UPDATER_SGOLD_START, UPDATER_SGOLD_GAP);
	add(runs, &n, UPDATER_SGOLD_BODY, UPDATER_SGOLD_BODY_END);
	for (unsigned i = 0; i < map->apps_runs; i++)
		add(runs, &n, map->apps[i].start, map->apps[i].end);
	for (unsigned i = 1; i < n; i++)
		if (runs[i][0] == runs[out][1])
			runs[out][1] = runs[i][1];
		else
			memmove(runs[++out], runs[i], sizeof(runs[0]));
	return out + 1;
}

bool updater_in_runs(const uint32_t (*runs)[2], unsigned n, uint32_t addr, uint32_t size) {
	for (unsigned i = 0; i < n; i++)
		if (addr >= runs[i][0] && addr < runs[i][1])
			return size && size <= runs[i][1] - addr;
	return false;
}

void updater_sgold_phone(const struct fw89_sgold_map *map, struct updater_phone *out) {
	uint32_t runs[UPDATER_SGOLD_RUNS][2];
	unsigned n = updater_sgold_runs(map, runs);

	_Static_assert(UPDATER_SGOLD_RUNS <= sizeof(out->kept) / sizeof(out->kept[0]), "every gap is kept");
	memset(out, 0, sizeof(*out));
	snprintf(out->image, sizeof(out->image), "%s", UPDATER_SGOLD_IMAGE);
	snprintf(out->layout, sizeof(out->layout), "%s", map->name);
	out->fw_start = UPDATER_SGOLD_START;
	out->fw_size = UPDATER_SGOLD_BODY_END - UPDATER_SGOLD_START;
	out->gap_start = UPDATER_SGOLD_GAP;
	out->gap_end = UPDATER_SGOLD_BODY;
	out->end = runs[n - 1][1];
	for (unsigned i = 1; i < n; i++) {
		out->kept[out->nkept][0] = runs[i - 1][1];
		out->kept[out->nkept++][1] = runs[i][0] - runs[i - 1][1];
	}
}

/* Where the byte OFF of the volume is, and how many follow it in the same part; 0 outside. */
static uint32_t place(const uint32_t (*parts)[2], unsigned nparts, uint32_t off, uint32_t *left) {
	for (unsigned i = 0; i < nparts; i++) {
		uint32_t size = parts[i][1] - parts[i][0];
		if (off < size) {
			*left = size - off;
			return parts[i][0] + off;
		}
		off -= size;
	}
	return 0;
}

bool updater_place_runs(struct updater_run *run, uint32_t *n, uint32_t max,
        const uint32_t (*parts)[2], unsigned nparts) {
	for (uint32_t i = 0; i < *n; i++) {
		uint32_t left, off = run[i].at, at = place(parts, nparts, off, &left);

		if (!at)
			return false;
		run[i].at = at;
		if (run[i].len <= left)
			continue;
		if (*n >= max)
			return false;
		memmove(&run[i + 2], &run[i + 1], (*n - i - 1) * sizeof(*run));
		run[i + 1] = (struct updater_run){off + left, run[i].len - left};
		run[i].len = left;
		++*n;
	}
	return true;
}
