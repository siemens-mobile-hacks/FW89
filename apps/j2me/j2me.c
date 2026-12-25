/* SPDX-License-Identifier: MIT */
/*
 * Java: the games in the Java folders of the phone and the card, and in the stock firmware's
 * folders, on the phone's Java VM (fw89/java.h, doc/java-games.md). A jar with
 * a .jad naming a main class is a CLDC program: it runs and its output is shown. Anything else
 * is a MIDlet suite: it runs on FW89's MIDP 2.0 classes, draws into the frame buffer that a
 * full-screen surface shows, and takes every key of that screen; the End key minimizes it. Files
 * opens a jar anywhere here (its open). Options on the list opens a MIDlet's own options: "Centre
 * on screen", "Scale to screen", its game size and "Phone name" (D74, D68, fw89_java_options_set).
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <errno.h>
#include <fw89/fs.h>

#include <fw89/fw89.h>

#include "icon.h"

#define JARS_MAX 128
#define TEXT_MAX  2048

enum kind { K_MIDLET, K_CLDC };

struct jar {
	char name[FW89_JAVA_NAME_MAX + 1]; /* without ".jar" */
	char main[FW89_JAVA_MAIN_MAX + 1];
	char sub[48]; /* the row's second line */
	char title[48]; /* MIDlet-Name, or the name: the switcher shows it (cut there) */
	uint8_t kind;
	char path[FW89_JAVA_PATH_MAX + 1]; /* outside FW89_JAVA_DIR: the jar's absolute path */
};

struct state {
	fw89_app *app;
	struct jar jars[JARS_MAX];
	struct jar current;
	char path[FW89_JAVA_PATH_MAX + 1]; /* the jar Files opened, anywhere; "" for the list's */
	unsigned count;
	char text[TEXT_MAX + 1];
	size_t len;
	fw89_screen *run_screen; /* the run screen while it exists */
	fw89_el image; /* the MIDlet's frame on it, -1 while there is none */
	bool drew;     /* the MIDlet has drawn: its screen is its frame, also once that is gone */
	unsigned frame;
	bool midlet_shown;  /* the run screen shows a MIDlet's frame, not a program's output */
	bool ended;        /* the run is over; its screen stays */
	bool show_pending; /* a start from the console: the next Java event shows the screen */
	bool started;      /* the run screen's run was started here (leaving it stops it) */
	bool paused;       /* the app is in the background: its run is not shown */
	/* A start asked for while another jar ran: it waits for that run to end. */
	struct jar next;
	char next_path[FW89_JAVA_PATH_MAX + 1];
	bool next_pending;
	/* The jar whose options are open, and its options. */
	struct jar opt_jar;
	struct fw89_java_options opt;
	fw89_screen *list; /* the list screen while it exists */
	int card;          /* its state in the last event, -1 before one */
	struct icons *icons; /* the suites' own icons, for the list */
	uint32_t icons_bg;
	char dir[FW89_JAVA_PATH_MAX + 1]; /* "fw89 j2me dir": the list's jars from here instead */
};

/* The jar's kind and main class from the .jad beside it (none: a MIDlet suite). */
static void describe(struct jar *j, const char *jad) {
	j->kind = K_MIDLET;
	char line[128];
	FILE *f = fopen(jad, "r");
	/* Main-Class makes a CLDC program of the jar, wherever it stands in the file; the
	   class of MIDlet-1 is shown for a MIDlet suite. */
	char main_class[FW89_JAVA_MAIN_MAX + 1] = "";
	char midlet_class[FW89_JAVA_MAIN_MAX + 1] = "";
	/* Bound the synchronous list scan even for a descriptor with no newlines
	   or with embedded NULs. Each read consumes at most sizeof(line) - 1. */
	for (unsigned i = 0; f && i < 256 && fgets(line, sizeof(line), f); i++) {
		char *value = strchr(line, ':');
		if (!value)
			continue;
		*value++ = 0;
		while (*value == ' ')
			value++;
		char *end = strpbrk(value, "\r\n");
		if (end)
			*end = 0;
		if (strcmp(line, "Main-Class") == 0) {
			snprintf(main_class, sizeof(main_class), "%s", value);
		} else if (strcmp(line, "MIDlet-Name") == 0 && value[0]) {
			snprintf(j->title, sizeof(j->title), "%s", value);
		} else if (strcmp(line, "MIDlet-1") == 0 && !midlet_class[0]) {
			char *cls = strrchr(value, ',');
			if (cls) {
				cls++;
				while (*cls == ' ')
					cls++;
				snprintf(midlet_class, sizeof(midlet_class), "%s", cls);
			}
		}
	}
	if (f)
		fclose(f);
	if (!j->title[0])
		snprintf(j->title, sizeof(j->title), "%s", j->name);
	const char *shown;
	if (main_class[0] && strlen(main_class) <= FW89_JAVA_MAIN_MAX) {
		j->kind = K_CLDC;
		strcpy(j->main, main_class);
		shown = main_class;
	} else {
		j->kind = K_MIDLET;
		if (strlen(midlet_class) <= FW89_JAVA_MAIN_MAX)
			strcpy(j->main, midlet_class);
		shown = midlet_class;
	}
	const char *kind = fw89_tr(j->kind == K_MIDLET ? "j2me.midlet" : "j2me.cldc");
	if (shown[0] && strlen(shown) <= FW89_JAVA_MAIN_MAX)
		snprintf(j->sub, sizeof(j->sub), "%s %s", kind, shown);
	else
		snprintf(j->sub, sizeof(j->sub), "%s", kind);
}

