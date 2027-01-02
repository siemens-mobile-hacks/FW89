/* SPDX-License-Identifier: MIT */
/*
 * Voice recorder (doc/ui/README.md, "Voice recorder"; what it does follows 7cmOS's). A thread
 * reads the microphone and writes the file (wav.h); the UI thread starts and joins it. A paused
 * recording has no thread and no capture, so the phone may sleep. No thread outlives the app:
 * its code goes with the package.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/fw89.h>

#include "wav.h"

#define FOLDER       "/Recordings"
#define PATH_MAX_LEN 512
#ifdef FW89_SGOLD_FULL
/* The DSP and audiod keep filling the ring. Let the UI run while the
 * writer catches up after a slow flash sync. */
#define PRIORITY     95
#define BUFFER_MS    6000
#else
#define PRIORITY     110
#define BUFFER_MS    3000
#endif
#define TICK_MS      500
#define SYNC_FIRST_S 1 /* then every SYNC_S: the most a power cut or a pulled card loses */
#define SYNC_S       3
/* Left free on the drive: the phone's settings and messages need room too. */
#define KEEP_PHONE   (512 * 1024)
#define KEEP_CARD    (64 * 1024)
#define LEAST_S      4 /* not worth starting for less */
#define FILE_MAX     (2000u * 1024 * 1024)

enum state { IDLE, RECORDING, PAUSED };

enum {
	KEY_FORMAT = 1
};
static const struct fw89_setting keys[] = {
        {KEY_FORMAT, FW89_SETTING_INT, "format", WAV_PCM, WAV_IMA, WAV_PCM, 0, NULL},
};
static const struct fw89_settings_definition settings = {"recorder", 1, keys, 1};

struct entry {
	char *name;
	bool card, known;
	uint32_t ms;
	time_t when;
};

static struct {
	fw89_app *app;
	fw89_settings *st;
	fw89_screen *list, *live;
	struct entry *e;
	unsigned n, cap;
	bool mounted;
	char target[PATH_MAX_LEN]; /* of the options, the delete question and the rename editor */
	bool target_card;

	enum state state;
	bool on_card;
	char path[PATH_MAX_LEN];
	char leftover[PATH_MAX_LEN]; /* its card went before anything was safe: deleted once it is back */
	struct wav wav;
	fw89_microphone *mic;
	pthread_t thread;
	atomic_bool stop, done;
	atomic_uint ms;
	uint32_t started;
	int result, ended; /* the thread's error; wav_end()'s, where the thread called it */
	int tick, completion;
	fw89_element time_el, room_el;
} g;

static bool card_in(void) {
	struct fw89_status st;
	fw89_status_get(&st);
	return st.card == FW89_CARD_MOUNTED;
}

static const char *folder(bool card) {
	return card ? FW89_FOLDER_CARD FOLDER : FW89_FOLDER_PHONE FOLDER;
}

static void stamp(char *buf, size_t len, uint64_t ms) {
	unsigned s = (unsigned)(ms / 1000);
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(buf, len, "%u:%02u", s / 60, s % 60);
}

/* The format of the next recording. */
static enum wav_format chosen_format(void) {
	int32_t value = WAV_PCM;
	if (g.st)
		fw89_settings_get_int(g.st, KEY_FORMAT, &value);
	return value == WAV_IMA ? WAV_IMA : WAV_PCM;
}

static void room_text(char *buf, size_t len, enum wav_format format, uint64_t bytes) {
	char t[24];
	const char *f = fw89_tr("recorder.room"), *at = strstr(f, "{time}");
	stamp(t, sizeof(t), wav_bytes_ms(format, bytes));
	if (at)
		snprintf(buf, len, "%.*s%s%s", (int)(at - f), f, t, at + 6);
	else
		snprintf(buf, len, "%s", t);
}

/* Bytes of sound a new file on the drive may take. */
static uint64_t room(bool card) {
	uint64_t avail, total, keep = card ? KEEP_CARD : KEEP_PHONE;
	if (!fw89_fs_space(card ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE, &avail, &total, NULL) || avail < keep)
		return 0;
	return avail - keep < FILE_MAX ? avail - keep : FILE_MAX;
}

/* --- The list's files ----------------------------------------------------------------------- */

static void clear(void) {
	for (unsigned i = 0; i < g.n; i++)
		free(g.e[i].name);
	free(g.e);
	g.e = NULL;
	g.n = g.cap = 0;
}

