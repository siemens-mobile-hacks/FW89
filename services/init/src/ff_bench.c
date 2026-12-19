/* SPDX-License-Identifier: MIT */
/* "ffbench FILE [RUNS]": FFmpeg built in against FFmpeg as a library package (D111), decoding a
 * whole video without sound, every frame, no clock, by the CPU's busy time. Results on the
 * console and appended to /card/fw89var/logs/ffbench.txt. Packages "ffmpeg" (code in apps
 * flash) and "ffmpeg-hot" (its hot code in SDRAM) are measured when installed. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/device.h>
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/paths.h>
#include <video/video.h>

#include "debug_cmd.h"

#define VARIANTS 3
#define MAX_RUNS 9

static const char *const packages[VARIANTS] = {NULL, "ffmpeg", "ffmpeg-hot"};
static const char *const labels[VARIANTS] = {"built-in", "apps-flash", "apps-hot"};

static void count_frame(void *ctx, const uint16_t *px, int w, int h, uint32_t ms) {
	(void)px, (void)w, (void)h, (void)ms;
	(*(unsigned *)ctx)++;
}

/* The CPU's busy time (not waiting) over the decode, and its wall time: the engine may pace
 * frames, so busy time is what compares the variants. */
static int decode(const char *path, uint32_t *ms, uint32_t *wall, unsigned *frames) {
	struct video_config cfg = {.screen_w = 240, .screen_h = 320, .every_frame = true,
	        .on_frame = count_frame, .on_frame_ctx = frames};
	struct video *v;
	int w, h;
	*frames = 0;
	sscanf(platform_board_image(), "%*[^-]-%dx%d", &cfg.screen_w, &cfg.screen_h);
	int err = video_open(path, &cfg, &v);
	if (err)
		return err;
	video_set_view(v, cfg.screen_w, cfg.screen_h, 0, &w, &h);
	struct cpu_snapshot a, b;
	cpu_stats_snapshot(&a);
	video_play(v);
	enum video_state s;
	while ((s = video_state(v)) == VIDEO_PLAYING)
		usleep(20000);
	cpu_stats_snapshot(&b);
	video_close(v);
	uint64_t idle = 0, elapsed = b.now_us - a.now_us;
	for (unsigned i = 0; i < CPU_LEVELS; i++)
		idle += b.wait_us[i] - a.wait_us[i];
	if (a.since_us != b.since_us || idle > elapsed)
		return -ERANGE;
	*ms = (uint32_t)((elapsed - idle) / 1000);
	*wall = (uint32_t)(elapsed / 1000);
	return s == VIDEO_ENDED ? 0 : -EIO;
}

static int by_value(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

int ff_bench_cmd(int argc, char *argv[]) {
	int runs = argc > 2 ? atoi(argv[2]) : 5;
	if (argc < 2 || argc > 3 || runs < 1 || runs > MAX_RUNS) {
		printf("ffbench: usage ffbench FILE [RUNS 1-%d, 5]\n", MAX_RUNS);
		return -1;
	}
	bool have[VARIANTS] = {true};
	for (int i = 1; i < VARIANTS; i++) {
		int err = video_ffmpeg_use(packages[i]);
		have[i] = !err;
		if (err)
			printf("ffbench: package %s not used (%d)\n", packages[i], err);
	}
	uint32_t ms[VARIANTS][MAX_RUNS], wall[VARIANTS] = {0};
	unsigned frames[VARIANTS] = {0};
	int rc = 0;
	/* Alternating order, so that a drift (heat, the card) falls on every variant alike. */
	for (int r = 0; !rc && r < runs; r++)
		for (int k = 0; !rc && k < VARIANTS; k++) {
			int i = r & 1 ? VARIANTS - 1 - k : k;
			if (!have[i])
				continue;
			unsigned n;
			rc = video_ffmpeg_use(packages[i]);
			if (!rc)
				rc = decode(argv[1], &ms[i][r], &wall[i], &n);
			if (!rc && r && n != frames[i])
				rc = -EILSEQ;
			frames[i] = n;
			printf("ffbench: %s run %d: busy %u ms of %u, %u frames (%d)\n", labels[i], r + 1,
			        rc ? 0 : (unsigned)ms[i][r], rc ? 0 : (unsigned)wall[i], n, rc);
		}
	video_ffmpeg_use(NULL);
	mkdir(FW89_CARD_VAR, 0755);
	mkdir(FW89_CARD_LOGS, 0755);
	FILE *out = fopen(FW89_CARD_LOGS "/ffbench.txt", "a");
	struct fw89_device dev;
	fw89_device_info(&dev);
	char head[160];
	snprintf(head, sizeof(head), "ffbench board=%s commit=%s file=%s runs=%d rc=%d\n",
	        platform_board_name(), dev.commit, argv[1], runs, rc);
	fputs(head, stdout);
	if (out)
		fputs(head, out);
	uint32_t base = 0;
	for (int i = 0; !rc && i < VARIANTS; i++) {
		if (!have[i])
			continue;
		qsort(ms[i], runs, sizeof(ms[i][0]), by_value);
		uint32_t med = ms[i][runs / 2];
		if (!i)
			base = med;
		int permille = base ? (int)(((int64_t)med - base) * 1000 / base) : 0;
		char line[160];
		snprintf(line, sizeof(line),
		        "%s busy_median_ms=%u min_ms=%u max_ms=%u frames=%u vs_builtin=%c%d.%d%% %s\n",
		        labels[i], (unsigned)med, (unsigned)ms[i][0], (unsigned)ms[i][runs - 1],
		        frames[i], permille < 0 ? '-' : '+', abs(permille) / 10, abs(permille) % 10,
		        !i ? "" : permille <= 30 ? "within-3%" : "over-3%");
		fputs(line, stdout);
		if (out)
			fputs(line, out);
		if (i && frames[i] != frames[0])
			rc = -EILSEQ;
	}
	if (!out || fclose(out))
		printf("ffbench: %s not written\n", FW89_CARD_LOGS "/ffbench.txt");
	printf("ffbench: done rc=%d\n", rc);
	return rc;
}