/* Where suites are found besides FW89_JAVA_DIR (doc/java-games.md): FW89's folder on the card,
   and the stock firmware's folders, the SGOLD2 phones' Games and Applications and the SGOLD
   phones' Java/jam ones. Each is a folder whose name matches ignoring
   case (the card's FAT matches long names exactly). A suite is a folder of its own there
   ("Java/Chess/Chess.jar" and its .jad), or a jar right in it. */
static const struct {
	const char *root, *name;
} stock_dirs[] = {
        {FW89_DIR_CARD, FW89_JAVA_FOLDER}, {FW89_DIR_DATA, "Games"}, {FW89_DIR_DATA, "Applications"},
        {FW89_DIR_CARD, "Games"}, {FW89_DIR_CARD, "Applications"},
#ifdef FW89_SGOLD_FULL
        {FW89_DIR_DATA "/Java/jam", "Applications"}, {FW89_DIR_DATA "/Java/jam", "Games"},
#endif
};

/* root has a folder called name, ignoring case. */
static bool has_folder(const char *root, const char *name) {
	DIR *d = opendir(root);
	struct dirent *e;
	bool found = false;
	while (d && !found && (e = readdir(d)) != NULL)
		found = strcasecmp(e->d_name, name) == 0;
	if (d)
		closedir(d);
	return found;
}

/* The card's Java folder, made when the list opens with a card without it in (the phone's is
   javad's), so that the place the empty list names is there on both. */
static void make_card_folder(void) {
	struct fw89_status st;
	fw89_status_get(&st);
	if (st.card == FW89_CARD_MOUNTED && !has_folder(FW89_DIR_CARD, FW89_JAVA_FOLDER))
		mkdir(FW89_DIR_CARD "/" FW89_JAVA_FOLDER, 0755);
}

/* Adds the jar dir/file (a ".jar" name) to the list; path stays empty for FW89_JAVA_DIR's. */
static void add_jar(struct state *st, const char *dir, const char *file, bool stock) {
	size_t n = strlen(file);
	char path[FW89_JAVA_PATH_MAX + 1];
	if (st->count >= JARS_MAX || n < 5 || n > FW89_JAVA_NAME_MAX ||
	        strcasecmp(file + n - 4, ".jar") != 0)
		return;
	if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, file) >= sizeof(path))
		return;
	struct jar *j = &st->jars[st->count];
	memset(j, 0, sizeof(*j));
	memcpy(j->name, file, n - 4);
	/* The list's own jars run by name, which needs the ".jar" spelt that way. */
	if (stock || strcmp(file + n - 4, ".jar") != 0)
		memcpy(j->path, path, strlen(path) + 1);
	char jad[FW89_JAVA_PATH_MAX + 1];
	memcpy(jad, path, strlen(path) + 1);
	size_t len = strlen(jad);
	jad[len - 1] = jad[len - 1] == 'R' ? 'D' : 'd';
	describe(j, jad);
	st->count++;
}

static void load_dir(struct state *st, const char *dir, bool stock, bool subdirs) {
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d)
		return;
	while (st->count < JARS_MAX && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		size_t n = strlen(e->d_name);
		if (n >= 4 && strcasecmp(e->d_name + n - 4, ".jar") == 0) {
			add_jar(st, dir, e->d_name, stock);
		} else if (subdirs &&
		           (n < 4 || strcasecmp(e->d_name + n - 4, ".jad") != 0)) {
			/* Any other name may be a suite's folder; opendir() refuses a file. A jar in a
			   folder runs by its path. */
			char sub[FW89_JAVA_PATH_MAX + 1];
			if ((size_t)snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) < sizeof(sub))
				load_dir(st, sub, true, false);
		}
	}
	closedir(d);
}

/* The suites of root's folders called name, ignoring case. */
static void load_named(struct state *st, const char *root, const char *name) {
	DIR *d = opendir(root);
	struct dirent *e;
	if (!d)
		return;
	while (st->count < JARS_MAX && (e = readdir(d)) != NULL) {
		char dir[FW89_JAVA_PATH_MAX + 1];
		if (strcasecmp(e->d_name, name) == 0 &&
		        (size_t)snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name) < sizeof(dir))
			load_dir(st, dir, true, true);
	}
	closedir(d);
}

static int by_name(const void *a, const void *b) {
	return fw89_collate(((const struct jar *)a)->name, ((const struct jar *)b)->name);
}

/* The jars in name order, as Files lists them. */
static void load(struct state *st) {
	st->count = 0;
	if (st->dir[0]) {
		load_dir(st, st->dir, true, true);
	} else {
		load_dir(st, FW89_JAVA_DIR, false, true);
		for (size_t i = 0; i < sizeof(stock_dirs) / sizeof(stock_dirs[0]); i++)
			load_named(st, stock_dirs[i].root, stock_dirs[i].name);
	}
	qsort(st->jars, st->count, sizeof(st->jars[0]), by_name);
}