static void collect(bool card) {
	DIR *d = opendir(folder(card));
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strcasecmp(fw89_path_extension(e->d_name), "wav"))
			continue;
		if (g.n == g.cap) {
			unsigned cap = g.cap ? g.cap * 2 : 16;
			struct entry *v = realloc(g.e, cap * sizeof(*v));
			if (!v)
				break;
			g.e = v;
			g.cap = cap;
		}
		char *name = strdup(e->d_name);
		if (!name)
			break;
		g.e[g.n++] = (struct entry){.name = name, .card = card};
	}
	if (d)
		closedir(d);
}

/* Names begin with the date, so the last name is the newest recording. Without ".wav", or
   "14.41 (2).wav" would come before "14.41.wav". */
static int newest(const void *a, const void *b) {
	const struct entry *x = a, *y = b;
	char xs[256], ys[256];
	snprintf(xs, sizeof(xs), "%.*s", (int)strlen(x->name) - 4, x->name);
	snprintf(ys, sizeof(ys), "%.*s", (int)strlen(y->name) - 4, y->name);
	int c = fw89_name_compare(ys, xs);
	c = c ? c : fw89_name_compare(y->name, x->name);
	return c ? c : (int)x->card - (int)y->card;
}

static bool entry_path(const struct entry *e, char *buf, size_t len) {
	return snprintf(buf, len, "%s/%s", folder(e->card), e->name) < (int)len;
}

/* The row of the recording at path, or 0. */
static unsigned find(const char *path) {
	char p[PATH_MAX_LEN];
	for (unsigned i = 0; i < g.n; i++)
		if (entry_path(&g.e[i], p, sizeof(p)) && !strcmp(p, path))
			return i + 1;
	return 0;
}

static struct entry *focused(void) {
	unsigned i = fw89_list_focused_row(g.list);
	return i && i <= g.n ? &g.e[i - 1] : NULL;
}

/* Reads the folders again and focuses the recording at path; with NULL the focus stays on its
   recording while that is there. */
static void reload(const char *path) {
	char was[PATH_MAX_LEN];
	struct entry *e = focused();
	bool kept = !path && e && entry_path(e, was, sizeof(was));
	clear();
	if (card_in())
		collect(true);
	collect(false);
	if (g.n)
		qsort(g.e, g.n, sizeof(*g.e), newest);
	fw89_screen_rebuild(g.list);
	unsigned row = path ? find(path) : kept ? find(was) : 0;
	if (path || row)
		fw89_list_set_focused_row(g.list, row);
}

/* --- Recording ------------------------------------------------------------------------------ */

static void *record(void *arg) {
	(void)arg;
	int16_t pcm[FW89_MICROPHONE_BLOCK_MAX_SAMPLES];
	uint64_t t = 0;
	int err = 0;
	/* The live microphone can refill the ring while we're draining it. One ring's worth
	 * of reads includes everything that was buffered when the stop was seen. */
	unsigned tail = BUFFER_MS / 20;
	while (!err) {
		bool stop = atomic_load(&g.stop);
		if (stop) {
			if (!tail)
				break;
			tail--;
		}
		long n = fw89_microphone_read(g.mic, stop ? 0 : 200, &t, pcm, FW89_MICROPHONE_BLOCK_MAX_SAMPLES);
		if (n < 0)
			err = (int)n;
		else if (n > 0)
			err = wav_put(&g.wav, pcm, (unsigned)n, t);
		else if (stop)
			break;
		if (!err && g.wav.bytes - g.wav.synced >= (uint64_t)wav_bytes_s(g.wav.format) *
		                                                  (g.wav.synced ? SYNC_S : SYNC_FIRST_S))
			err = wav_sync(&g.wav);
		atomic_store(&g.ms, wav_ms(&g.wav));
	}
	/* At a switch-off audiod waits until the microphone is let go, for the file to be whole; the UI, whose
	 * tick would end the recording, may have stopped by then. */
	if (err == -ESHUTDOWN) {
		g.ended = wav_end(&g.wav, g.on_card);
		fw89_microphone_stop(g.mic);
		g.mic = NULL;
	}
	g.result = err;
	atomic_store(&g.done, true);
	fw89_app_post(g.completion);
	return NULL;
}

static void on_tick(void *ctx);

