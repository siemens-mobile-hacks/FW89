/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fw89/fw89.h>
#include <fw89/system/screenrec.h>

#define CLIP_DIR "/Videos/Screen recordings"
#define RESERVE  (1024 * 1024)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
enum {
	FORMAT = 1,
	QUALITY,
	SIZE,
	AUDIO,
	DELAY,
	KEYS,
	INDICATOR,
	STORAGE
};
static const struct fw89_setting options[] = {{FORMAT, FW89_SETTING_INT, "format", 0, 1, 0, 0, NULL},
        {QUALITY, FW89_SETTING_INT, "quality", 0, 2, 1, 0, NULL},
        {SIZE, FW89_SETTING_INT, "resolution", 0, 1, 0, 0, NULL},
        {AUDIO, FW89_SETTING_INT, "audio", 0, 3, 0, 0, NULL},
        {DELAY, FW89_SETTING_INT, "delay", 0, 3, 1, 0, NULL},
        {KEYS, FW89_SETTING_INT, "keys", 0, 1, 0, 0, NULL},
        {INDICATOR, FW89_SETTING_INT, "indicator", 0, 2, 0, 0, NULL},
        {STORAGE, FW89_SETTING_INT, "storage", 0, 2, 0, 0, NULL}};
static const struct fw89_settings_definition settings = {"screenrec", 1, options, COUNT(options)};
static const char *const names[] = {"screenrec.start", "screenrec.clips", "screenrec.format",
        "screenrec.quality", "screenrec.resolution", "screenrec.audio", "screenrec.delay",
        "screenrec.keys", "screenrec.indicator", "screenrec.storage"};
static const char *const values[][4] = {[FORMAT] = {"MP4", "AVI"},
        [QUALITY] = {"screenrec.low", "screenrec.normal", "screenrec.high"},
        [SIZE] = {"screenrec.original", "screenrec.half"},
        [AUDIO] = {"screenrec.off", "screenrec.mic", "screenrec.internal", "screenrec.both"},
        [DELAY] = {"screenrec.off", "screenrec.sec3", "screenrec.sec5", "screenrec.sec10"},
        [KEYS] = {"screenrec.off", "screenrec.on"},
        [INDICATOR] = {"screenrec.line", "screenrec.timer", "screenrec.hidden"},
        [STORAGE] = {"screenrec.auto", "screenrec.phone", "screenrec.card"}};