/* The jar's path and its .jad's (same name, .jad for .jar). */
static void jar_paths(const struct jar *j, char *path, char *jad, size_t len) {
	if (j->path[0])
		snprintf(path, len, "%s", j->path);
	else
		snprintf(path, len, "%s/%s.jar", FW89_JAVA_DIR, (const char *)j->name);
	snprintf(jad, len, "%s", path);
	size_t n = strlen(jad);
	if (n)
		jad[n - 1] = jad[n - 1] == 'R' ? 'D' : 'd';
}

static void jar_row(fw89_screen *s, unsigned i, struct fw89_row *row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	const struct jar *j = &st->jars[i];
	char path[FW89_JAVA_PATH_MAX + 1], jad[FW89_JAVA_PATH_MAX + 1];
	row->label = j->name;
	row->sub = j->sub;
	row->flags = FW89_ROW_DATA | FW89_ROW_DATA2 | FW89_ROW_IMAGE;
	row->icon = FW89_ICON_STAR | FW89_ICON_FILL;
	jar_paths(j, path, jad, sizeof(path));
	icons_row(st->icons, path, jad, row);
}

/* The icons' background, the raised colour of the theme, as 0xRRGGBB. */
static uint32_t icons_bg(void) {
	uint16_t c = fw89_rgb565(FW89_C_RAISED);
	uint32_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
	return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* --- CLDC programs: the output ------------------------------------------------------------- */

static void output_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	fw89_title_data(s, st->current.name);
	bool runs = st->started && !st->ended;
	fw89_softkeys(s, runs ? fw89_tr("j2me.stop") : NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	if (runs)
		fw89_title_pill(s, fw89_tr("j2me.running"));
	if (st->len == 0)
		fw89_empty(s, FW89_ICON_CARDS, st->current.main,
		        fw89_tr(st->ended ? "j2me.ended" : "j2me.waiting"));
	else
		fw89_textview_log(s, st->text);
}

static bool output_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT || !st->started || st->ended)
		return false;
	fw89_java_stop();
	fw89_toast(fw89_tr("j2me.stopping"), FW89_ICON_INFO);
	return true;
}

/* The output so far, on the screen: the newest TEXT_MAX bytes. Changed: the screen is made again
   even without new output. */
static void drain(fw89_app *app, bool changed) {
	struct state *st = fw89_app_data(app);
	char buf[256];
	int n;

	while ((n = fw89_java_output(buf, sizeof(buf))) > 0) {
		for (int i = 0; i < n; i++) {
			unsigned char c = (unsigned char)buf[i];
			if (c == '\r' || (c < 0x20 && c != '\n' && c != '\t'))
				continue;
			if (st->len == TEXT_MAX) {
				size_t from = TEXT_MAX / 2;
				while (from < TEXT_MAX && ((unsigned char)st->text[from] & 0xC0) == 0x80)
					from++;
				st->len = TEXT_MAX - from;
				memmove(st->text, st->text + from, st->len);
			}
			st->text[st->len++] = (char)c;
			changed = true;
		}
		st->text[st->len] = 0;
	}
	if (changed && st->run_screen)
		fw89_screen_rebuild(st->run_screen);
}

/* --- MIDlets: the full-screen frame -------------------------------------------------------- */

static void midlet_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	int w, h;
	if (st->ended && fw89_java_frame_size(&w, &h) < 0) {
		/* Something else was in front since the run ended: its last frame went with this screen. */
		st->image = -1;
		fw89_title_data(s, st->current.title);
		fw89_empty(s, FW89_ICON_CARDS, fw89_tr("j2me.ended"), NULL);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_screen_style(s, FW89_SCREEN_FULLSCREEN);
	/* The frame is shown where javad keeps it: building draws the newest pixels. */
	st->image = fw89_java_frame_el(s, fw89_panel(s, 0), 0);
	st->drew |= st->image >= 0;
}

/* Every key is the MIDlet's, the End key included only as the way back. */
static bool midlet_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (k->role == FW89_ROLE_END && k->type == FW89_KEY_PRESS)
		return false;
	if (st->ended) {
		/* Not the release of the key that ended it. */
		if (k->type == FW89_KEY_PRESS)
			fw89_screen_pop(s);
		return true;
	}
	fw89_java_key(k);
	return true;
}

/* --- A run's screen ------------------------------------------------------------------------- */

/* The next run takes over the screen of the one before: closed, it would bring the app that
   started it (Files) to the front, and the new screen would come up behind that. */
static struct fw89_screen_def run_def;

/* A MIDlet that ended before it drew anything shows what it printed: that says why. */
static bool shows_frame(const struct state *st) {
	return st->midlet_shown && (!st->ended || st->drew);
}

static void run_build(fw89_screen *s) {
	(shows_frame(fw89_app_data(fw89_screen_app(s))) ? midlet_build : output_build)(s);
}

static bool run_key(fw89_screen *s, const struct fw89_key *k) {
	return (shows_frame(fw89_app_data(fw89_screen_app(s))) ? midlet_key : output_key)(s, k);
}

/* Leaving the screen ends the program: nothing else would show its output. */
static void run_destroy(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->run_screen = NULL;
	st->image = -1;
	if (st->started)
		fw89_java_stop();
	st->started = false;
	fw89_app_set_label(st->app, NULL);
}

/* The run's screen, on the UI thread, with the error of a start that failed. */
static void show(struct state *st) {
	fw89_app_set_label(st->app, st->current.title);
	st->image = -1;
	st->drew = false;
	if (st->run_screen)
		fw89_screen_rebuild(st->run_screen);
	else
		st->run_screen = fw89_screen_push(st->app, &run_def, NULL);
	if (st->len && st->midlet_shown)
		fw89_error(st->text);
}