/* Starts the microphone and the thread on the open file. */
static int run(void) {
	int err = fw89_microphone_start(WAV_RATE, BUFFER_MS, &g.mic);
	if (err)
		return err;
	wav_pause(&g.wav);
	g.started = fw89_uptime_ms() - atomic_load(&g.ms);
	atomic_store(&g.stop, false);
	atomic_store(&g.done, false);
	g.tick = fw89_timer_start_foreground(g.app, TICK_MS, on_tick, NULL);
	g.completion = fw89_app_listen(g.app, on_tick, NULL);
	err = ENOMEM;
	if (g.tick > 0 && g.completion > 0) {
		pthread_attr_t attr;
		struct sched_param sp = {.sched_priority = PRIORITY};
		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, 8 * 1024);
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
		pthread_attr_setschedparam(&attr, &sp);
		err = pthread_create(&g.thread, &attr, record, NULL);
		pthread_attr_destroy(&attr);
	}
	if (err) {
		fw89_timer_stop(g.completion);
		g.completion = 0;
		fw89_timer_stop(g.tick);
		g.tick = 0;
		fw89_microphone_stop(g.mic);
		g.mic = NULL;
		return -err;
	}
	g.state = RECORDING;
	fw89_app_set_switcher_name(g.app, fw89_tr("recorder.recording"));
	return 0;
}

/* Stops the thread and the microphone; the file stays open. Returns the thread's error. */
static int halt(void) {
	if (g.state != RECORDING)
		return 0;
	atomic_store(&g.stop, true);
	pthread_join(g.thread, NULL);
	if (g.mic) {
		fw89_microphone_stop(g.mic);
		g.mic = NULL;
	}
	fw89_timer_stop(g.completion);
	g.completion = 0;
	fw89_timer_stop(g.tick);
	g.tick = 0;
	g.state = PAUSED;
	return g.result;
}

/* Ends the recording and keeps its file. Returns err, or else the first error. */
static int save(int err) {
	int why = halt();
	int r = g.wav.fd < 0 ? g.ended : wav_end(&g.wav, g.on_card);
	if (!g.wav.bytes)
		unlink(g.path);
	else if (g.on_card && !g.wav.synced && (err || why || r))
		strcpy(g.leftover, g.path);
	g.state = IDLE;
	err = err ? err : why ? why : r;
	return err || g.wav.bytes ? err : -ENODATA;
}

