/* SPDX-License-Identifier: MIT */
/*
 * Apps (D111): the installed UI apps but the hidden ones (FW89_HIDDEN) and the Java programs of
 * the phone and the card, by name, from the menu's key 7; and with "manage" (Settings → Apps)
 * every installed package: name, version, sizes, hot code and RAM in use, state, dependencies,
 * and Uninstall. Rows show the friendly name (FW89_TITLE, English), else the name.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fw89/program.h>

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
	r->sub = shown->value[i];
	r->flags = FW89_ROW_DATA2;
}

void detail_list(fw89_screen *s, struct detail *d) {
	shown = d;
	fw89_list(s, d->n, FW89_ROW_DOUBLE, detail_row, 0);
}

/* --- The packages (Settings → Apps) --------------------------------------------------------- */

#define ROWS_MAX 96

struct packages {
	unsigned n;
	int index[ROWS_MAX]; /* store items shown */
};

static uint16_t package_icon(const struct fw89_store_item *it) {
	return it->icon != FW89_ICON_NONE        ? it->icon
	       : it->kind == FW89_MODULE_UI      ? FW89_ICON_SQUARES_FOUR
	       : it->kind == FW89_MODULE_CONSOLE ? FW89_ICON_CARET_RIGHT
	       : it->kind == FW89_MODULE_LIBRARY ? FW89_ICON_CARDS
	                                         : FW89_ICON_FOLDER_SIMPLE;
}

static void packages_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct packages *l = fw89_screen_ctx(s);
	static char sub[96];
	struct fw89_store_item it;
	if (fw89_store_item(l->index[i], &it))
		return;
	r->icon = package_icon(&it);
	r->app = it.name;
	r->label = it.title ? it.title : it.name;
	if (it.state != FW89_STORE_READY) {
		r->sub = package_state(&it, sub, sizeof(sub));
	} else {
		char size[24];
		fw89_format_size(size, sizeof(size), it.size);
		snprintf(sub, sizeof(sub), "%s · %s",
		        it.kind == FW89_STORE_FILES ? fw89_tr("apps.kind_files")
		        : it.memory                 ? fw89_tr("apps.in_memory")
		                                    : it.version,
		        size);
		r->sub = sub;
	}
}

static void empty(fw89_screen *s) {
	bool area = fw89_store_available();
	fw89_empty(s, FW89_ICON_SQUARES_FOUR, fw89_tr(area ? "apps.none" : "store.no_area"),
	        fw89_tr(area ? "apps.none_hint" : "apps.none_hint_ram"));
}