static int start(struct state *st, const struct jar *j);

static bool running(void) {
	struct fw89_java_status js;
	return fw89_java_status(&js) == 0 && js.state == FW89_JAVA_RUNNING;
}

/* The waiting start, once the run before has ended.
   A start that failed shows why, never a MIDlet's screen: the frame there is another run's. */
static void launch_next(struct state *st) {
	st->next_pending = false;
	snprintf(st->path, sizeof(st->path), "%s", st->next_path);
	if (start(st, &st->next) != 0)
		st->midlet_shown = false;
	show(st);
}

/* j2me.stop_text with {running} and {next} filled in. */
static void stop_text(char *out, size_t len, const char *running_name, const char *next_name) {
	const char *t = fw89_tr("j2me.stop_text");
	size_t n = 0;
	out[0] = 0;
	while (*t && n + 1 < len) {
		const char *v = NULL;
		if (!strncmp(t, "{running}", 9))
			v = running_name;
		else if (!strncmp(t, "{next}", 6))
			v = next_name;
		if (v) {
			n += (size_t)snprintf(out + n, len - n, "%s", v);
			if (n >= len)
				n = len - 1;
			t += v == running_name ? 9 : 6;
		} else {
			out[n++] = *t++;
			out[n] = 0;
		}
	}
}

static void stop_chosen(fw89_screen *s, bool left) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (!left) {
		st->next_pending = false;
		return;
	}
	/* The run's state event (javad publishes it last, once the VM's thread is done) starts
	   the next one. */
	fw89_java_stop();
}

/* Starts j (at path, or the list's when path is NULL) and shows it. A run of another jar is
   stopped first if the user agrees; a run of this one comes back to the front. */
static void request(struct state *st, const struct jar *j, const char *path) {
	if (running() && !st->run_screen) {
		/* A run whose screen is gone (the switcher closed Java) is being stopped: this one
		   starts once it has ended, or says why not. */
		st->next = *j;
		snprintf(st->next_path, sizeof(st->next_path), "%s", path ? path : "");
		st->next_pending = true;
		fw89_toast(fw89_tr("j2me.stopping"), FW89_ICON_INFO);
		return;
	}
	if (running() && st->run_screen) {
		if (!strcmp(st->current.name, j->name) && !strcmp(st->path, path ? path : ""))
			return;
		st->next = *j;
		snprintf(st->next_path, sizeof(st->next_path), "%s", path ? path : "");
		st->next_pending = true;
		char text[160];
		stop_text(text, sizeof(text), st->current.title, j->title);
		struct fw89_dialog d = {.icon = FW89_ICON_CARDS,
		        .tone = FW89_TONE_WARN,
		        .title = fw89_tr("j2me.stop_title"),
		        .text = text,
		        .left = fw89_tr("j2me.stop"),
		        .right = fw89_tr("ui.cancel"),
		        .done = stop_chosen};
		fw89_dialog_show(st->run_screen, &d);
		return;
	}
	st->next = *j;
	snprintf(st->next_path, sizeof(st->next_path), "%s", path ? path : "");
	launch_next(st);
}

static void event(const struct fw89_event *ev, void *ctx) {
	fw89_app *app = ctx;
	struct state *st = fw89_app_data(app);
	if (ev->type == FW89_EV_CARD) {
		/* Its suites come and go. */
		if (st->list && ev->u.card.state != st->card)
			fw89_screen_rebuild(st->list);
		st->card = ev->u.card.state;
		return;
	}
	if (st->next_pending && !running()) {
		launch_next(st);
		return;
	}
	if (st->show_pending) {
		/* "fw89 j2me run" started the run from the console thread: its first event
		   (the VM started) brings the screen up, here on the UI thread. */
		st->show_pending = false;
		show(st);
	}
	if (!st->run_screen)
		return;
	if (st->midlet_shown) {
		if (st->ended && st->drew)
			return;
		struct fw89_java_status js;
		bool known = fw89_java_status(&js) == 0;
		if (known && js.state == FW89_JAVA_STUCK) {
			/* Its stop was not taken: what it draws is not to be shown. */
			fw89_screen_pop(st->run_screen);
			fw89_error(fw89_tr("j2me.stuck"));
			return;
		}
		if (known && js.state != FW89_JAVA_RUNNING) {
			bool changed = !st->ended;
			st->ended = true;
			if (!st->drew) {
				drain(app, changed);
				return;
			}
			/* The MIDlet ended by itself: its last frame stays, a key goes back. */
			if (st->image >= 0)
				st->frame = (unsigned)fw89_java_frame_show(st->run_screen, st->image);
			fw89_toast(fw89_tr("j2me.ended"), FW89_ICON_INFO);
			return;
		}
		if (st->image < 0) {
			/* The screen was pushed before the MIDlet drew: its first frame is here
			 * now, and the build shows it. */
			fw89_screen_rebuild(st->run_screen);
			return;
		}
		st->frame = (unsigned)fw89_java_frame_show(st->run_screen, st->image);
	} else {
		struct fw89_java_status js;
		bool over = st->started && fw89_java_status(&js) == 0 && js.state != FW89_JAVA_RUNNING &&
		            js.state != FW89_JAVA_STUCK;
		bool changed = over && !st->ended;
		st->ended |= over;
		drain(app, changed);
	}
}