/* Back to the list, saying what ended the recording: err, or the text why if not NULL. */
static void finish(const char *why, int err) {
	err = save(err);
	fw89_app_set_switcher_name(g.app, NULL);
	if (g.live)
		fw89_screen_pop(g.live);
	reload(g.path);
	if (why)
		fw89_error_show(why);
	else if (err == -ESHUTDOWN) /* the screen says so */
		return;
	else if (err == -EINTR) /* a dialog would cover the call */
		fw89_toast_show(fw89_tr("recorder.call"), FW89_ICON_MICROPHONE_STAGE);
	else if (err == -ENOSPC)
		fw89_error_show(fw89_tr("recorder.full"));
	else if (err && g.on_card && !card_in())
		fw89_error_show(fw89_tr(g.wav.synced ? "recorder.removed" : "recorder.removed_none"));
	else if (err)
		fw89_error_show(fw89_tr(g.wav.synced ? "recorder.failed" : "recorder.failed_none"));
	else
		fw89_toast_show(fw89_tr("recorder.saved"), FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
}

static void show(void) {
	char text[64];
	/* The writer can be several seconds behind the microphone. */
	unsigned ms = g.state == RECORDING ? fw89_uptime_ms() - g.started : atomic_load(&g.ms);
	stamp(text, sizeof(text), ms);
	fw89_element_set_text(g.live, g.time_el, text);
	uint64_t used = wav_ms_bytes(g.wav.format, ms);
	room_text(text, sizeof(text), g.wav.format, g.wav.limit > used ? g.wav.limit - used : 0);
	fw89_element_set_text(g.live, g.room_el, text);
}

static void on_tick(void *ctx) {
	(void)ctx;
	if (atomic_load(&g.done))
		finish(NULL, 0);
	else if (g.live)
		show();
}

static void start_error(int err) {
	fw89_error_show(fw89_tr(err == -EBUSY                           ? "recorder.busy"
	                   : err == -ENOTSUP || err == -ENOSYS     ? "recorder.no_mic"
	                   : err == -ENOSPC                        ? "recorder.no_space"
	                                                           : "recorder.start_failed"));
}

/* A new file named by the clock in the drive's folder: its descriptor, or a negative errno. */
static int new_file(void) {
	struct fw89_date_time t;
	if (mkdir(folder(g.on_card), 0777) != 0 && errno != EEXIST)
		return -errno;
	fw89_clock_get(&t);
	for (int i = 1; i < 1000; i++) {
		char more[8] = "";
		if (i > 1)
			snprintf(more, sizeof(more), " (%d)", i);
		snprintf(g.path, sizeof(g.path), "%s/%04d-%02d-%02d %02d.%02d%s.wav", folder(g.on_card),
		        t.year, t.month, t.day, t.hour, t.minute, more);
		int fd = open(g.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
		if (fd >= 0 || errno != EEXIST)
			return fd >= 0 ? fd : -errno;
	}
	return -EEXIST;
}

static const struct fw89_screen_definition live_def;

static void start(void) {
	if (g.state != IDLE)
		return;
	g.on_card = card_in();
	const enum wav_format format = chosen_format();
	uint64_t limit = room(g.on_card);
	int fd = limit < (uint64_t)LEAST_S * wav_bytes_s(format) ? -ENOSPC : new_file();
	if (fd < 0) {
		start_error(fd);
		return;
	}
	atomic_store(&g.ms, 0);
	int err = wav_begin(&g.wav, fd, format, limit);
	if (!err)
		err = run();
	if (err) {
		close(fd);
		unlink(g.path);
		start_error(err);
		return;
	}
	g.live = fw89_screen_push(g.app, &live_def, NULL);
	if (!g.live)
		finish(fw89_tr("recorder.start_failed"), 0);
}

static void toggle(void) {
	if (g.state == RECORDING) {
		int err = halt();
		if (!err)
			err = wav_sync(&g.wav);
		if (err) {
			finish(NULL, err);
			return;
		}
		fw89_app_set_switcher_name(g.app, fw89_tr("recorder.paused"));
	} else {
		int err = run();
		if (err)
			start_error(err);
	}
	fw89_screen_rebuild(g.live);
}

static void live_build(fw89_screen *s) {
	bool on = g.state == RECORDING;
	g.live = s;
	fw89_screen_set_title(s, fw89_tr("recorder.name"));
	bool square = fw89_display_is_square();
	fw89_element root = fw89_screen_set_panel(s, square ? FW89_GAP_XS : FW89_GAP_M);
	fw89_element card = fw89_panel_add_box(s, root,
	        FW89_ELEMENT_CARD | FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_FILL | (square ? FW89_ELEMENT_COMPACT : 0),
	        square ? FW89_GAP_0 : FW89_GAP_S);
	fw89_panel_add_icon(s, card, 0, on ? FW89_ICON_MICROPHONE_STAGE : FW89_ICON_PAUSE,
	        square ? FW89_ICON_SIZE_INLINE : FW89_ICON_SIZE_MENU, on ? FW89_COLOR_DANGER : FW89_COLOR_TEXT_HINT);
	g.time_el = fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CLOCK, FW89_COLOR_TEXT, "");
	fw89_panel_add_text(s, card, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_BODY, FW89_COLOR_TEXT_SECONDARY,
	        fw89_tr(on ? "recorder.recording" : "recorder.paused"));
	g.room_el = fw89_panel_add_text(s, root, FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, "");
	show();
	fw89_screen_set_softkeys(s, fw89_tr("recorder.stop"), on ? FW89_ICON_PAUSE : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
}

static void stop_answer(fw89_screen *s, bool left) {
	(void)s;
	if (left && g.state != IDLE)
		finish(NULL, 0);
}

static bool live_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_CENTER:
			toggle();
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			finish(NULL, 0);
			return true;
		case FW89_KEY_ROLE_SOFT_RIGHT:
		case FW89_KEY_ROLE_END: {
			struct fw89_dialog d = {.icon = FW89_ICON_MICROPHONE_STAGE,
			        .tone = FW89_DIALOG_NORMAL,
			        .title = fw89_tr("recorder.stop_ask"),
			        .text = fw89_tr("recorder.stop_text"),
			        .accept_label = fw89_tr("recorder.stop"),
			        .dismiss_label = fw89_tr("recorder.go_on"),
			        .answered = stop_answer};
			fw89_dialog_show(s, &d);
			return true;
		}
		default:
			return false;
	}
}

static void live_destroy(fw89_screen *s) {
	(void)s;
	g.live = NULL;
}

static const struct fw89_screen_definition live_def = {
        .id = "recording", .build = live_build, .key = live_key, .destroy = live_destroy};