static void packages_build(fw89_screen *s) {
	struct packages *l = fw89_screen_ctx(s);
	struct fw89_store_item it;
	l->n = 0;
	for (int i = 0; l->n < ROWS_MAX && fw89_store_item(i, &it) == 0; i++)
		l->index[l->n++] = i;
	fw89_title(s, fw89_tr("settings.apps"));
	if (l->n)
		fw89_list(s, l->n, FW89_ROW_DOUBLE, packages_row, 0);
	else
		empty(s);
	fw89_softkeys(s, NULL, l->n ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void packages_activate(fw89_screen *s, unsigned row) {
	struct packages *l = fw89_screen_ctx(s);
	struct fw89_store_item it;
	if (row < l->n && fw89_store_item(l->index[row], &it) == 0)
		package_show(fw89_screen_app(s), it.name);
}

static void packages_destroy(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def packages_def = {.id = "packages",
        .build = packages_build,
        .activate = packages_activate,
        .destroy = packages_destroy};

static void push_packages(fw89_app *app) {
	struct packages *l = calloc(1, sizeof(*l));
	if (l && !fw89_screen_push(app, &packages_def, l))
		free(l);
}

/* --- The list ------------------------------------------------------------------------------- */

struct entry {
	const struct java_jar *jar; /* a Java program (in g.jars), or NULL: a package */
	char name[48];              /* the package's */
	char title[JAR_TITLE_MAX];  /* the package's, or the jar's title or file name */
	uint16_t icon;
	bool ready;
};

static struct {
	fw89_app *app;
	fw89_screen *screen; /* the list, while it exists */
	struct entry *entries;
	unsigned n;
	struct java_jar *jars; /* as of the last scan */
	unsigned njars;
	struct work *scan;
	bool scanned; /* one has ended: before that, an empty list says nothing */
	bool from_scan; /* this build shows a scan's result */
	bool moved; /* a key was pressed: the focus stays on its program from now on */
	char focus[FW89_JAVA_PATH_MAX + 1]; /* that program, key_of() */
	struct icons *icons;
	uint32_t icons_bg;
	int card; /* its state in the last event */
	char dir[FW89_JAVA_PATH_MAX + 1]; /* "fw89 apps dir": the jars from here instead */
	/* What the open options are about: a scan may change the list under them. */
	struct entry target;
	struct java_jar target_jar;
} g;

struct scan {
	char dir[FW89_JAVA_PATH_MAX + 1];
	bool card;
	struct java_jar *jars;
	int n;
};

static const char *label(const struct entry *e) {
	return e->title;
}

static const char *key_of(const struct entry *e) {
	return e->jar ? e->jar->path : e->name;
}

static void keep_focus(void) {
	unsigned at = g.screen ? fw89_list_focus(g.screen) : 0;
	if (g.moved && at < g.n)
		snprintf(g.focus, sizeof(g.focus), "%s", key_of(&g.entries[at]));
}

static int by_label(const void *a, const void *b) {
	const struct entry *x = a, *y = b;
	int d = fw89_collate(label(x), label(y));
	return d ? d : strcmp(key_of(x), key_of(y));
}

static int by_path(const void *a, const void *b) {
	return strcmp(((const struct java_jar *)a)->path, ((const struct java_jar *)b)->path);
}

static void scan_run(void *arg, const atomic_bool *dropped) {
	struct scan *c = arg;
	c->n = jars_scan(c->dir, c->card, dropped, &c->jars);
	if (c->n > 0)
		qsort(c->jars, (size_t)c->n, sizeof(c->jars[0]), by_path);
}

static void scan_done(void *arg) {
	struct scan *c = arg;
	g.scan = NULL;
	bool same = c->n < 0 || ((unsigned)c->n == g.njars &&
	                                (!c->n || !memcmp(c->jars, g.jars, g.njars * sizeof(g.jars[0]))));
	if (same && g.scanned)
		return;
	g.scanned = true;
	if (!same) {
		/* The entries point into the old jars, and a list that is covered isn't built again
		   until it is back in front. */
		keep_focus();
		g.n = 0;
		struct java_jar *old = g.jars;
		g.jars = c->jars;
		g.njars = (unsigned)c->n;
		c->jars = old;
	}
	g.from_scan = true;
	if (g.screen)
		fw89_screen_rebuild(g.screen);
	g.from_scan = false;
}

static void scan_release(void *arg) {
	struct scan *c = arg;
	free(c->jars);
	free(c);
}

static const struct work_def scan_def = {
        .run = scan_run, .done = scan_done, .release = scan_release};

static void rescan(void) {
	struct fw89_status st;
	work_drop(g.scan);
	g.scan = NULL;
	struct scan *c = calloc(1, sizeof(*c));
	if (!c)
		return;
	strcpy(c->dir, g.dir);
	fw89_status_get(&st);
	c->card = st.card == FW89_CARD_MOUNTED;
	g.scan = work_start(g.app, &scan_def, c);
	if (!g.scan)
		free(c);
}

bool java_shares_data(const struct java_jar *jar) {
	char path[FW89_JAVA_PATH_MAX + 1];
	for (unsigned i = 0; i < g.njars; i++)
		if (!strcasecmp(g.jars[i].name, jar->name) && strcasecmp(g.jars[i].path, jar->path))
			return true;
	/* One that runs from another folder, opened in Files. */
	if (!java_running(path, sizeof(path)) || !strcasecmp(path, jar->path) || !strrchr(path, '/'))
		return false;
	const char *file = strrchr(path, '/') + 1;
	size_t n = strlen(jar->name);
	return !strncasecmp(file, jar->name, n) && !strcasecmp(file + n, ".jar");
}

void java_gone(const char *path) {
	for (unsigned i = 0; i < g.njars; i++) {
		if (strcmp(g.jars[i].path, path))
			continue;
		g.n = 0; /* the entries point into the jars */
		g.focus[0] = 0;
		g.njars--;
		memmove(&g.jars[i], &g.jars[i + 1], (g.njars - i) * sizeof(g.jars[0]));
		return;
	}
}

/* Two games of one name, for two screen sizes, say: their file names tell them apart, or else
   where they are. */
static void jar_label(unsigned i, char *out, size_t len) {
	const struct java_jar *j = &g.jars[i];
	bool title = false, file = false;
	for (unsigned k = 0; k < g.njars; k++) {
		if (k == i || strcmp(g.jars[k].title, j->title))
			continue;
		title = true;
		file |= !strcmp(g.jars[k].name, j->name);
	}
	if (file) {
		char folder[FW89_JAVA_PATH_MAX + 1];
		snprintf(folder, sizeof(folder), "%s", j->path);
		*strrchr(folder, '/') = 0;
		int n = snprintf(out, len, "%s, ", j->name);
		fw89_folder_display(out + n, len - (size_t)n, folder);
	} else {
		snprintf(out, len, "%s", title ? j->name : j->title);
	}
}

/* The S68 has the S75's packages, but no camera. */
static bool listed(const struct fw89_store_item *it) {
	struct fw89_device d;
	if (it->kind != FW89_MODULE_UI || it->hidden)
		return false;
	fw89_device_info(&d);
	return strcmp(it->name, "camera") || strcmp(d.model, "S68");
}

static void collect(void) {
	struct fw89_store_item it;
	unsigned n = 0;
	free(g.entries);
	g.n = 0;
	for (int i = 0; fw89_store_item(i, &it) == 0; i++)
		n += listed(&it);
	g.entries = calloc(n + g.njars + 1, sizeof(g.entries[0]));
	if (!g.entries)
		return;
	for (int i = 0; g.n < n && fw89_store_item(i, &it) == 0; i++) {
		if (!listed(&it))
			continue;
		struct entry *e = &g.entries[g.n++];
		snprintf(e->name, sizeof(e->name), "%s", it.name);
		snprintf(e->title, sizeof(e->title), "%s", it.title ? it.title : it.name);
		e->icon = package_icon(&it);
		e->ready = it.state == FW89_STORE_READY;
	}
	for (unsigned i = 0; i < g.njars; i++) {
		struct entry *e = &g.entries[g.n++];
		e->jar = &g.jars[i];
		jar_label(i, e->title, sizeof(e->title));
		e->icon = FW89_ICON_COFFEE;
		e->ready = true;
	}
	qsort(g.entries, g.n, sizeof(g.entries[0]), by_label);
}

/* The colour under the icons, the theme's raised one, as 0xRRGGBB. */
static uint32_t icons_bg(void) {
	uint16_t c = fw89_rgb565(FW89_C_RAISED);
	uint32_t r = (c >> 11) & 0x1F, gr = (c >> 5) & 0x3F, b = c & 0x1F;
	return (r << 3 | r >> 2) << 16 | (gr << 2 | gr >> 4) << 8 | (b << 3 | b >> 2);
}

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i >= g.n)
		return;
	const struct entry *e = &g.entries[i];
	r->icon = e->icon;
	r->label = label(e);
	r->flags = FW89_ROW_DATA | FW89_ROW_IMAGE | (e->ready ? 0 : FW89_ROW_DIM); /* opening it says why */
	if (!e->jar) {
		r->app = e->name;
		return;
	}
	char jad[FW89_JAVA_PATH_MAX + 1];
	jar_jad(e->jar->path, jad, sizeof(jad));
	icons_row(g.icons, e->jar->path, jad, r);
}

static void list_build(fw89_screen *s) {
	keep_focus();
	collect();
	if (!g.from_scan)
		rescan();
	/* Icons decoded over another theme's colour are made again. */
	if (!g.icons || g.icons_bg != icons_bg()) {
		icons_free(g.icons);
		g.icons_bg = icons_bg();
		g.icons = icons_new(g.app, (unsigned)fw89_ui_size(FW89_SIZE_ROW_IMAGE), g.icons_bg);
	}
	icons_set_screen(g.icons, s);
	fw89_title(s, fw89_tr("apps.name"));
	if (g.n) {
		fw89_list(s, g.n, FW89_ROW_SINGLE, list_row, 0);
		for (unsigned i = 0; g.focus[0] && i < g.n; i++)
			if (!strcmp(key_of(&g.entries[i]), g.focus))
				fw89_list_set_focus(s, i);
	} else if (g.scan && !g.scanned) {
		fw89_empty(s, FW89_ICON_SQUARES_FOUR, fw89_tr("apps.reading"), NULL);
	} else {
		empty(s);
	}
	fw89_softkeys(s, g.n ? fw89_tr("ui.options") : NULL, g.n ? FW89_ICON_CHECK : FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

/* Whether the image has Java, or a stub of its package. */
static bool has_java(void) {
	const struct fw89_app_def *def;
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && !strcmp(def->id, "j2me"))
			return true;
	return false;
}

static void list_activate(fw89_screen *s, unsigned row) {
	char path[64], why[160];
	(void)s;
	g.moved = true;
	if (row >= g.n || java_removing())
		return;
	const struct entry *e = &g.entries[row];
	if (e->jar) {
		if (has_java())
			fw89_app_start("j2me", e->jar->path);
		else
			fw89_error(fw89_tr("files.no_java"));
		return;
	}
	snprintf(path, sizeof(path), "/app/bin/%s", e->name);
	if (fw89_app_start_file(path, NULL, why, sizeof(why)) < 0)
		fw89_error(why);
}

/* --- Options -------------------------------------------------------------------------------- */

enum { INFO, SETTINGS, UNINSTALL };

static uint8_t choices[3];

static void option_chosen(fw89_screen *s, int index) {
	fw89_app *app = fw89_screen_app(s);
	const struct java_jar *jar = g.target.jar;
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
	unsigned at = fw89_list_focus(s), n = 0;
	const char *items[3];
	struct fw89_store_item it;
	if (at >= g.n || java_removing())
		return;
	g.target = g.entries[at];
	if (g.target.jar) {
		g.target_jar = *g.target.jar;
		g.target.jar = &g.target_jar;
	}
	int i = g.target.jar ? -1 : fw89_store_find(g.target.name);
	bool memory = i >= 0 && fw89_store_item(i, &it) == 0 && it.memory;
	choices[n] = INFO;
	items[n++] = fw89_tr("apps.info");
	if (g.target.jar && g.target.jar->kind == JAR_MIDLET) {
		choices[n] = SETTINGS;
		items[n++] = fw89_tr("apps.java_options");
	}
	choices[n] = UNINSTALL;
	items[n++] = fw89_tr(memory ? "apps.remove" : "apps.uninstall");
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, option_chosen);
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	g.moved |= k->type == FW89_KEY_PRESS;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT || !g.n)
		return false;
	options(s);
	return true;
}

