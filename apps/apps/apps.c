/* SPDX-License-Identifier: MIT */
/*
 * Apps (D111): the installed UI apps but the hidden ones (FW89_HIDDEN_IN_MENU) and the Java programs of
 * the phone and the card, by name, from the menu's key 7 ("programs"); and with "manage" (Settings →
 * Apps) every installed package as one entry, and what several of them share: name, version, size, parts, RAM
 * in use, state, dependencies, and Uninstall. Rows show the friendly name (FW89_TITLE, English), else the name.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fw89/system/program.h>
#include <fw89/system/camera.h>

#include "apps.h"
#include "icon.h"
#include "work.h"

void detail_add(struct detail *d, const char *label, const char *value) {
	if (d->n < DETAIL_ROWS) {
		d->label[d->n] = label;
		snprintf(d->value[d->n++], sizeof(d->value[0]), "%s", value);
	}
}

static struct detail *shown; /* of the information screen that is built */

static void detail_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = fw89_tr(shown->label[i]);
	r->second_line = shown->value[i];
	r->second_line_scrolls = true;
}

void detail_list(fw89_screen *s, struct detail *d) {
	shown = d;
	fw89_screen_set_list(s, d->n, FW89_ROW_DOUBLE, detail_row, 0);
}

/* --- The packages (Settings → Apps) --------------------------------------------------------- */

struct packages {
	int n;
	struct fw89_store_package *p;
};

static uint16_t package_icon(uint16_t icon, int kind) {
	return icon != FW89_ICON_NONE        ? icon
	       : kind == FW89_MODULE_UI      ? FW89_ICON_SQUARES_FOUR
	       : kind == FW89_MODULE_CONSOLE ? FW89_ICON_CARET_RIGHT
	       : kind == FW89_MODULE_LIBRARY ? FW89_ICON_CARDS
	                                     : FW89_ICON_FOLDER_SIMPLE;
}

/* "1.2 · 40 KB"; of what others need, who that is: "2.1 MB · for Video". */
static void packages_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct packages *l = fw89_screen_data(s);
	const struct fw89_store_package *p = &l->p[i];
	static char sub[160];
	char size[24];
	r->icon = package_icon(p->icon, p->kind);
	r->app_id = p->app[0] ? p->app : NULL;
	r->label = p->title;
	r->second_line = sub;
	r->label_scrolls = true;
	r->second_line_scrolls = p->users[0];
	fw89_format_size(size, sizeof(size), p->size);
	if (p->state != FW89_STORE_READY)
		package_state(p->state, p->missing, sub, sizeof(sub));
	else if (p->app[0])
		snprintf(sub, sizeof(sub), "%s · %s", p->memory ? fw89_tr("apps.in_memory") : p->version, size);
	else if (p->system)
		snprintf(sub, sizeof(sub), "%s · %s%s%s", size, fw89_tr("apps.system"), p->users[0] ? ", " : "",
		        p->users);
	else if (p->users[0])
		snprintf(sub, sizeof(sub), "%s · %s %s", size, fw89_tr("apps.for"), p->users);
	else
		snprintf(sub, sizeof(sub), "%s · %s", size, fw89_tr("apps.unused"));
}

static void empty(fw89_screen *s) {
	bool area = fw89_store_available();
	fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr(area ? "apps.none" : "store.no_area"),
	        fw89_tr(area ? "apps.none_hint" : "apps.none_hint_ram"));
}