/* --- A MIDlet's options (D74: where its canvas goes on the screen) ------------------------- */

/* The sizes of "Game size": the screens of the phones most games were written for. */
static const uint16_t sizes[][2] = {{128, 128}, {128, 160}, {132, 176}, {176, 220}};
#define N_SIZES (sizeof(sizes) / sizeof(sizes[0]))

static const char *const centre_keys[] = {"j2me.centre_auto", "j2me.centre_on", "j2me.centre_off"};
/* enum fw89_java_scale's names, and the console's words for them. */
static const char *const scale_keys[] = {"j2me.scale_fit", "j2me.scale_smooth", "j2me.scale_integer",
        "j2me.scale_fill", "j2me.scale_off"};
static const char *const scale_words[] = {"fit", "smooth", "integer", "fill", "off"};
#define N_SCALES (sizeof(scale_keys) / sizeof(scale_keys[0]))
/* enum fw89_java_platform's names, and the console's words for them. */
static const char *const platform_keys[] = {"j2me.platform_auto", "j2me.platform_fw89",
        "j2me.platform_siemens"};
static const char *const platform_words[] = {"auto", "fw89", "siemens"};
#define N_PLATFORMS (sizeof(platform_keys) / sizeof(platform_keys[0]))

enum {
	O_CENTRE,
	O_SCALE,
	O_SIZE,
	O_PLATFORM,
	O_COUNT
};

static const struct fw89_screen_def centre_def, scale_def, size_def, platform_def;

static void opt_save(struct state *st) {
	if (fw89_java_options_set(st->opt_jar.name, &st->opt) != 0)
		fw89_error(fw89_tr("j2me.options_failed"));
}

static void opt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	static char size[16];
	r->kind = FW89_ROW_DOUBLE;
	r->tail = FW89_TAIL_NEXT;
	if (i == O_CENTRE) {
		r->label = fw89_tr("j2me.centre");
		r->sub = fw89_tr(centre_keys[st->opt.centre]);
		return;
	}
	if (i == O_SCALE) {
		r->label = fw89_tr("j2me.scale");
		r->sub = fw89_tr(scale_keys[st->opt.scale < N_SCALES ? st->opt.scale : 0]);
		if (st->opt.centre == FW89_JAVA_CENTRE_OFF)
			r->flags |= FW89_ROW_DIM;
		return;
	}
	if (i == O_PLATFORM) {
		r->label = fw89_tr("j2me.platform");
		r->sub = fw89_tr(platform_keys[st->opt.platform < N_PLATFORMS ? st->opt.platform : 0]);
		return;
	}
	snprintf(size, sizeof(size), "%ux%u", (unsigned)st->opt.w, (unsigned)st->opt.h);
	r->label = fw89_tr("j2me.game_size");
	r->sub = size;
	if (st->opt.centre != FW89_JAVA_CENTRE_ON)
		r->flags |= FW89_ROW_DIM;
}

static void opt_build(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	fw89_title_data(s, st->opt_jar.title);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	fw89_list(s, O_COUNT, FW89_ROW_DOUBLE, opt_row, 0);
}

static void opt_activate(fw89_screen *s, unsigned row) {
	fw89_screen_push(fw89_screen_app(s),
	        row == O_CENTRE  ? &centre_def :
	        row == O_SCALE   ? &scale_def :
	        row == O_SIZE    ? &size_def :
	                           &platform_def,
	        NULL);
}

static const struct fw89_screen_def opt_def = {
        .id = "midlet-options", .build = opt_build, .activate = opt_activate};

static void centre_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	r->label = fw89_tr(centre_keys[i]);
	r->tail = FW89_TAIL_RADIO;
	r->on = st->opt.centre == i;
}

static void centre_build(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	fw89_title(s, fw89_tr("j2me.centre"));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_list(s, 3, FW89_ROW_SINGLE, centre_row, st->opt.centre);
}

static void centre_activate(fw89_screen *s, unsigned row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->opt.centre = (uint8_t)row;
	opt_save(st);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def centre_def = {
        .id = "midlet-centre", .build = centre_build, .activate = centre_activate};

static void scale_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	r->label = fw89_tr(scale_keys[i]);
	r->tail = FW89_TAIL_RADIO;
	r->on = st->opt.scale == i;
}

static void scale_build(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	fw89_title(s, fw89_tr("j2me.scale"));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_list(s, N_SCALES, FW89_ROW_SINGLE, scale_row, st->opt.scale < N_SCALES ? st->opt.scale : 0);
}

static void scale_activate(fw89_screen *s, unsigned row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->opt.scale = (uint8_t)row;
	opt_save(st);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def scale_def = {
        .id = "midlet-scale", .build = scale_build, .activate = scale_activate};

static void size_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	static char label[N_SIZES][16];
	snprintf(label[i], sizeof(label[i]), "%ux%u", (unsigned)sizes[i][0], (unsigned)sizes[i][1]);
	r->label = label[i];
	r->tail = FW89_TAIL_RADIO;
	r->on = st->opt.w == sizes[i][0] && st->opt.h == sizes[i][1];
}