/* --- The list ------------------------------------------------------------------------------- */

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[64];
	if (!i) {
		r->icon = FW89_ICON_MICROPHONE_STAGE;
		r->accent_icon = true;
		r->label = fw89_tr("recorder.new");
		room_text(sub, sizeof(sub), chosen_format(), room(card_in()));
		r->second_line = sub;
		return;
	}
	struct entry *e = &g.e[i - 1];
	if (!e->known) {
		char path[PATH_MAX_LEN];
		struct stat st;
		e->known = true;
		if (entry_path(e, path, sizeof(path)) && stat(path, &st) == 0) {
			e->when = st.st_mtime;
			wav_length(path, &e->ms);
		}
	}
	struct fw89_date_time t = {0};
	char len[24];
	fw89_local_time_from_unix((uint32_t)e->when, &t);
	stamp(len, sizeof(len), e->ms);
	snprintf(sub, sizeof(sub), "%s · %02d.%02d.%04d", len, t.day, t.month, t.year);
	r->icon = FW89_ICON_FILE_AUDIO;
	r->label_scrolls = true;
	r->label = e->name;
	r->second_line = sub;
}

static void list_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("recorder.name"));
	fw89_screen_set_list(s, g.n + 1, FW89_ROW_DOUBLE, row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void play(struct entry *e) {
	char path[PATH_MAX_LEN];
	int err = entry_path(e, path, sizeof(path)) ? fw89_file_open_in_app(path) : -EIO;
	if (err == -EAGAIN)
		fw89_toast_show(fw89_tr("ui.sound_busy"), FW89_ICON_MUSIC_NOTES);
	else if (err)
		fw89_error_show(fw89_tr("files.err_io"));
}

static void activate(fw89_screen *s, unsigned i) {
	(void)s;
	if (!i)
		start();
	else if (i <= g.n)
		play(&g.e[i - 1]);
}

static bool renamed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	char name[256], to[PATH_MAX_LEN];
	bool wav = !strcasecmp(fw89_path_extension(text), "wav");
	size_t max = g.target_card ? 255 : FW89_FILE_NAME_MAX_UTF16_UNITS;
	if (text[0] == '.' || !text[0]) {
		*why = fw89_tr(!text[0] || !strcasecmp(text, ".wav") ? "files.name_empty" : "files.name_bad");
		return false;
	}
	if (snprintf(name, sizeof(name), "%s%s", text, wav ? "" : ".wav") >= (int)sizeof(name) ||
	        fw89_file_name_utf16_units(name) > max) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	snprintf(to, sizeof(to), "%s/%s", folder(g.target_card), name);
	if (strcmp(to, g.target) && rename(g.target, to) != 0) {
		*why = fw89_tr(errno == EEXIST   ? "files.name_taken"
		               : errno == EINVAL ? "files.name_bad"
		                                 : "files.cant_rename");
		return false;
	}
	reload(to);
	return true;
}

/* Out of Music's queue, as a song of its library or as a file that was opened (their numbers come
   after the library's songs). */
static void dequeue(const char *path) {
	uint32_t ids[16], song = fw89_media_find_song_by_path(path);
	uint32_t songs = fw89_media_view_count(FW89_MEDIA_VIEW_SONGS, FW89_MEDIA_NONE);
	char other[PATH_MAX_LEN];
	/* From the end: a place that is left doesn't move the ones before it. */
	for (uint32_t end = fw89_media_view_count(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE); end > 0;) {
		uint32_t from = end > 16 ? end - 16 : 0;
		uint32_t n = fw89_media_view_get_ids(FW89_MEDIA_VIEW_QUEUE, FW89_MEDIA_NONE, from, ids, end - from);
		for (uint32_t i = n; i-- > 0;)
			if (ids[i] == song ||
			        (ids[i] >= songs && fw89_media_get_song_path(ids[i], other, sizeof(other)) >= 0 &&
			                !strcmp(other, path)))
				fw89_media_queue_remove(from + i);
		end = from;
	}
}

static void deleted(fw89_screen *s, bool left) {
	(void)s;
	if (!left)
		return;
	if (unlink(g.target) != 0) {
		fw89_error_show(fw89_tr("files.cant_delete"));
	} else {
		fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
		dequeue(g.target);
		fw89_media_rescan(); /* Music lists recordings too */
	}
	reload(NULL);
}

static void format_chosen(fw89_screen *s, int i) {
	if (i < 0 || !g.st)
		return;
	int err = fw89_settings_set_int(g.st, KEY_FORMAT, i == 1 ? WAV_IMA : WAV_PCM);
	if (err)
		fw89_error_show(fw89_tr("files.err_io"));
	fw89_screen_rebuild(s); /* the time there is room for */
}