static void packages_build(fw89_screen *s) {
	struct packages *l = fw89_screen_data(s);
	const bool job = fw89_store_running();
	if (job) {
		packages_wait(s);
	} else {
		free(l->p);
		l->n = fw89_store_packages(&l->p);
	}
	fw89_screen_set_title(s, fw89_tr("apps.packages"));
	if (l->n > 0)
		fw89_screen_set_list(s, (unsigned)l->n, FW89_ROW_DOUBLE, packages_row, 0);
	else if (job)
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("store.busy"), NULL);
	else
		empty(s);
	fw89_screen_set_softkeys(s, NULL, l->n > 0 ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void packages_activate(fw89_screen *s, unsigned row) {
	const struct packages *l = fw89_screen_data(s);
	if ((int)row < l->n)
		package_show(fw89_screen_app(s), l->p[row].name);
}

static void packages_destroy(fw89_screen *s) {
	struct packages *l = fw89_screen_data(s);
	packages_wait_end(s);
	free(l->p);
	free(l);
}

static const struct fw89_screen_definition packages_def = {.id = "packages",
        .build = packages_build,
        .row_chosen = packages_activate,
        .destroy = packages_destroy};

static void push_packages(fw89_app *app) {
	struct packages *l = calloc(1, sizeof(*l));
	if (l && !fw89_screen_push(app, &packages_def, l))
		free(l);
}

/* --- The list ------------------------------------------------------------------------------- */

struct entry {
	const char *title; /* what the row says */
	const char *name;  /* a package's, or a Java program's path */
	int jar;           /* its number in g.jars, or -1: a package */
	uint16_t icon;
	bool ready;
};

/* Text of the entries that is in no list. */
struct texts {
	struct texts *next;
	size_t used;
	char s[1000];
};

static struct {
	fw89_app *app;
	fw89_screen *screen; /* the list, while it exists */
	struct entry *entries;
	unsigned n, room;
	struct texts *texts;
	struct jars jars;
	bool known;    /* there was a list of the Java programs: before that no row is shown */
	bool listed;   /* the entries are what was there before a store job */
	bool updating; /* this build shows another list of them */
	char focus[FW89_JAVA_PATH_MAX + 1]; /* the name of the entry in focus */
	struct icons *icons;
	uint32_t icons_bg;
	int card; /* its state in the last event */
	/* What the open options are about: the list may change under them. */
	struct {
		bool java;
		char name[48];
		struct java_jar jar;
	} target;
} g;

static void keep_focus(void) {
	unsigned at = g.screen ? fw89_list_focused_row(g.screen) : 0;
	if (at < g.n)
		snprintf(g.focus, sizeof(g.focus), "%s", g.entries[at].name);
}

static int by_label(const void *a, const void *b) {
	const struct entry *x = a, *y = b;
	int d = fw89_name_compare(x->title, y->title);
	return d ? d : strcmp(x->name, y->name);
}

static void clear(void) {
	for (struct texts *t; (t = g.texts) != NULL;) {
		g.texts = t->next;
		free(t);
	}
	g.n = 0;
}

static const char *text(const char *s) {
	size_t len = strlen(s) + 1;
	if (!g.texts || g.texts->used + len > sizeof(g.texts->s)) {
		struct texts *t = malloc(sizeof(*t));
		if (!t || len > sizeof(t->s)) {
			free(t);
			return "";
		}
		t->next = g.texts;
		t->used = 0;
		g.texts = t;
	}
	char *at = memcpy(g.texts->s + g.texts->used, s, len);
	g.texts->used += len;
	return at;
}

static struct entry *add(void) {
	if (g.n == g.room) {
		unsigned room = g.room ? 2 * g.room : 64;
		struct entry *more = realloc(g.entries, room * sizeof(*more));
		if (!more)
			return NULL;
		g.entries = more;
		g.room = room;
	}
	return &g.entries[g.n++];
}

bool java_shares_data(const struct java_jar *jar) {
	char path[FW89_JAVA_PATH_MAX + 1];
	struct java_jar other;
	for (unsigned i = 0; i < g.jars.n; i++) {
		jars_at(&g.jars, i, &other);
		if (!strcasecmp(other.name, jar->name) && strcasecmp(other.path, jar->path))
			return true;
	}
	/* One that runs from another folder, opened in Files. */
	if (!java_running(path, sizeof(path)) || !strcasecmp(path, jar->path) || !strrchr(path, '/'))
		return false;
	const char *file = strrchr(path, '/') + 1;
	size_t n = strlen(jar->name);
	return !strncasecmp(file, jar->name, n) && !strcasecmp(file + n, ".jar");
}

static const char *file_of(const struct entry *e) {
	return strrchr(e->name, '/') + 1;
}

static bool same_file(const struct entry *a, const struct entry *b) {
	size_t n = strlen(file_of(a)) - 4;
	return strlen(file_of(b)) - 4 == n && !strncmp(file_of(a), file_of(b), n);
}

static int by_title(const void *a, const void *b) {
	const struct entry *x = a, *y = b;
	int d = strcmp(x->title, y->title);
	return d ? d : strcmp(file_of(x), file_of(y));
}

/* Two games of one name, for two screen sizes, say: their file names tell them apart, or else
   where they are. */
static void label_jars(struct entry *e, unsigned n) {
	enum {
		FILE_NAME = 1,
		FOLDER = 2
	};
	qsort(e, n, sizeof(*e), by_title);
	uint8_t *say = calloc(n, 1);
	for (unsigned i = 1; say && i < n; i++)
		if (!strcmp(e[i - 1].title, e[i].title)) {
			uint8_t how = same_file(&e[i - 1], &e[i]) ? FILE_NAME | FOLDER : FILE_NAME;
			say[i - 1] |= how;
			say[i] |= how;
		}
	for (unsigned i = 0; say && i < n; i++) {
		char label[JAR_TITLE_MAX], folder[FW89_JAVA_PATH_MAX + 1];
		if (!say[i])
			continue;
		int len = snprintf(
		        label, sizeof(label), "%.*s", (int)strlen(file_of(&e[i])) - 4, file_of(&e[i]));
		if (say[i] & FOLDER) {
			snprintf(folder, sizeof(folder), "%.*s", (int)(file_of(&e[i]) - e[i].name) - 1,
			        e[i].name);
			len += snprintf(label + len, sizeof(label) - (size_t)len, ", ");
			fw89_folder_display(label + len, sizeof(label) - (size_t)len, folder);
		}
		e[i].title = text(label);
	}
	free(say);
}

/* The S68, SP65 and SK65 have the other phones' packages, but no camera. */
static bool listed(const struct fw89_store_item *it) {
	unsigned w, h;
	if (it->kind != FW89_MODULE_UI || it->hidden)
		return false;
	return strcmp(it->name, "camera") ||
	       (strcmp(fw89_device_model(), "S68") && fw89_camera_size(0, &w, &h) != -ENODEV);
}

static void collect(void) {
	struct fw89_store_item it;
	struct entry *e;
	clear();
	for (int i = 0; fw89_store_item(i, &it) == 0; i++) {
		if (!listed(&it) || !(e = add()))
			continue;
		e->name = text(it.name);
		e->title = it.title ? text(it.title) : e->name;
		e->jar = -1;
		e->icon = package_icon(it.icon, it.kind);
		e->ready = it.state == FW89_STORE_READY;
	}
	const unsigned packages = g.n;
	for (unsigned i = 0; i < g.jars.n && (e = add()) != NULL; i++) {
		char name[FW89_JAVA_NAME_MAX + 1];
		const char *title = jars_title(&g.jars, i, name);
		e->name = jars_path(&g.jars, i);
		e->title = title == name ? text(name) : title;
		e->jar = (int)i;
		e->icon = FW89_ICON_COFFEE;
		e->ready = true;
	}
	if (!g.n)
		return;
	label_jars(g.entries + packages, g.n - packages);
	qsort(g.entries, g.n, sizeof(g.entries[0]), by_label);
}

/* The colour under the icons, the theme's raised one, as 0xRRGGBB. */
static uint32_t icons_bg(void) {
	uint16_t c = fw89_theme_color(FW89_COLOR_RAISED_SURFACE);
	uint32_t r = (c >> 11) & 0x1F, gr = (c >> 5) & 0x3F, b = c & 0x1F;
	return (r << 3 | r >> 2) << 16 | (gr << 2 | gr >> 4) << 8 | (b << 3 | b >> 2);
}

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i >= g.n)
		return;
	const struct entry *e = &g.entries[i];
	r->icon = e->icon;
	r->label = e->title;
	r->label_scrolls = true;
	r->icon_as_wide_as_image = true;
	r->dimmed = !(e->ready); /* opening it says why */
	if (e->jar < 0) {
		r->app_id = e->name;
		return;
	}
	struct java_jar jar;
	jars_at(&g.jars, (unsigned)e->jar, &jar);
	icons_row(g.icons, jar.path, jar.stamp, r);
}