static void size_build(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	unsigned focus = 0;
	for (unsigned i = 0; i < N_SIZES; i++)
		if (st->opt.w == sizes[i][0] && st->opt.h == sizes[i][1])
			focus = i;
	fw89_title(s, fw89_tr("j2me.game_size"));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_list(s, N_SIZES, FW89_ROW_SINGLE, size_row, focus);
}

/* Choosing a size turns centring on: that is what the size is for. */
static void size_activate(fw89_screen *s, unsigned row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->opt.w = sizes[row][0];
	st->opt.h = sizes[row][1];
	st->opt.centre = FW89_JAVA_CENTRE_ON;
	opt_save(st);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def size_def = {
        .id = "midlet-size", .build = size_build, .activate = size_activate};

static void platform_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	r->label = fw89_tr(platform_keys[i]);
	r->tail = FW89_TAIL_RADIO;
	r->on = st->opt.platform == i;
}

static void platform_build(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	fw89_title(s, fw89_tr("j2me.platform"));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_list(s, N_PLATFORMS, FW89_ROW_SINGLE, platform_row,
	        st->opt.platform < N_PLATFORMS ? st->opt.platform : 0);
}

static void platform_activate(fw89_screen *s, unsigned row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	st->opt.platform = (uint8_t)row;
	opt_save(st);
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def platform_def = {
        .id = "midlet-platform", .build = platform_build, .activate = platform_activate};

/* --- The list ------------------------------------------------------------------------------ */

static void list_build(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	struct state *st = fw89_app_data(app);
	fw89_title(s, fw89_tr("j2me.name"));
	make_card_folder();
	load(st);
	/* Icons decoded over another theme's colour are made again. */
	if (!st->icons || st->icons_bg != icons_bg()) {
		icons_free(st->icons);
		st->icons_bg = icons_bg();
		st->icons = icons_new(st->app, (unsigned)fw89_ui_size(FW89_SIZE_COVER_THUMB), st->icons_bg);
	}
	icons_set_screen(st->icons, s);
	st->list = s;
	fw89_softkeys(s, st->count ? fw89_tr("ui.options") : NULL, FW89_ICON_NONE,
	        fw89_tr("ui.back"));
	if (st->count == 0) {
		fw89_empty(s, FW89_ICON_CARDS, fw89_tr("j2me.no_jars"), fw89_tr("j2me.where"));
		return;
	}
	fw89_list(s, st->count, FW89_ROW_DOUBLE, jar_row, 0);
}

/* Options: the focused MIDlet's options (a CLDC program has none). */
static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT || st->count == 0)
		return false;
	unsigned i = fw89_list_focus(s);
	if (i >= st->count)
		return true;
	if (st->jars[i].kind != K_MIDLET) {
		fw89_toast(fw89_tr("j2me.no_options"), FW89_ICON_INFO);
		return true;
	}
	st->opt_jar = st->jars[i];
	fw89_java_options_get(st->opt_jar.name, &st->opt);
	fw89_screen_push(fw89_screen_app(s), &opt_def, NULL);
	return true;
}

/* Starts the jar (st->path's, or the list's j->name under FW89_JAVA_DIR): any thread. 0, or
   the error of fw89_java_run(). */
static int start(struct state *st, const struct jar *j) {
	st->len = 0;
	st->text[0] = 0;
	st->current = *j;
	st->ended = false;
	st->midlet_shown = j->kind != K_CLDC;
	/* What the run before printed after its screen had gone. */
	char old[64];
	while (fw89_java_output(old, sizeof(old)) > 0)
		;
	char name[sizeof(j->name) + 4];
	snprintf(name, sizeof(name), "%s.jar", j->name);
	const char *file = st->path[0] ? st->path : name;
	int ret = j->kind == K_CLDC ? fw89_java_run(file, j->main) : fw89_java_run_midlet(file);
	st->started = ret == 0;
	if (ret == 0 && st->paused)
		fw89_java_shown(false);
	if (ret == -EBUSY) {
		struct fw89_java_status js;
		bool stuck = fw89_java_status(&js) == 0 && js.state == FW89_JAVA_STUCK;
		snprintf(st->text, sizeof(st->text), "%s", fw89_tr(stuck ? "j2me.stuck" : "j2me.busy"));
		st->len = strlen(st->text);
	} else if (ret != 0) {
		snprintf(st->text, sizeof(st->text), "%s: %s (%d)", fw89_tr("j2me.failed"),
		        (const char *)j->name, ret);
		st->len = strlen(st->text);
	}
	return ret;
}

static void list_activate(fw89_screen *s, unsigned row) {
	struct state *st = fw89_app_data(fw89_screen_app(s));

	if (row >= st->count)
		return;
	const struct jar *j = &st->jars[row];
	request(st, j, j->path[0] ? j->path : NULL);
}

/* The jar a .jad names, beside the .jad: the file name at the end of its MIDlet-Jar-URL (a
   download's URL or a local name), else the .jad's own name with .jar. False when neither is
   there. */
