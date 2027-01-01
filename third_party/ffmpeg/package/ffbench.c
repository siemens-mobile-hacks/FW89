/* SPDX-License-Identifier: MIT */
/*
 * FFmpeg benchmark (D111): a UI app that decodes each clip in /card/Videos/ffbench (or
 * /data/Videos/ffbench) with every installed FFmpeg package, every frame without sound, RUNS
 * times in alternating order, and compares the CPU's busy time (medians) with the first one's.
 * For phones without a console (the S66); the console's "fw89 ffbench" also measures the
 * built-in FFmpeg. Results are appended to /card/fw89var/logs/ffbench.txt (/data/fw89var/logs
 * without a card), summed up on screen and printed ("ffbench: ...", the serial console).
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>

#include <fw89/device.h>
#include <fw89/fw89.h>
#include <fw89/package.h>
#include <fw89/system/video.h>

#define RUNS     5
#define CLIPS    4
#define VARIANTS 2

static const char *const packages[VARIANTS] = {"ffmpeg", "ffmpeg-hot"};
static const char *const labels[VARIANTS] = {"flash", "hot"};
static const char *const roots[] = {"/card", "/data"};

static struct {
	pthread_t thread;
	bool started;
	atomic_bool stop, done;
	pthread_mutex_t lock;
	char status[96];
	char summary[CLIPS][64];
	unsigned nsummary;
	int rc;
} job = {.lock = PTHREAD_MUTEX_INITIALIZER};

static fw89_element status_el, summary_el[CLIPS];
static int tick;
static fw89_app *self;
static fw89_screen *screen;

static void say(const char *fmt, const char *a, int b, int c) {
	pthread_mutex_lock(&job.lock);
	snprintf(job.status, sizeof(job.status), fmt, a, b, c);
	pthread_mutex_unlock(&job.lock);
}

static int by_value(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static bool clip_name(const char *n) {
	size_t len = strlen(n);
	return len > 4 && n[0] != '.' && fw89_video_name(n);
}

/* The clips of the first folder that has any, sorted; the root it was found under. */
static unsigned find_clips(char clips[CLIPS][96], const char **root) {
	for (unsigned r = 0; r < sizeof(roots) / sizeof(roots[0]); r++) {
		char dir[48];
		snprintf(dir, sizeof(dir), "%s/Videos/ffbench", roots[r]);
		DIR *d = opendir(dir);
		if (!d)
			continue;
		unsigned n = 0;
		struct dirent *e;
		while ((e = readdir(d)) && n < CLIPS)
			if (clip_name(e->d_name) && strlen(dir) + 1 + strlen(e->d_name) < 96) {
				strcpy(clips[n], dir);
				strcat(clips[n], "/");
				strcat(clips[n++], e->d_name);
			}
		closedir(d);
		if (n) {
			qsort(clips, n, 96, (int (*)(const void *, const void *))strcmp);
			*root = roots[r];
			return n;
		}
	}
	return 0;
}

static FILE *open_log(const char *root, char *path, size_t len) {
	for (unsigned r = 0; r < sizeof(roots) / sizeof(roots[0]); r++) {
		const char *at = r ? roots[r] : root;
		char dir[48];
		snprintf(dir, sizeof(dir), "%s/fw89var", at);
		mkdir(dir, 0755);
		snprintf(dir, sizeof(dir), "%s/fw89var/logs", at);
		mkdir(dir, 0755);
		snprintf(path, len, "%s/ffbench.txt", dir);
		FILE *f = fopen(path, "a");
		if (f)
			return f;
	}
	return NULL;
}

static int bench_clip(const char *clip, FILE *log, unsigned index) {
	uint32_t busy[VARIANTS][RUNS], frames[VARIANTS] = {0};
	const char *name = strrchr(clip, '/') + 1;
	for (int r = 0; r < RUNS; r++)
		for (int k = 0; k < VARIANTS; k++) {
			int i = r & 1 ? VARIANTS - 1 - k : k;
			if (atomic_load(&job.stop))
				return -ECANCELED;
			say("%s: %d of %d", name, r * VARIANTS + k + 1, RUNS * VARIANTS);
			uint32_t n, wall;
			int rc = fw89_video_use_ffmpeg(packages[i]);
			if (!rc)
				rc = fw89_video_decode_all(clip, &n, &busy[i][r], &wall);
			if (!rc && r && n != frames[i])
				rc = -EILSEQ;
			if (rc) {
				fprintf(log, "%s %s run %d: error %d\n", name, labels[i], r + 1, rc);
				return rc;
			}
			frames[i] = n;
			fprintf(log, "%s %s run %d: busy %lu ms of %lu, %lu frames\n", name, labels[i], r + 1,
			        (unsigned long)busy[i][r], (unsigned long)wall, (unsigned long)n);
		}
	uint32_t med[VARIANTS];
	for (int i = 0; i < VARIANTS; i++) {
		qsort(busy[i], RUNS, sizeof(busy[i][0]), by_value);
		med[i] = busy[i][RUNS / 2];
	}
	int permille = med[0] ? (int)(((int64_t)med[1] - med[0]) * 1000 / med[0]) : 0;
	char sign = permille < 0 ? '-' : '+';
	fprintf(log, "%s flash busy_median_ms=%lu hot busy_median_ms=%lu frames=%lu hot_vs_flash=%c%d.%d%%\n",
	        name, (unsigned long)med[0], (unsigned long)med[1], (unsigned long)frames[0], sign,
	        abs(permille) / 10, abs(permille) % 10);
	pthread_mutex_lock(&job.lock);
	snprintf(job.summary[index], sizeof(job.summary[index]), "%s: %lu / %lu ms, hot %c%d.%d%%",
	        name, (unsigned long)med[0], (unsigned long)med[1], sign, abs(permille) / 10,
	        abs(permille) % 10);
	job.nsummary = index + 1;
	pthread_mutex_unlock(&job.lock);
	printf("ffbench: %s\n", job.summary[index]);
	if (frames[0] != frames[1])
		return -EILSEQ;
	return fflush(log) ? -EIO : 0;
}