static void list_build(fw89_screen *s) {
	const bool job = fw89_store_running();
	bool reading = false;
	keep_focus();
	if (job) {
		packages_wait(s);
		if (!g.listed)
			clear();
	} else {
		if (!g.updating)
			jars_open();
		/* Asked first: once the thread is done, the list is there. */
		const bool coming = !jars_wait(0);
		g.known |= jars_get(&g.jars);
		reading = !g.known && coming;
		if (reading)
			clear();
		else
			collect();
		g.listed = !reading;
	}
	/* Icons decoded over another theme's colour are made again. */
	if (!g.icons || g.icons_bg != icons_bg()) {
		icons_free(g.icons);
		g.icons_bg = icons_bg();
		g.icons = icons_new(g.app, (unsigned)fw89_theme_size(FW89_SIZE_ROW_IMAGE), g.icons_bg);
	}
	icons_set_screen(g.icons, s);
	fw89_screen_set_title(s, fw89_tr("apps.name"));
	if (g.n) {
		fw89_screen_set_list(s, g.n, FW89_ROW_SINGLE, list_row, 0);
		for (unsigned i = 0; g.focus[0] && i < g.n; i++)
			if (!strcmp(g.entries[i].name, g.focus)) {
				fw89_list_keep_focus_on_row(s, i);
				break;
			}
	} else if (job) {
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("store.busy"), NULL);
	} else if (reading) {
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("apps.reading"), NULL);
	} else {
		empty(s);
	}
	fw89_screen_set_softkeys(s, g.n ? fw89_tr("ui.options") : NULL, g.n ? FW89_ICON_CHECK : FW89_ICON_NONE,
	        fw89_tr("ui.back"));
