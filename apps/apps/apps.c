/* SPDX-License-Identifier: MIT */
/*
 * Apps (D111): the installed UI apps but the hidden ones (FW89_HIDDEN), from the menu's key 1, and with "manage" (Settings → Apps)
 * every installed package: name, version, sizes, hot code and RAM in use, state, dependencies,
 * and Uninstall. Rows show the friendly name (FW89_TITLE, English), else the name.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/program.h>
#include <fw89/system/store.h>

#define ROWS_MAX 96

struct list {
	bool manage;
	unsigned n;
	int index[ROWS_MAX]; /* store items shown */
};

static void collect(struct list *l) {
	struct fw89_store_item it;
	l->n = 0;
	for (int i = 0; l->n < ROWS_MAX && fw89_store_item(i, &it) == 0; i++)
		if (l->manage || (it.kind == FW89_MODULE_UI && !it.hidden))
			l->index[l->n++] = i;
}

static const char *kind_key(int kind) {
	switch (kind) {
		case FW89_MODULE_CONSOLE:
			return "apps.kind_program";
		case FW89_MODULE_UI:
			return "apps.kind_app";
		case FW89_MODULE_LIBRARY:
			return "apps.kind_library";
		default:
			return "apps.kind_files";
	}
}

static const char *state_text(const struct fw89_store_item *it, char *buf, size_t len) {
	static const char *const keys[] = {
	        "apps.ready", "apps.waiting", "apps.rebuild", "apps.stale"};
	const char *label = fw89_tr(keys[it->state & 3]);
	bool named = (it->state == FW89_STORE_WAITING || it->state == FW89_STORE_REBUILD) && *it->missing;
	snprintf(buf, len, "%s%s%s", label, named ? " " : "", named ? it->missing : "");
	return buf;
}

/* --- Details ---------------------------------------------------------------------------------- */

#define DETAIL_ROWS 12

struct detail {
	char name[48];
	char title[96];  /* the friendly name, "" for none */
	char bundle[48]; /* its package's name */
	char target[56]; /* what Uninstall removes: "NAME.elf", "NAME.so" or "BUNDLE.pkg89" */
	int kind;
	unsigned n;
	const char *label[DETAIL_ROWS];
	char value[DETAIL_ROWS][96];
	bool memory; /* run from its file, not installed */
};

static void add(struct detail *d, const char *label, const char *value) {
	if (d->n < DETAIL_ROWS) {
		d->label[d->n] = label;
		snprintf(d->value[d->n++], sizeof(d->value[0]), "%s", value);
	}
}

static void fill(struct detail *d) {
	struct fw89_store_item it;
	char buf[96], size[24];
	int i = fw89_store_find(d->name);
	d->n = 0;
	if (i < 0 || fw89_store_item(i, &it)) {
		/* A bundle's files are not found by name: look among them. */
		for (i = 0; fw89_store_item(i, &it) == 0; i++)
			if (it.kind == FW89_STORE_FILES && !strcmp(it.name, d->name))
				break;
		if (fw89_store_item(i, &it))
			return;
	}
	d->kind = it.kind;
	snprintf(d->bundle, sizeof(d->bundle), "%s", it.bundle);
	snprintf(d->title, sizeof(d->title), "%s", it.title ? it.title : "");
	if (it.title)
		add(d, "apps.id", it.name);
	if (it.kind != FW89_STORE_FILES)
		add(d, "apps.version", it.version);
	add(d, "apps.kind", fw89_tr(kind_key(it.kind)));
	add(d, "apps.state", state_text(&it, buf, sizeof(buf)));
	if (strcmp(it.bundle, it.name))
		add(d, "apps.bundle", it.bundle);
	fw89_format_size(size, sizeof(size), it.size);
	add(d, "apps.size", size);
	if (it.kind == FW89_STORE_FILES) {
		snprintf(buf, sizeof(buf), "%u", it.files);
		add(d, "apps.files", buf);
	} else {
		fw89_format_size(size, sizeof(size), it.code_size);
		add(d, "apps.code", size);
		fw89_format_size(size, sizeof(size), it.hot_size);
		add(d, "apps.hot", size);
		fw89_format_size(size, sizeof(size), it.data_size);
		snprintf(buf, sizeof(buf), "%s%s", size, it.open ? fw89_tr("apps.in_use") : "");
		add(d, "apps.ram", buf);
	}
	char provider[48], min[16];
	for (unsigned k = 0; fw89_store_requires(i, k, provider, sizeof(provider), min, sizeof(min));
	        k++) {
		snprintf(buf, sizeof(buf), "%s %s %s", provider, *min ? ">=" : "", min);
		add(d, "apps.requires", buf);
	}
	d->memory = it.memory;
	if (it.memory)
		add(d, "apps.where", fw89_tr("apps.memory_only"));
	if (it.flasher_only)
		add(d, "apps.where", fw89_tr("apps.flasher_only"));
}