static void list_destroy(fw89_screen *s) {
	(void)s;
	icons_set_screen(g.icons, NULL);
	g.screen = NULL;
}

static const struct fw89_screen_def list_def = {.id = "apps",
        .key = list_key,
        .build = list_build,
        .activate = list_activate,
        .destroy = list_destroy};

/* --- The app -------------------------------------------------------------------------------- */

static void event(const struct fw89_event *ev, void *ctx) {
	(void)ctx;
	if (ev->u.card.state == g.card)
		return;
	g.card = ev->u.card.state;
	/* Another card may have other games at the same paths. */
	icons_free(g.icons);
	g.icons = NULL;
	if (g.screen)
		fw89_screen_rebuild(g.screen);
}

static int apps_create(fw89_app *app) {
	struct fw89_status st;
	fw89_status_get(&st);
	g.app = app;
	g.card = st.card;
	if (fw89_subscribe(app, FW89_EV_MASK(FW89_EV_CARD), event, NULL) < 0)
		return -ENOMEM;
	g.screen = fw89_screen_push(app, &list_def, NULL);
	return g.screen ? 0 : -ENOMEM;
}

static void apps_open(fw89_app *app, const char *arg) {
	if (!strcmp(arg, "manage"))
		push_packages(app);
}

static void apps_destroy(fw89_app *app) {
	(void)app;
	java_stop();
	work_drop(g.scan);
	icons_free(g.icons);
	free(g.entries);
	free(g.jars);
	memset(&g, 0, sizeof(g));
}