static const unsigned delays[] = {0, 3, 5, 10};
struct clip {
	char *path;
	time_t when;
	uint64_t bytes;
};
static struct {
	fw89_app *app;
	fw89_screen *main, *clips;
	int tick;
	fw89_settings *prefs;
	unsigned choice, second;
	bool card, paused;
	uint32_t due;
	int fd;
	char path[96];
	struct fw89_screenrec_stats stats;
	uint64_t free;
	struct clip *items;
	unsigned n;
	unsigned focus; /* the clip to focus at the next build, from 1 */
} g;
static unsigned pref(unsigned id) {
	int32_t value = options[id - 1].default_value;
	if (g.prefs)
		fw89_settings_get_int(g.prefs, id, &value);
	return (unsigned)value;
}
static const char *value(unsigned id, unsigned index) {
	const char *v = values[id][index];
	return id == FORMAT ? v : fw89_tr(v);
}
static void clips_again(void);
static uint64_t available(void) {
	uint64_t n, total;
	return fw89_fs_space(g.card ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE, &n, &total, NULL) ? n : 0;
}
static void refresh(void) {
	fw89_app_set_keep_running(g.app, g.tick > 0);
	fw89_app_set_switcher_name(
	        g.app, g.tick ? fw89_tr(g.paused ? "recorder.paused" : "recorder.recording") : NULL);
	if (g.main)
		fw89_screen_rebuild(g.main);
}
static void not_started(int err) {
	fw89_error_show(fw89_tr(err == -ENOSPC     ? "recorder.no_space"
	                   : err == -EBUSY    ? "recorder.busy"
	                   : err == -EALREADY ? "screenrec.camera"
	                   : err == -ENOENT   ? "screenrec.no_card"
	                   : err == -EINTR    ? "screenrec.battery"
	                   : err == -ENODEV   ? "screenrec.sound_error"
	                   : err == -ENOMEM   ? "ui.no_memory"
	                                      : "screenrec.failed"));
}
static void finish(int err, bool closing) {
	if (!closing)
		fw89_timer_stop(g.tick);
	g.tick = 0;
	if (g.fd >= 0) {
		int end = fw89_screenrec_stop(&g.stats);
		fw89_screenrec_hide();
		if (fsync(g.fd) && !end)
			end = -errno;
		if (close(g.fd) && !end)
			end = -errno;
		g.fd = -1;
		if (!g.stats.pictures)
			unlink(g.path);
		if (!err)
			err = end;
		printf("screenrec: stop %s %lu ms %lu pictures error %d\n", g.path,
		        (unsigned long)g.stats.ms, (unsigned long)g.stats.pictures, err);
		if (g.stats.pictures)
			fw89_media_rescan();
		if (!closing) {
			if (err == -ENODEV)
				fw89_error_show(fw89_tr("recorder.removed"));
			else if (err == -ENOSPC)
				fw89_error_show(fw89_tr("recorder.full"));
			else if ((err && err != -EINTR) || !g.stats.pictures)
				fw89_error_show(fw89_tr("screenrec.failed"));
			else
				fw89_toast_show(fw89_tr("screenrec.saved"), FW89_ICON_CHECK);
		}
	} else if (err && !closing) {
		not_started(err);
	}
	g.paused = false;
	if (!closing) {
		clips_again();
		if (g.clips)
			fw89_screen_rebuild(g.clips);
		refresh();
	}
}
static bool flat(const struct fw89_status *st) {
	return !st->charging && st->battery <= 10;
}
/* Chooses the drive; what keeps a recording from starting there. */
static int check(void) {
	struct fw89_status st;
	fw89_status_get(&st);
	if (flat(&st))
		return -EINTR;
	g.card = pref(STORAGE) == 2 || (!pref(STORAGE) && st.card == FW89_CARD_MOUNTED);
	if (g.card && st.card != FW89_CARD_MOUNTED)
		return -ENOENT;
	g.free = available();
	return g.free < RESERVE ? -ENOSPC : 0;
}
static int begin(void) {
	int bad = check();
	if (bad)
		return bad;
	const char *videos = g.card ? FW89_FOLDER_CARD "/Videos" : FW89_FOLDER_PHONE "/Videos";
	const char *folder = g.card ? FW89_FOLDER_CARD CLIP_DIR : FW89_FOLDER_PHONE CLIP_DIR;
	if ((mkdir(videos, 0777) && errno != EEXIST) || (mkdir(folder, 0777) && errno != EEXIST))
		return -errno;
	struct fw89_screenrec_config cfg = {.width = (unsigned)fw89_theme_size(FW89_SIZE_SCREEN_W),
	        .height = (unsigned)fw89_theme_size(FW89_SIZE_SCREEN_H),
	        .quality = pref(QUALITY),
	        .audio = pref(AUDIO),
	        .avi = pref(FORMAT),
	        .half = pref(SIZE)};
	for (unsigned i = 1; i <= 9999; i++) {
		snprintf(g.path, sizeof(g.path), "%s/SCR_%04u.%s", folder, i, cfg.avi ? "avi" : "mp4");
		int fd = open(g.path, O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd < 0) {
			if (errno == EEXIST)
				continue;
			return -errno;
		}
		int err = fw89_screenrec_start(&cfg, fd);
		if (err) {
			close(fd);
			unlink(g.path);
			return err;
		}
		g.fd = fd;
		g.stats = (struct fw89_screenrec_stats){0};
		g.second = 0;
		printf("screenrec: start %s audio %u\n", g.path, cfg.audio);
		refresh();
		return 0;
	}
	return -EEXIST;
}
static void tick(void *ctx) {
	(void)ctx;
	struct fw89_status st;
	fw89_status_get(&st);
	if (flat(&st)) {
		finish(-EINTR, false);
		return;
	}
	if (g.fd < 0) {
		int32_t left = (int32_t)(g.due - fw89_uptime_ms());
		if (left > 0) {
			unsigned n = ((unsigned)left + 999) / 1000;
			if (g.second != n) {
				g.second = n;
				char msg[80];
				snprintf(msg, sizeof(msg), "%s %u", fw89_tr("screenrec.waiting"), n);
				fw89_toast_show(msg, FW89_ICON_CLOCK);
			}
			return;
		}
		if (st.locked) {
			finish(0, false);
			return;
		}
		int err = begin();
		if (err) {
			finish(err, false);
			return;
		}
	}
	int err = fw89_screenrec_poll(g.paused, pref(INDICATOR), pref(KEYS), &g.stats);
	if (err) {
		finish(err, false);
		return;
	}
	if (g.second != g.stats.ms / 1000) {
		g.second = g.stats.ms / 1000;
		g.free = available();
		if (g.free < RESERVE) {
			finish(-ENOSPC, false);
			return;
		}
		fw89_list_refresh_visible_rows(g.main);
	}
}
static void start(bool quick) {
	struct fw89_call_status c;
	if (!fw89_call_get_status(&c) && c.state != FW89_CALL_NONE && c.state != FW89_CALL_ENDED) {
		fw89_error_show(fw89_tr("recorder.busy"));
		return;
	}
	int err = check();
	if (err) {
		not_started(err);
		return;
	}
	g.second = 0;
	g.due = fw89_uptime_ms() + (quick ? 0 : delays[pref(DELAY)] * 1000);
	g.tick = fw89_timer_start_repeating(g.app, 70, tick, NULL);
	if (g.tick <= 0) {
		fw89_error_show(fw89_tr("ui.no_memory"));
		return;
	}
	refresh();
	if (!quick)
		fw89_screen_pop(g.main);
	tick(NULL);
	/* No countdown came before: the clip begins with this. */
	if (quick && g.fd >= 0)
		fw89_toast_show(fw89_tr("screenrec.started"), FW89_ICON_FILM_STRIP);
}
static void pause_toggle(void) {
	if (g.fd < 0)
		return;
	g.paused = !g.paused;
	printf("screenrec: %s\n", g.paused ? "paused" : "resumed");
	refresh();
	tick(NULL);
}
static void on_event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (g.tick <= 0)
		return;
	if (ev->type == FW89_EVENT_CALL) {
		if (ev->data.call.state != FW89_CALL_NONE && ev->data.call.state != FW89_CALL_ENDED)
			finish(g.fd < 0 ? -EBUSY : -EINTR, false);
	} else if (g.fd >= 0 && g.card && ev->data.card.state != FW89_CARD_MOUNTED)
		finish(-ENODEV, false);
}
static void clear_clips(fw89_screen *s) {
	(void)s;
	for (unsigned i = 0; i < g.n; i++)
		free(g.items[i].path);
	free(g.items);
	g.items = NULL;
	g.n = 0;
	g.clips = NULL;
}
static int compare(const void *a, const void *b) {
	const struct clip *x = a, *y = b;
	return x->when == y->when ? strcmp(y->path, x->path) : x->when > y->when ? -1 : 1;
}
static void scan(const char *folder) {
	DIR *dir = opendir(folder);
	if (!dir)
		return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		const char *ext = fw89_path_extension(e->d_name);
		if (strcasecmp(ext, "mp4") && strcasecmp(ext, "avi"))
			continue;
		char path[512];
		struct stat st;
		if (fw89_path_join(folder, e->d_name, path, sizeof(path)) || stat(path, &st) ||
		        !S_ISREG(st.st_mode))
			continue;
		struct clip *items = realloc(g.items, (g.n + 1) * sizeof(*items));
		if (!items)
			break;
		g.items = items;
		char *copy = strdup(path);
		if (!copy)
			break;
		g.items[g.n++] = (struct clip){copy, st.st_mtime, (uint64_t)st.st_size};
	}
	closedir(dir);
}
static void clip_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char sub[96];
	char date[48], size[32];
	struct clip *c = &g.items[i];
	fw89_format_date_time((uint32_t)c->when, date, sizeof(date));
	fw89_format_size(size, sizeof(size), c->bytes);
	snprintf(sub, sizeof(sub), "%s  %s", date, size);
	r->label = fw89_path_file_name(c->path);
	r->second_line = sub;
	r->icon = FW89_ICON_FILM_STRIP;
	r->label_scrolls = true;
}
static void clips_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("screenrec.clips"));
	if (g.n) {
		fw89_screen_set_list(s, g.n, FW89_ROW_DOUBLE, clip_row, 0);
		if (g.focus)
			fw89_list_keep_focus_on_row(s, g.focus - 1);
	} else {
		fw89_screen_set_empty_message(s, FW89_ICON_FILM_STRIP, fw89_tr("screenrec.empty"), NULL);
	}
	fw89_screen_set_softkeys(s, g.n ? fw89_tr("ui.options") : NULL, g.n ? FW89_ICON_PLAY : FW89_ICON_NONE,
	        fw89_tr("ui.back"));
	g.focus = 0;
}
static void play(fw89_screen *s, unsigned i) {
	(void)s;
	if (i < g.n && fw89_file_open_in_app(g.items[i].path))
		fw89_error_show(fw89_tr("files.err_io"));
}
static void clip_option(fw89_screen *s, int i) {
	unsigned at = fw89_list_focused_row(s);
	if (at >= g.n)
		return;
	if (i == 0)
		play(s, at);
	else if (i == 1)
		fw89_app_start("files", g.items[at].path);
}
static bool clips_key(fw89_screen *s, const struct fw89_key *k) {
	if (!g.n || k->role != FW89_KEY_ROLE_SOFT_LEFT || k->type != FW89_KEY_PRESS)
		return false;
	const char *items[] = {fw89_tr("screenrec.play"), fw89_tr("files.show")};
	fw89_sheet(s, fw89_tr("ui.options"), items, 2, 0, clip_option);
	return true;
}
static const struct fw89_screen_definition clips_def = {.id = "screenclips",
        .build = clips_build,
        .key = clips_key,
        .row_chosen = play,
        .destroy = clear_clips};