static void detail_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct detail *d = fw89_screen_ctx(s);
	r->label = fw89_tr(d->label[i]);
	r->sub = d->value[i];
}

static void detail_build(fw89_screen *s) {
	struct detail *d = fw89_screen_ctx(s);
	fill(d);
	fw89_title(s, d->title[0] ? d->title : d->name);
	fw89_list(s, d->n, FW89_ROW_DOUBLE, detail_row, 0);
	fw89_softkeys(s, fw89_tr(d->memory ? "apps.remove" : "apps.uninstall"), FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static void uninstalled(fw89_screen *s, int ret, const char *why) {
	if (ret) {
		fw89_error(why);
		return;
	}
	fw89_toast(why, FW89_ICON_TRASH);
	fw89_screen_pop(s);
}

static void uninstall_done(fw89_screen *s, bool left) {
	const char *target = ((struct detail *)fw89_screen_ctx(s))->target;
	char list[4];
	if (left)
		fw89_store_run(s,
		        fw89_store_users(target, list, sizeof(list)) ? FW89_STORE_JOB_UNINSTALL_USERS
		                                                     : FW89_STORE_JOB_UNINSTALL,
		        target, uninstalled);
}

static void ask_uninstall(fw89_screen *s) {
	struct detail *d = fw89_screen_ctx(s);
	char text[600], title[96];
	if (fw89_store_title(d->target, title, sizeof(title)))
		snprintf(title, sizeof(title), "%s", d->target);
	unsigned users = fw89_store_uninstall_text(d->target, text, sizeof(text));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_TONE_DANGER,
	        .title = fw89_tr(d->memory ? "apps.remove_title" : "files.uninstall_title"),
	        .name = title,
	        .text = text,
	        .left = fw89_tr(users       ? "store.uninstall_all"
	                        : d->memory ? "apps.remove"
	                                    : "apps.uninstall"),
	        .right = fw89_tr("ui.cancel"),
	        .done = uninstall_done};
	fw89_dialog_show(s, &dlg);
}

static void scope_chosen(fw89_screen *s, int index) {
	struct detail *d = fw89_screen_ctx(s);
	if (index < 0)
		return;
	if (index == 0)
		snprintf(d->target, sizeof(d->target), "%s%s", d->name,
		        d->kind == FW89_MODULE_LIBRARY ? ".so" : ".elf");
	else
		snprintf(d->target, sizeof(d->target), "%s.pkg89", d->bundle);
	ask_uninstall(s);
}

/* Uninstall removes the whole package; a module of a package with another name may go alone. */
static bool detail_key(fw89_screen *s, const struct fw89_key *k) {
	struct detail *d = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	if (d->bundle[0] && strcmp(d->bundle, d->name)) {
		const char *items[] = {fw89_tr("apps.uninstall_module"), fw89_tr("apps.uninstall_package")};
		fw89_sheet(s, fw89_tr("apps.uninstall"), items, 2, 0, scope_chosen);
		return true;
	}
	snprintf(d->target, sizeof(d->target), "%s.pkg89", d->bundle[0] ? d->bundle : d->name);
	ask_uninstall(s);
	return true;
}

static void detail_destroy(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def detail_def = {
        .id = "package", .build = detail_build, .key = detail_key, .destroy = detail_destroy};

static void push_detail(fw89_app *app, const char *name) {
	struct detail *d = calloc(1, sizeof(*d));
	if (!d)
		return;
	snprintf(d->name, sizeof(d->name), "%s", name);
	if (!fw89_screen_push(app, &detail_def, d))
		free(d);
}

/* --- The lists -------------------------------------------------------------------------------- */

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct list *l = fw89_screen_ctx(s);
	static char sub[96];
	struct fw89_store_item it;
	if (fw89_store_item(l->index[i], &it))
		return;
	r->icon = it.icon != FW89_ICON_NONE        ? it.icon
	        : it.kind == FW89_MODULE_UI        ? FW89_ICON_SQUARES_FOUR
	        : it.kind == FW89_MODULE_CONSOLE   ? FW89_ICON_CARET_RIGHT
	        : it.kind == FW89_MODULE_LIBRARY   ? FW89_ICON_CARDS
	                                           : FW89_ICON_FOLDER_SIMPLE;
	r->app = it.name;
	r->label = it.title ? it.title : it.name;
	if (!l->manage) {
		r->flags = it.state == FW89_STORE_READY ? 0 : FW89_ROW_DIM; /* opening it says why */
		return;
	}
	if (it.state != FW89_STORE_READY) {
		r->sub = state_text(&it, sub, sizeof(sub));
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

static void list_build(fw89_screen *s) {
	struct list *l = fw89_screen_ctx(s);
	collect(l);
	fw89_title(s, fw89_tr(l->manage ? "settings.apps" : "apps.name"));
	if (!l->n) {
		fw89_empty(s, FW89_ICON_SQUARES_FOUR,
		        fw89_tr(fw89_store_available() ? "apps.none" : "store.no_area"),
		        fw89_tr(fw89_store_available() ? "apps.none_hint" : "apps.none_hint_ram"));
	} else {
		fw89_list(s, l->n, l->manage ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE, list_row, 0);
	}
	const char *left = NULL;
#ifdef FW89_MARKET
	if (!l->manage)
		left = fw89_tr("market.name");
#endif
	fw89_softkeys(s, left, l->n ? FW89_ICON_CHECK : FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void list_activate(fw89_screen *s, unsigned row) {
	struct list *l = fw89_screen_ctx(s);
	struct fw89_store_item it;
	char path[64], why[160];
	if (row >= l->n || fw89_store_item(l->index[row], &it))
		return;
	if (l->manage) {
		push_detail(fw89_screen_app(s), it.name);
		return;
	}
	snprintf(path, sizeof(path), "/app/bin/%s", it.name);
	if (fw89_app_start_file(path, NULL, why, sizeof(why)) < 0)
		fw89_error(why);
}

static void list_destroy(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}

static bool list_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
#ifdef FW89_MARKET
	if (k->type == FW89_KEY_PRESS && k->role == FW89_ROLE_SOFT_LEFT) {
		fw89_app_start("market", NULL);
		return true;
	}
#else
	(void)k;
#endif
	return false;
}

static const struct fw89_screen_def list_def = {.id = "apps",
        .key = list_key,
        .build = list_build,
        .activate = list_activate,
        .destroy = list_destroy};

static const struct fw89_screen_def manage_def = {.id = "packages",
        .build = list_build,
        .activate = list_activate,
        .destroy = list_destroy};

static int push_list(fw89_app *app, bool manage) {
	struct list *l = calloc(1, sizeof(*l));
	if (!l)
		return -ENOMEM;
	l->manage = manage;
	if (!fw89_screen_push(app, manage ? &manage_def : &list_def, l)) {
		free(l);
		return -ENOMEM;
	}
	return 0;
}

static int apps_create(fw89_app *app) {
	return push_list(app, false);
}

static void apps_open(fw89_app *app, const char *arg) {
	if (arg && !strcmp(arg, "manage"))
		push_list(app, true);
}

#ifdef FW89_DEBUG
/* "fw89 apps manage" opens Settings → Apps; "fw89 apps show NAME" a package's details. */
static int apps_command(fw89_app *app, int argc, char *argv[]) {
	if (argc == 1 && !strcmp(argv[0], "manage")) {
		push_list(app, true);
	} else if (argc == 2 && !strcmp(argv[0], "show")) {
		push_detail(app, argv[1]);
	} else {
		printf("apps: FAIL usage: manage | show NAME\n");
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
#ifdef FW89_DEBUG
        .command = apps_command,
#endif
};