static void *run(void *arg) {
	(void)arg;
	static char clips[CLIPS][96];
	const char *root = NULL;
	unsigned n = find_clips(clips, &root);
	int rc = 0;
	FILE *log = NULL;
	char path[64] = "";
	if (!n) {
		say("No clips in %s", "/card/Videos/ffbench", 0, 0);
		rc = -ENOENT;
	} else if (!(log = open_log(root, path, sizeof(path)))) {
		say("Can't write %s", "fw89var/logs/ffbench.txt", 0, 0);
		rc = -EIO;
	} else {
		fprintf(log, "ffbench-app model=%s commit=%s runs=%d clips=%u\n", fw89_device_model(),
		        fw89_build_commit(), RUNS, n);
		for (unsigned i = 0; !rc && i < n; i++)
			rc = bench_clip(clips[i], log, i);
		fw89_video_use_ffmpeg(NULL);
		fprintf(log, "ffbench-app done rc=%d\n", rc);
		if (fclose(log))
			rc = -EIO;
		if (rc)
			say("See %s: failed (%d)", path, rc, 0);
		else
			say("Done: %s", path, 0, 0);
	}
	printf("ffbench: done rc=%d %s\n", rc, path);
	job.rc = rc;
	atomic_store(&job.done, true);
	return NULL;
}

/* Back stops the benchmark after the decode in progress; the app closes once it has. */
static void refresh(void *ctx) {
	(void)ctx;
	fw89_screen *s = screen;
	if (atomic_load(&job.stop) && atomic_load(&job.done)) {
		fw89_app_close(self);
		return;
	}
	pthread_mutex_lock(&job.lock);
	fw89_element_set_text(s, status_el, job.status);
	for (unsigned i = 0; i < job.nsummary; i++)
		fw89_element_set_text(s, summary_el[i], job.summary[i]);
	pthread_mutex_unlock(&job.lock);
}

static void main_build(fw89_screen *s) {
	fw89_screen_set_title(s, "FFmpeg bench");
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_S);
	fw89_panel_add_text(s, root, FW89_ELEMENT_FILL, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY,
	        "busy ms, flash / hot");
	status_el = fw89_panel_add_text(s, root, FW89_ELEMENT_FILL, FW89_TEXT_BODY, FW89_COLOR_TEXT, "");
	for (unsigned i = 0; i < CLIPS; i++)
		summary_el[i] = fw89_panel_add_text(s, root, FW89_ELEMENT_FILL, FW89_TEXT_BODY, FW89_COLOR_TEXT, "");
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_app_translate(self, "ui.back"));
	screen = s;
	refresh(NULL);
}

static bool main_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_RIGHT || atomic_load(&job.done))
		return false;
	atomic_store(&job.stop, true);
	say("Stopping after this decode%s", "", 0, 0);
	return true;
}

static const struct fw89_screen_definition main_def = {.id = "main", .build = main_build, .key = main_key};

static int ffbench_create(fw89_app *app) {
	self = app;
	fw89_screen *s = fw89_screen_push(app, &main_def, NULL);
	if (!s)
		return -1;
	fw89_app_set_keep_screen_on(app, true);
	atomic_store(&job.stop, false);
	atomic_store(&job.done, false);
	job.nsummary = 0;
	memset(job.summary, 0, sizeof(job.summary));
	say("Starting%s", "", 0, 0);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	job.started = !pthread_create(&job.thread, &attr, run, NULL);
	pthread_attr_destroy(&attr);
	if (!job.started)
		say("Can't start the benchmark%s", "", 0, 0);
	tick = fw89_timer_start_repeating(app, 500, refresh, NULL);
	return 0;
}

static void ffbench_destroy(fw89_app *app) {
	fw89_app_set_keep_screen_on(app, false);
	if (tick > 0)
		fw89_timer_stop(tick);
	tick = 0;
	atomic_store(&job.stop, true);
	if (job.started)
		pthread_join(job.thread, NULL);
	job.started = false;
}

const struct fw89_app_definition ffbench_app = {.id = "ffbench",
        .name = "FFmpeg bench",
        .icon = FW89_ICON_PLAY,
        .create = ffbench_create,
        .destroy = ffbench_destroy};

FW89_APP("ffbench", "1.0", ffbench_app);