static void ask_format(fw89_screen *s) {
	const char *items[] = {fw89_tr("recorder.best"), fw89_tr("recorder.small")};
	fw89_sheet(s, fw89_tr("recorder.quality"), items, 2, chosen_format() == WAV_IMA, format_chosen);
}

static void option(fw89_screen *s, int i) {
	if (i == 3) {
		ask_format(s);
		return;
	}
	/* The list may have changed under the sheet: the card came or went. */
	unsigned at = find(g.target);
	if (i < 0 || !at)
		return;
	struct entry *e = &g.e[at - 1];
	g.target_card = e->card;
	if (i == 0) {
		play(e);
	} else if (i == 1) {
		char base[256];
		snprintf(base, sizeof(base), "%.*s", (int)strlen(e->name) - 4, e->name);
		struct fw89_editor_definition d = {.title = fw89_tr("files.rename_title"),
		        .text = base,
		        .extension = e->name + strlen(e->name) - 4,
		        .max_characters = e->card ? 255 : FW89_FILE_NAME_MAX_UTF16_UNITS,
		        .kind = FW89_EDITOR_FILE_NAME,
		        .done = renamed};
		fw89_editor_push(g.app, &d, NULL);
	} else {
		char len[24];
		stamp(len, sizeof(len), e->ms);
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
		        .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("recorder.delete_ask"),
		        .subject = e->name,
		        .subject_info = len,
		        .text = fw89_tr("files.cant_undo"),
		        .accept_label = fw89_tr("files.delete"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = deleted};
		fw89_dialog_show(s, &d);
	}
}

static void new_chosen(fw89_screen *s, int i) {
	if (i == 0)
		start();
	else if (i == 1)
		ask_format(s);
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	const char *none[] = {fw89_tr("recorder.new"), fw89_tr("recorder.quality")};
	const char *items[] = {fw89_tr("recorder.play"), fw89_tr("files.rename"),
	        fw89_tr("files.delete"), fw89_tr("recorder.quality")};
	struct entry *e = focused();
	if (e && entry_path(e, g.target, sizeof(g.target)))
		fw89_sheet(s, fw89_tr("ui.options"), items, 4, 0, option);
	else if (!e)
		fw89_sheet(s, fw89_tr("ui.options"), none, 2, 0, new_chosen);
	return true;
}

static const struct fw89_screen_definition list_def = {
        .id = "recordings", .build = list_build, .key = list_key, .row_chosen = activate};

/* --- The app -------------------------------------------------------------------------------- */

static void on_event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type == FW89_EVENT_CALL) {
		/* Before the call takes the microphone: the ring needs the audio path. */
		if (g.state == RECORDING && ev->data.call.state != FW89_CALL_NONE &&
		        ev->data.call.state != FW89_CALL_ENDED)
			finish(NULL, -EINTR);
		return;
	}
	bool in = ev->data.card.state == FW89_CARD_MOUNTED;
	if (in == g.mounted)
		return;
	g.mounted = in;
	struct stat st;
	if (in && g.leftover[0]) {
		if (stat(g.leftover, &st) == 0 && st.st_size == 0)
			unlink(g.leftover);
		g.leftover[0] = '\0';
	}
	if (!in && g.state != IDLE && g.on_card)
		finish(NULL, -ENODEV);
	else
		reload(NULL);
}

static int create(fw89_app *app) {
	memset(&g, 0, sizeof(g));
	g.app = app;
	g.mounted = card_in();
	fw89_settings_open(&settings, &g.st); /* NULL: the default */
	g.list = fw89_screen_push(app, &list_def, NULL);
	if (!g.list) {
		fw89_settings_close(g.st);
		return -ENOMEM;
	}
	fw89_event_subscribe(app, FW89_EVENT_CARD | FW89_EVENT_CALL, on_event, NULL);
	reload(NULL);
	return 0;
}

static void resume(fw89_app *app) {
	(void)app;
	if (g.state == IDLE)
		reload(NULL); /* Files may have changed them */
}

static void destroy(fw89_app *app) {
	(void)app;
	g.tick = 0; /* the closing app's timers are gone already */
	if (g.state != IDLE)
		save(0);
	fw89_settings_close(g.st);
	clear();
}

const struct fw89_app_definition fw89_app_recorder = {.id = "recorder",
        .name = "recorder.name",
        .icon = FW89_ICON_MICROPHONE_STAGE,
        .create = create,
        .resume = resume,
        .destroy = destroy};