static bool jad_jar(const char *jad, char *jar, size_t len) {
	char line[160], url[FW89_JAVA_PATH_MAX + 1] = "";
	FILE *f = fopen(jad, "r");
	while (f && fgets(line, sizeof(line), f)) {
		if (strncmp(line, "MIDlet-Jar-URL:", 15) != 0)
			continue;
		char *v = line + 15;
		while (*v == ' ' || *v == '\t')
			v++;
		v[strcspn(v, "\r\n?#")] = 0;
		snprintf(url, sizeof(url), "%s", strrchr(v, '/') ? strrchr(v, '/') + 1 : v);
		break;
	}
	if (f)
		fclose(f);
	size_t dir = (size_t)(strrchr(jad, '/') - jad) + 1;
	struct stat s;
	if (url[0] && (size_t)snprintf(jar, len, "%.*s%s", (int)dir, jad, url) < len &&
	        stat(jar, &s) == 0)
		return true;
	snprintf(jar, len, "%s", jad);
	size_t n = strlen(jar);
	jar[n - 1] = jar[n - 1] == 'D' ? 'R' : 'r';
	return stat(jar, &s) == 0;
}

/* A jar anywhere, opened in Files: it runs as one of the list's would, with the .jad beside it
   (same name, .jad for .jar). A .jad opened runs the jar it names. Back from its screen returns
   to Files. */
static void j2me_open(fw89_app *app, const char *arg) {
	struct state *st = fw89_app_data(app);
	char from_jad[FW89_JAVA_PATH_MAX + 1], jad[FW89_JAVA_PATH_MAX + 1] = "";
	size_t arg_len = strlen(arg);
	if (arg[0] == '/' && arg_len > 4 && arg_len <= FW89_JAVA_PATH_MAX &&
	        !strcasecmp(arg + arg_len - 4, ".jad")) {
		if (!jad_jar(arg, from_jad, sizeof(from_jad))) {
			fw89_error(fw89_tr("j2me.no_jar"));
			return;
		}
		strcpy(jad, arg);
		arg = from_jad;
	}
	const char *base = strrchr(arg, '/') ? strrchr(arg, '/') + 1 : arg;
	size_t n = strlen(base);
	struct jar j;

	memset(&j, 0, sizeof(j));
	if (arg[0] != '/' || strlen(arg) > FW89_JAVA_PATH_MAX || n < 5 || n > FW89_JAVA_NAME_MAX ||
	        strchr(arg, ';')) {
		fw89_error(fw89_tr("j2me.cant_open"));
		return;
	}
	memcpy(j.name, base, n - 4);
	if (!jad[0]) {
		strcpy(jad, arg);
		size_t len = strlen(jad);
		jad[len - 1] = jad[len - 1] == 'R' ? 'D' : 'd';
	}
	describe(&j, jad);
	request(st, &j, arg);
}

static void list_destroy(fw89_screen *s) {
	struct state *st = fw89_app_data(fw89_screen_app(s));
	icons_set_screen(st->icons, NULL);
	st->list = NULL;
}

static const struct fw89_screen_def list_def = {.id = "jars",
        .build = list_build,
        .key = list_key,
        .activate = list_activate,
        .destroy = list_destroy};