#ifdef FW89_DEBUG
/* Each program's icon decoded again, with the time it took. */
static void time_icons(void) {
	struct java_jar *jars;
	int n = jars_scan(g.dir, false, NULL, &jars);
	uint32_t all = fw89_ms();
	for (int i = 0; i < n; i++) {
		char jad[FW89_JAVA_PATH_MAX + 1];
		uint16_t *px = NULL, w = 0, h = 0;
		jar_jad(jars[i].path, jad, sizeof(jad));
		uint32_t t0 = fw89_ms();
		int err = jar_icon(jars[i].path, jad, (unsigned)fw89_ui_size(FW89_SIZE_ROW_IMAGE), icons_bg(),
		        &px, &w, &h);
		printf("apps: icon %s %d %ux%u %lu ms\n", (const char *)jars[i].name, err, (unsigned)w,
		        (unsigned)h, (unsigned long)(fw89_ms() - t0));
		free(px);
	}
	printf("apps: icons %d in %lu ms\n", n, (unsigned long)(fw89_ms() - all));
	free(jars);
}

/* "fw89 apps manage" opens Settings → Apps; "show NAME" a package's information; "wait" until the
   list has its Java programs and their icons so far (up to 10 s each); "icons" times them; "dir
   PATH" takes the Java programs from PATH and its folders instead ("" for the usual ones). */