static void load(void) {
	scan(FW89_FOLDER_CARD CLIP_DIR);
	scan(FW89_FOLDER_PHONE CLIP_DIR);
	if (g.n > 1)
		qsort(g.items, g.n, sizeof(*g.items), compare);
}
/* Reads the open list of recordings again; the focused one keeps the focus. */
static void clips_again(void) {
	fw89_screen *s = g.clips;
	if (!s)
		return;
	/* Not built since the last time: the list's own focus is still the old one's. */
	unsigned at = g.focus ? g.focus - 1 : fw89_list_focused_row(s);
	char *path = NULL;
	if (at < g.n) {
		path = g.items[at].path;
		g.items[at].path = NULL;
	}
	clear_clips(NULL);
	g.clips = s;
	load();
	for (unsigned i = 0; path && i < g.n; i++)
		if (!strcmp(g.items[i].path, path))
			g.focus = i + 1;
	free(path);
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char text[32];
	if (g.tick <= 0) {
		r->label = fw89_tr(names[i]);
		if (i < 2)
			r->icon = i ? FW89_ICON_FILM_STRIP : FW89_ICON_CIRCLE | FW89_ICON_FILL;
		else {
			r->tail = FW89_ROW_TAIL_VALUE;
			r->value = value(i - 1, pref(i - 1));
		}
		return;
	}
	if (!i) {
		r->label = fw89_tr(g.fd < 0 ? "ui.cancel" : "screenrec.stop");
		return;
	}
	if (i == 1) {
		r->label = fw89_tr(g.paused ? "screenrec.resume" : "screenrec.pause");
		r->icon = g.paused ? FW89_ICON_PLAY : FW89_ICON_PAUSE;
		return;
	}
	r->tail = FW89_ROW_TAIL_VALUE;
	r->label = fw89_tr(i == 2   ? "screenrec.duration"
	                   : i == 3 ? "screenrec.size"
	                            : "screenrec.free");
	if (i == 2)
		snprintf(text, sizeof(text), "%02u:%02u:%02u", g.second / 3600, g.second / 60 % 60,
		        g.second % 60);
	else
		fw89_format_size(text, sizeof(text), i == 3 ? g.stats.bytes : g.free);
	r->value = text;
}
static void choose(fw89_screen *s, int index) {
	if (index < 0 || g.tick > 0)
		return;
	if (!g.prefs || fw89_settings_set_int(g.prefs, (uint16_t)g.choice, index))
		fw89_error_show(fw89_tr("files.err_io"));
	fw89_list_refresh_visible_rows(s);
}
static void activate(fw89_screen *s, unsigned i) {
	if (g.tick > 0) {
		if (!i)
			finish(0, false);
		else if (i == 1)
			pause_toggle();
	} else if (!i)
		start(false);
	else if (i == 1) {
		load();
		g.clips = fw89_screen_push(g.app, &clips_def, NULL);
		if (!g.clips)
			clear_clips(NULL);
	} else if (i < COUNT(names)) {
		unsigned id = i - 1;
		g.choice = id;
		const char *items[4];
		unsigned n = (unsigned)options[id - 1].max + 1;
		for (unsigned j = 0; j < n; j++)
			items[j] = value(id, j);
		fw89_sheet(s, fw89_tr(names[i]), items, n, pref(id), choose);
	}
}
static void build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("screenrec.name"));
	fw89_screen_set_list(s, g.tick ? (g.fd < 0 ? 1 : 5) : COUNT(names), FW89_ROW_SINGLE, row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static const struct fw89_screen_definition main_def = {
        .id = "screenrec", .build = build, .row_chosen = activate};
static int create(fw89_app *app) {
	g.app = app;
	g.fd = -1;
	fw89_settings_open(&settings, &g.prefs);
	g.main = fw89_screen_push(app, &main_def, NULL);
	if (!g.main)
		return -ENOMEM;
	fw89_event_subscribe(app, FW89_EVENT_CARD | FW89_EVENT_CALL, on_event, NULL);
	return 0;
}
static void resume(fw89_app *app) {
	(void)app;
	clips_again();
}
static void shortcut(fw89_app *app, const char *arg) {
	(void)app;
	if (!fw89_screenrec_shortcut())
		return;
	if (!strcmp(arg, "pause"))
		pause_toggle();
	else if (!strcmp(arg, "toggle")) {
		if (g.tick > 0)
			finish(0, false);
		else
			start(true);
	}
}
static void destroy(fw89_app *app) {
	(void)app;
	if (g.tick > 0)
		finish(0, true);
	fw89_settings_close(g.prefs);
	memset(&g, 0, sizeof(g));
}
const struct fw89_app_definition fw89_app_screenrec = {.id = "screenrec",
        .name = "screenrec.name",
        .icon = FW89_ICON_FILM_STRIP,
        .create = create,
        .open = shortcut,
        .resume = resume,
        .destroy = destroy};