#if FW89_DIAGNOSTICS
	printf("apps: built %u rows, %u Java%s\n", g.n, g.jars.n, reading ? ", reading" : "");
#endif
}

/* Another list of Java programs: its rows come and go around the one in focus. */
static void update(void) {
	if (!g.screen || !jars_newer(&g.jars))
		return;
	g.updating = true;
	fw89_screen_rebuild(g.screen);
	g.updating = false;
}

/* Whether the image has Java, or a stub of its package. */
static bool has_java(void) {
	const struct fw89_app_definition *def;
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && !strcmp(def->id, "j2me"))
			return true;
	return false;
}

static void list_activate(fw89_screen *s, unsigned row) {
	char path[FW89_JAVA_PATH_MAX + 1], why[FW89_STORE_TEXT_SIZE];
	(void)s;
	if (row >= g.n || java_removing())
		return;
	const struct entry *e = &g.entries[row];
	if (e->jar >= 0) {
		snprintf(path, sizeof(path), "%s", e->name);
		if (has_java())
			fw89_app_start("j2me", path);
		else
			fw89_error_show(fw89_tr("files.no_java"));
		return;
	}
	snprintf(path, sizeof(path), "/app/bin/%s", e->name);
	if (fw89_app_start_from_file(path, NULL, why, sizeof(why)) < 0)
		fw89_error_show(why);
}

/* --- Options -------------------------------------------------------------------------------- */

enum { INFO, SETTINGS, UNINSTALL };

static uint8_t choices[3];

static void option_chosen(fw89_screen *s, int index) {
	fw89_app *app = fw89_screen_app(s);
	const struct java_jar *jar = g.target.java ? &g.target.jar : NULL;
	if (index < 0)
		return;
	switch (choices[index]) {
		case INFO:
			if (jar)
				java_show(app, jar);
			else
				package_show(app, g.target.name);
			break;
		case SETTINGS:
			java_options_show(app, jar);
			break;
		default:
			if (jar)
				java_uninstall(s, jar, fw89_screen_rebuild);
			else
				package_uninstall(s, g.target.name, fw89_screen_rebuild);
	}
}

static void options(fw89_screen *s) {
	unsigned at = fw89_list_focused_row(s), n = 0;
	const char *items[3];
	struct fw89_store_item it;
	if (at >= g.n || java_removing())
		return;
	const struct entry *e = &g.entries[at];
	g.target.java = e->jar >= 0;
	if (g.target.java)
		jars_at(&g.jars, (unsigned)e->jar, &g.target.jar);
	else
		snprintf(g.target.name, sizeof(g.target.name), "%s", e->name);
	int i = g.target.java ? -1 : fw89_store_find(g.target.name);
	bool memory = i >= 0 && fw89_store_item(i, &it) == 0 && it.memory;
	choices[n] = INFO;
	items[n++] = fw89_tr("apps.info");
	if (g.target.java && g.target.jar.kind == JAR_MIDLET) {
		choices[n] = SETTINGS;
		items[n++] = fw89_tr("apps.java_options");
	}
	choices[n] = UNINSTALL;
	items[n++] = fw89_tr(memory ? "apps.remove" : "apps.uninstall");
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, option_chosen);
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT || !g.n)
		return false;
	options(s);
	return true;
}

static void list_destroy(fw89_screen *s) {
	(void)s;
	packages_wait_end(s);
	icons_set_screen(g.icons, NULL);
	g.screen = NULL;
}

static const struct fw89_screen_definition list_def = {.id = "apps",
        .key = list_key,
        .build = list_build,
        .row_chosen = list_activate,
        .destroy = list_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static void event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type == FW89_EVENT_LAUNCHABLES) {
		update();
		return;
	}
	if (ev->data.card.state == g.card)
		return;
	g.card = ev->data.card.state;
	icons_again(g.icons);
	if (g.screen)
		fw89_screen_rebuild(g.screen);
}