static int j2me_create(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (!st) {
		st = calloc(1, sizeof(*st));
		if (!st)
			return -ENOMEM;
		fw89_app_set_data(app, st);
	}
	st->app = app;
	st->image = -1;
	st->card = -1;
	run_def.id = "run";
	run_def.build = run_build;
	run_def.key = run_key;
	run_def.destroy = run_destroy;
	int id = fw89_subscribe(
	        app, FW89_EV_MASK(FW89_EV_JAVA) | FW89_EV_MASK(FW89_EV_CARD), event, app);
	(void)id;
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void j2me_destroy(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	if (!st)
		return;
	icons_free(st->icons);
	free(st);
}

/* Minimized, the run goes on unchanged; only the phone's idle clock goes lower (D70). */
static void j2me_pause(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	st->paused = true;
	fw89_java_shown(false);
}

static void j2me_resume(fw89_app *app) {
	struct state *st = fw89_app_data(app);
	st->paused = false;
	fw89_java_shown(true);
}

static void j2me_open(fw89_app *app, const char *arg);

/* fw89 j2me list: the jars and their main classes; fw89 j2me run NAME: one of them; fw89 j2me
   open PATH: a jar anywhere, as Files opens it (a run going on asks first); fw89 j2me centre
   NAME auto|off|WxH: its "Centre on screen" option (D74); fw89 j2me scale NAME
   fit|smooth|integer|fill|off: its "Scale to screen" option; fw89 j2me platform NAME
   auto|fw89|siemens: its "Phone name" option; fw89 j2me icons: each jar's icon
   decoded again, with the time it took; fw89 j2me wait: the list's icons asked for so far are
   decoded and shown (up to 10 s); fw89 j2me dir PATH: the list shows the jars in PATH
   and its folders instead ("" for the usual ones; the host's UI tests). */
static int j2me_command(fw89_app *app, int argc, char *argv[]) {
	struct state *st = fw89_app_data(app);
	load(st);
	if (argc == 1 && strcmp(argv[0], "list") == 0) {
		for (unsigned i = 0; i < st->count; i++)
			printf("j2me: %s %s %s\n", st->jars[i].name,
			        st->jars[i].kind == K_MIDLET ? "MIDlet" : "CLDC",
			        (const char *)st->jars[i].main);
	} else if (argc == 1 && strcmp(argv[0], "icons") == 0) {
		uint32_t all = fw89_ms();
		for (unsigned i = 0; i < st->count; i++) {
			char path[FW89_JAVA_PATH_MAX + 1], jad[FW89_JAVA_PATH_MAX + 1];
			uint16_t *px = NULL, w = 0, h = 0;
			jar_paths(&st->jars[i], path, jad, sizeof(path));
			uint32_t t0 = fw89_ms();
			int err = jar_icon(path, jad, (unsigned)fw89_ui_size(FW89_SIZE_COVER_THUMB), icons_bg(),
			        &px, &w, &h);
			printf("j2me: icon %s %d %ux%u %lu ms\n", (const char *)st->jars[i].name, err,
			        (unsigned)w, (unsigned)h, (unsigned long)(fw89_ms() - t0));
			free(px);
		}
		printf("j2me: icons %u in %lu ms\n", st->count, (unsigned long)(fw89_ms() - all));
	} else if (argc == 1 && strcmp(argv[0], "wait") == 0) {
		bool done = !st->icons || icons_wait(st->icons, 10000);
		printf("j2me: wait %s\n", done ? "done" : "FAIL");
		return done ? 0 : -1;
	} else if (argc == 2 && strcmp(argv[0], "dir") == 0) {
		snprintf(st->dir, sizeof(st->dir), "%s", argv[1]);
		printf("j2me: dir %s\n", st->dir);
		if (st->list)
			fw89_screen_rebuild(st->list);
	} else if (argc == 2 && strcmp(argv[0], "open") == 0) {
		j2me_open(app, argv[1]);
		printf("j2me: opened %s\n", argv[1]);
	} else if (argc == 3 && strcmp(argv[0], "centre") == 0) {
		struct fw89_java_options o;
		unsigned w, h;
		fw89_java_options_get(argv[1], &o);
		if (strcmp(argv[2], "auto") == 0) {
			o.centre = FW89_JAVA_CENTRE_AUTO;
		} else if (strcmp(argv[2], "off") == 0) {
			o.centre = FW89_JAVA_CENTRE_OFF;
		} else if (sscanf(argv[2], "%ux%u", &w, &h) == 2 && w && h && w <= 0xffff && h <= 0xffff) {
			o.centre = FW89_JAVA_CENTRE_ON;
			o.w = (uint16_t)w;
			o.h = (uint16_t)h;
		} else {
			printf("j2me: usage centre JAR auto | off | WxH\n");
			return -EINVAL;
		}
		int ret = fw89_java_options_set(argv[1], &o);
		printf("j2me: centre %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 3 && strcmp(argv[0], "scale") == 0) {
		struct fw89_java_options o;
		fw89_java_options_get(argv[1], &o);
		unsigned i = 0;
		while (i < N_SCALES && strcmp(argv[2], scale_words[i]) != 0)
			i++;
		if (i == N_SCALES) {
			printf("j2me: usage scale JAR fit | smooth | integer | fill | off\n");
			return -EINVAL;
		}
		o.scale = (uint8_t)i;
		int ret = fw89_java_options_set(argv[1], &o);
		printf("j2me: scale %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 3 && strcmp(argv[0], "platform") == 0) {
		struct fw89_java_options o;
		fw89_java_options_get(argv[1], &o);
		unsigned i = 0;
		while (i < N_PLATFORMS && strcmp(argv[2], platform_words[i]) != 0)
			i++;
		if (i == N_PLATFORMS) {
			printf("j2me: usage platform JAR auto | fw89 | siemens\n");
			return -EINVAL;
		}
		o.platform = (uint8_t)i;
		int ret = fw89_java_options_set(argv[1], &o);
		printf("j2me: platform %s %s %d\n", argv[1], argv[2], ret);
		return ret < 0 ? -1 : 0;
	} else if (argc == 2 && strcmp(argv[0], "run") == 0) {
		for (unsigned i = 0; i < st->count; i++) {
			if (strcmp(st->jars[i].name, argv[1]) == 0) {
				struct fw89_java_status js;
				if (fw89_java_status(&js) == 0 && (js.state == FW89_JAVA_RUNNING ||
				                                   js.state == FW89_JAVA_STUCK)) {
					/* The run going on keeps its screen and its state: leaving that
					   screen still stops it. */
					printf("j2me: FAIL %d\n", -EBUSY);
					return -1;
				}
				snprintf(st->path, sizeof(st->path), "%s", st->jars[i].path);
				int ret = start(st, &st->jars[i]);
				if (ret == 0)
					printf("j2me: started %s\n", (const char *)st->jars[i].main);
				else
					printf("j2me: FAIL %d\n", ret);
				/* As choosing the row would: the app comes to the front, and the run's screen
				   follows with the run's first event, on the UI thread. */
				fw89_app_start("j2me", NULL);
				st->show_pending = ret == 0;
				return ret < 0 ? -1 : 0;
			}
		}
		return -ENOENT;
	} else {
		printf("j2me: usage list | run JAR | open PATH | centre JAR auto|off|WxH | "
		       "scale JAR fit|smooth|integer|fill|off | platform JAR auto|fw89|siemens | icons | "
		       "wait | dir PATH\n");
		return -EINVAL;
	}
	return 0;
}

const struct fw89_app_def fw89_app_j2me = {
        .id = "j2me",
        .name = "j2me.name",
        .status = "j2me.status",
        .icon = FW89_ICON_COFFEE,
        .create = j2me_create,
        .resume = j2me_resume,
        .pause = j2me_pause,
        .destroy = j2me_destroy,
        .open = j2me_open,
        .command = j2me_command};