static int apps_command(fw89_app *app, int argc, char *argv[]) {
	if (argc == 1 && !strcmp(argv[0], "manage")) {
		push_packages(app);
	} else if (argc == 2 && !strcmp(argv[0], "show")) {
		package_show(app, argv[1]);
	} else if (argc == 1 && !strcmp(argv[0], "icons")) {
		time_icons();
	} else if (argc == 1 && !strcmp(argv[0], "wait")) {
		if (!work_wait(g.scan, 10000) || (g.icons && !icons_wait(g.icons, 10000))) {
			printf("apps: FAIL wait\n");
			return -1;
		}
	} else if (argc == 2 && !strcmp(argv[0], "dir")) {
		snprintf(g.dir, sizeof(g.dir), "%s", argv[1]);
		if (g.screen)
			fw89_screen_rebuild(g.screen);
	} else {
		printf("apps: FAIL usage: manage | show NAME | wait | icons | dir PATH\n");
		return -1;
	}
	printf("apps: OK %s\n", argv[0]);
	return 0;
}
#endif

const struct fw89_app_def fw89_app_apps = {
        .id = "apps",
        .name = "apps.name",
        .status = "apps.status",
        .icon = FW89_ICON_SQUARES_FOUR,
        .create = apps_create,
        .open = apps_open,
        .destroy = apps_destroy,
#ifdef FW89_DEBUG
        .command = apps_command,
#endif
};