static int apps_create(fw89_app *app) {
	struct fw89_status st;
	fw89_status_get(&st);
	g.app = app;
	g.card = st.card;
	if (fw89_event_subscribe(app, FW89_EVENT_CARD | FW89_EVENT_LAUNCHABLES, event, NULL) <
	        0)
		return -ENOMEM;
	g.screen = fw89_screen_push(app, &list_def, NULL);
	return g.screen ? 0 : -ENOMEM;
}

static void apps_open(fw89_app *app, const char *arg) {
	if (!strcmp(arg, "manage"))
		push_packages(app);
	else if (!strcmp(arg, "programs"))
		fw89_screen_pop_to(g.screen);
}

static void apps_destroy(fw89_app *app) {
	(void)app;
	java_stop();
	icons_free(g.icons);
	clear();
	free(g.entries);
	jars_put(&g.jars);
	memset(&g, 0, sizeof(g));
}

#ifdef FW89_DIAGNOSTICS
/* Each program's icon decoded again, with the time it took. */
static void time_icons(void) {
	struct jars l = {0};
	uint32_t all = fw89_uptime_ms();
	jars_get(&l);
	for (unsigned i = 0; i < l.n; i++) {
		struct java_jar j;
		uint16_t *px = NULL, w = 0, h = 0;
		jars_at(&l, i, &j);
		uint32_t t0 = fw89_uptime_ms();
		char jad[FW89_JAVA_PATH_MAX + 1];
		jar_jad(j.path, jad, sizeof(jad));
		int err = jar_icon(j.path, jad, (unsigned)fw89_theme_size(FW89_SIZE_ROW_IMAGE), &px, &w, &h);
		printf("apps: icon %s %d %ux%u %lu ms\n", (const char *)j.name, err, (unsigned)w,
		        (unsigned)h, (unsigned long)(fw89_uptime_ms() - t0));
		free(px);
	}
	printf("apps: icons %u in %lu ms\n", l.n, (unsigned long)(fw89_uptime_ms() - all));
	jars_put(&l);
}

/* 0 once nothing went on for QUIET_MS of the UI's time, else 1. It waits for the threads itself, so
   how long they take isn't seen on the UI's clock (a toast stays up): for the walks' "until". */
#define QUIET_MS 100
static int idle(void) {
	static uint32_t since;
	const uint32_t now = fw89_uptime_ms();
	bool busy = !jars_wait(0);
	busy |= !work_rest(10000);
	busy |= !jars_wait(10000);
	update(); /* the host tests have no bus that tells of another list */
	if (icons_busy(g.icons)) {
		busy = true;
		icons_wait(g.icons, 10000);
	}
	if (busy || !since) {
		since = now ? now : 1;
		return 1;
	}
	if (now - since < QUIET_MS)
		return 1;
	since = 0;
	return 0;
}

/* "fw89 apps manage" opens Settings → Apps; "show NAME" a package's information; "wait" until the
   list has its Java programs and their icons so far (up to 10 s each); "idle" is 0 when no thread
   of Apps has anything left; "icons" times them; "dir PATH" takes the Java programs from PATH and
   its folders instead ("" for the usual ones). */
static int apps_command(fw89_app *app, int argc, char *argv[]) {
	if (argc == 1 && !strcmp(argv[0], "manage")) {
		push_packages(app);
	} else if (argc == 2 && !strcmp(argv[0], "show")) {
		package_show(app, argv[1]);
	} else if (argc == 1 && !strcmp(argv[0], "icons")) {
		time_icons();
	} else if (argc == 1 && !strcmp(argv[0], "idle")) {
		return idle();
	} else if (argc == 1 && !strcmp(argv[0], "wait")) {
		bool done = jars_wait(10000);
		update();
		if (!done || (g.icons && !icons_wait(g.icons, 10000))) {
			printf("apps: FAIL wait\n");
			return -1;
		}
	} else if (argc == 2 && !strcmp(argv[0], "dir")) {
		jars_dir(argv[1]);
		clear();
		jars_put(&g.jars);
		g.known = false;
		if (g.screen)
			fw89_screen_rebuild(g.screen);
	} else {
		printf("apps: FAIL usage: manage | show NAME | wait | idle | icons | dir PATH\n");
		return -1;
	}
	printf("apps: OK %s\n", argv[0]);
	return 0;
}
#endif

const struct fw89_app_definition fw89_app_apps = {
        .id = "apps",
        .name = "apps.name",
        .status_line = "apps.status",
        .icon = FW89_ICON_SQUARES_FOUR,
        .create = apps_create,
        .open = apps_open,
        .destroy = apps_destroy,
#ifdef FW89_DIAGNOSTICS
        .console_command = apps_command,
#endif
};
