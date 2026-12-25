/* SPDX-License-Identifier: MIT */
/* An installed package of FW89's: its information screen and Uninstall (D111). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/program.h>

#include "apps.h"

struct package {
	char name[48];
	char title[96];  /* the friendly name, "" for none */
	char bundle[48]; /* its package's name */
	int kind;
	bool memory; /* run from its file, not installed */
	struct detail rows;
};

/* The uninstall that is being asked for or runs. */
static struct {
	struct package p;
	char target[56]; /* "NAME.elf", "NAME.so" or "BUNDLE.pkg89" */
	gone_fn gone;
} g;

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

const char *package_state(const struct fw89_store_item *it, char *buf, size_t len) {
	static const char *const keys[] = {
	        "apps.ready", "apps.waiting", "apps.rebuild", "apps.stale"};
	const char *label = fw89_tr(keys[it->state & 3]);
	bool named = (it->state == FW89_STORE_WAITING || it->state == FW89_STORE_REBUILD) && *it->missing;
	snprintf(buf, len, "%s%s%s", label, named ? " " : "", named ? it->missing : "");
	return buf;
}

/* --- Uninstall ------------------------------------------------------------------------------ */

static void fill(struct package *p) {
	struct fw89_store_item it;
	char buf[96], size[24];
	int i = fw89_store_find(p->name);
	p->rows.n = 0;
	if (i < 0 || fw89_store_item(i, &it)) {
		/* A bundle's files are not found by name: look among them. */
		for (i = 0; fw89_store_item(i, &it) == 0; i++)
			if (it.kind == FW89_STORE_FILES && !strcmp(it.name, p->name))
				break;
		if (fw89_store_item(i, &it))
			return;
	}
	p->kind = it.kind;
	snprintf(p->bundle, sizeof(p->bundle), "%s", it.bundle);
	snprintf(p->title, sizeof(p->title), "%s", it.title ? it.title : "");
	if (it.title)
		detail_add(&p->rows, "apps.id", it.name);
	if (it.kind != FW89_STORE_FILES)
		detail_add(&p->rows, "apps.version", it.version);
	detail_add(&p->rows, "apps.kind", fw89_tr(kind_key(it.kind)));
	detail_add(&p->rows, "apps.state", package_state(&it, buf, sizeof(buf)));
	if (strcmp(it.bundle, it.name))
		detail_add(&p->rows, "apps.bundle", it.bundle);
	fw89_format_size(size, sizeof(size), it.size);
	detail_add(&p->rows, "apps.size", size);
	if (it.kind == FW89_STORE_FILES) {
		snprintf(buf, sizeof(buf), "%u", it.files);
		detail_add(&p->rows, "apps.files", buf);
	} else {
		fw89_format_size(size, sizeof(size), it.code_size);
		detail_add(&p->rows, "apps.code", size);
		fw89_format_size(size, sizeof(size), it.hot_size);
		detail_add(&p->rows, "apps.hot", size);
		fw89_format_size(size, sizeof(size), it.data_size);
		snprintf(buf, sizeof(buf), "%s%s", size, it.open ? fw89_tr("apps.in_use") : "");
		detail_add(&p->rows, "apps.ram", buf);
	}
	char provider[48], min[16];
	for (unsigned k = 0; fw89_store_requires(i, k, provider, sizeof(provider), min, sizeof(min));
	        k++) {
		snprintf(buf, sizeof(buf), "%s %s %s", provider, *min ? ">=" : "", min);
		detail_add(&p->rows, "apps.requires", buf);
	}
	p->memory = it.memory;
	if (it.memory)
		detail_add(&p->rows, "apps.where", fw89_tr("apps.memory_only"));
	if (it.flasher_only)
		detail_add(&p->rows, "apps.where", fw89_tr("apps.flasher_only"));
}

static void uninstalled(fw89_screen *s, int ret, const char *why) {
	if (ret) {
		fw89_error(why);
		return;
	}
	fw89_toast(why, FW89_ICON_TRASH);
	g.gone(s);
}

static void uninstall_done(fw89_screen *s, bool left) {
	char list[4];
	if (left)
		fw89_store_run(s,
		        fw89_store_users(g.target, list, sizeof(list)) ? FW89_STORE_JOB_UNINSTALL_USERS
		                                                       : FW89_STORE_JOB_UNINSTALL,
		        g.target, uninstalled);
}

static void ask(fw89_screen *s) {
	char text[600], title[96];
	if (fw89_store_title(g.target, title, sizeof(title)))
		snprintf(title, sizeof(title), "%s", g.target);
	unsigned users = fw89_store_uninstall_text(g.target, text, sizeof(text));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_TONE_DANGER,
	        .title = fw89_tr(g.p.memory ? "apps.remove_title" : "files.uninstall_title"),
	        .name = title,
	        .text = text,
	        .left = fw89_tr(users        ? "store.uninstall_all"
	                        : g.p.memory ? "apps.remove"
	                                     : "apps.uninstall"),
	        .right = fw89_tr("ui.cancel"),
	        .done = uninstall_done};
	fw89_dialog_show(s, &dlg);
}

static void scope_chosen(fw89_screen *s, int index) {
	if (index < 0)
		return;
	if (index == 0)
		snprintf(g.target, sizeof(g.target), "%s%s", g.p.name,
		        g.p.kind == FW89_MODULE_LIBRARY ? ".so" : ".elf");
	else
		snprintf(g.target, sizeof(g.target), "%s.pkg89", g.p.bundle);
	ask(s);
}

/* Uninstall removes the whole package; a module of a package with another name may go alone. */
void package_uninstall(fw89_screen *s, const char *name, gone_fn gone) {
	memset(&g.p, 0, sizeof(g.p));
	snprintf(g.p.name, sizeof(g.p.name), "%s", name);
	fill(&g.p);
	g.gone = gone;
	if (g.p.bundle[0] && strcmp(g.p.bundle, g.p.name)) {
		const char *items[] = {fw89_tr("apps.uninstall_module"), fw89_tr("apps.uninstall_package")};
		fw89_sheet(s, fw89_tr("apps.uninstall"), items, 2, 0, scope_chosen);
		return;
	}
	snprintf(g.target, sizeof(g.target), "%s.pkg89", g.p.bundle[0] ? g.p.bundle : g.p.name);
	ask(s);
}

/* --- Information ---------------------------------------------------------------------------- */

static void info_build(fw89_screen *s) {
	struct package *p = fw89_screen_ctx(s);
	fill(p);
	fw89_title(s, p->title[0] ? p->title : p->name);
	detail_list(s, &p->rows);
	fw89_softkeys(s, fw89_tr(p->memory ? "apps.remove" : "apps.uninstall"), FW89_ICON_NONE,
	        fw89_tr("ui.back"));
}

static bool info_key(fw89_screen *s, const struct fw89_key *k) {
	struct package *p = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	package_uninstall(s, p->name, fw89_screen_pop);
	return true;
}

static void info_destroy(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def info_def = {
        .id = "package", .build = info_build, .key = info_key, .destroy = info_destroy};

void package_show(fw89_app *app, const char *name) {
	struct package *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	snprintf(p->name, sizeof(p->name), "%s", name);
	if (!fw89_screen_push(app, &info_def, p))
		free(p);
}
