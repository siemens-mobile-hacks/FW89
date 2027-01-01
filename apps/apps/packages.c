/* SPDX-License-Identifier: MIT */
/* An installed package of FW89's: its information screen and Uninstall (D111). */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/program.h>

#include "apps.h"

struct package {
	char name[48];
	struct fw89_store_package p; /* from the last build; no parts: it is gone */
	struct detail rows;
};

/* The uninstall that is being asked for or runs. */
static struct {
	char target[40], title[64];
	gone_fn gone;
} g;

static int wait;
static fw89_screen *waiting;

static void wait_over(void *ctx) {
	(void)ctx;
	if (fw89_store_running())
		return;
	fw89_screen *s = waiting;
	packages_wait_end(s);
	fw89_screen_rebuild(s);
}

void packages_wait(fw89_screen *s) {
	waiting = s;
	if (wait <= 0)
		wait = fw89_timer_start_repeating(fw89_screen_app(s), 300, wait_over, NULL);
}

void packages_wait_end(fw89_screen *s) {
	if (s != waiting)
		return;
	fw89_timer_stop(wait);
	wait = 0;
	waiting = NULL;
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

const char *package_state(int state, const char *missing, char *buf, size_t len) {
	static const char *const keys[] = {
	        "apps.ready", "apps.waiting", "apps.rebuild", "apps.stale"};
	bool named = (state == FW89_STORE_WAITING || state == FW89_STORE_REBUILD) && *missing;
	const char *label = fw89_tr(
	        state == FW89_STORE_REBUILD && !named ? "apps.other_firmware" : keys[state & 3]);
	snprintf(buf, len, "%s%s%s", label, named ? " " : "", named ? missing : "");
	return buf;
}

/* --- Information ---------------------------------------------------------------------------- */

static const char *part_name(const struct fw89_store_item *it, char *buf, size_t len) {
	if (it->kind == FW89_STORE_FILES)
		return fw89_trn("files.n_files", (int)it->files, buf, len);
	snprintf(buf, len, "%s%s", it->name, it->kind == FW89_MODULE_LIBRARY ? ".so" : ".elf");
	return buf;
}

static bool of_package(const struct fw89_store_package *p, const char *module) {
	struct fw89_store_item it;
	for (unsigned k = 0; k < p->parts && k < FW89_STORE_PARTS; k++)
		if (!fw89_store_item(p->part[k], &it) && it.kind != FW89_STORE_FILES && !strcmp(it.name, module))
			return true;
	return false;
}

/* What the package's parts need that it doesn't bring, each once. */
static void add_needs(struct detail *d, const struct fw89_store_package *p) {
	char provider[48], min[16], buf[96];
	const unsigned first = d->n;
	for (unsigned k = 0; k < p->parts && k < FW89_STORE_PARTS; k++)
		for (unsigned r = 0; fw89_store_requires(
		             p->part[k], r, provider, sizeof(provider), min, sizeof(min));
		        r++) {
			snprintf(buf, sizeof(buf), "%s %s %s", provider, *min ? ">=" : "", min);
			bool known = of_package(p, provider);
			for (unsigned i = first; i < d->n; i++)
				known |= !strcmp(d->value[i], buf);
			if (!known)
				detail_add(d, "apps.requires", buf);
		}
}

static void fill(struct package *v) {
	struct fw89_store_package *p = &v->p;
	struct detail *d = &v->rows;
	struct fw89_store_item it;
	char buf[160], size[24];
	uint32_t code = 0, hot = 0, data = 0;
	d->n = 0;
	if (fw89_store_package(v->name, p)) {
		memset(p, 0, sizeof(*p));
		return;
	}
	if (p->version[0])
		detail_add(d, "apps.version", p->version);
	fw89_format_size(size, sizeof(size), p->size);
	detail_add(d, "apps.size", size);
	detail_add(d, "apps.kind", fw89_tr(kind_key(p->kind)));
	if (p->system || p->users[0]) {
		snprintf(buf, sizeof(buf), "%s%s%s", p->system ? fw89_tr("apps.phone_itself") : "",
		        p->system && p->users[0] ? ", " : "", p->users);
		detail_add(d, "apps.used_by", buf);
	} else if (fw89_store_unused(p)) {
		detail_add(d, "apps.used_by", fw89_tr("apps.unused_long"));
	}
	detail_add(d, "apps.state", package_state(p->state, p->missing, buf, sizeof(buf)));
	for (unsigned k = 0; k < p->parts && k < FW89_STORE_PARTS; k++) {
		if (fw89_store_item(p->part[k], &it))
			continue;
		code += it.code_size;
		hot += it.hot_size;
		data += it.data_size;
		if (p->parts > 1) {
			char name[48];
			fw89_format_size(size, sizeof(size), it.size);
			snprintf(buf, sizeof(buf), "%s · %s", part_name(&it, name, sizeof(name)), size);
			detail_add(d, "apps.part", buf);
		}
	}
	if (strcmp(p->title, p->name))
		detail_add(d, "apps.id", p->name);
	fw89_format_size(size, sizeof(size), code);
	detail_add(d, "apps.code", size);
	fw89_format_size(size, sizeof(size), hot);
	detail_add(d, "apps.hot", size);
	fw89_format_size(size, sizeof(size), data);
	snprintf(buf, sizeof(buf), "%s%s", size, p->open ? fw89_tr("apps.in_use") : "");
	detail_add(d, "apps.ram", buf);
	add_needs(d, p);
	if (p->memory)
		detail_add(d, "apps.where", fw89_tr("apps.memory_only"));
	if (p->flasher_only)
		detail_add(d, "apps.where", fw89_tr("apps.flasher_only"));
}

/* --- Uninstall ------------------------------------------------------------------------------ */

static void uninstalled(fw89_screen *s, int ret, const char *why) {
	if (ret) {
		fw89_error_show(why);
		return;
	}
	char line[200];
	fw89_toast_show(fw89_store_titled(g.title, g.target, why, line, sizeof(line)), FW89_ICON_TRASH);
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

/* All of the package that is its own; a library that others use goes with them or stays. */
void package_uninstall(fw89_screen *s, const char *name, gone_fn gone) {
	struct fw89_store_package p;
	char text[600];
	if (fw89_store_running()) {
		fw89_error_show(fw89_tr("store.busy"));
		return;
	}
	if (fw89_store_package(name, &p))
		return;
	snprintf(g.target, sizeof(g.target), "%s", p.target);
	snprintf(g.title, sizeof(g.title), "%s", p.title);
	g.gone = gone;
	unsigned users = fw89_store_uninstall_text(g.target, text, sizeof(text));
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr(p.memory ? "apps.remove_title" : "files.uninstall_title"),
	        .subject = p.title,
	        .text = text,
	        .accept_label = fw89_tr(users      ? "store.uninstall_all"
	                        : p.memory ? "apps.remove"
	                                   : "apps.uninstall"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = uninstall_done};
	fw89_dialog_show(s, &dlg);
}

/* --- The information screen ----------------------------------------------------------------- */

static void info_build(fw89_screen *s) {
	struct package *v = fw89_screen_data(s);
	const bool job = fw89_store_running();
	if (job)
		packages_wait(s);
	else
		fill(v);
	fw89_title_data(s, v->p.parts ? v->p.title : v->name);
	if (job && !v->p.parts)
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("store.busy"), NULL);
	else
		detail_list(s, &v->rows);
	fw89_screen_set_softkeys(s, v->p.parts ? fw89_tr(v->p.memory ? "apps.remove" : "apps.uninstall") : NULL,
	        FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool info_key(fw89_screen *s, const struct fw89_key *k) {
	struct package *p = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	package_uninstall(s, p->name, fw89_screen_pop);
	return true;
}

static void info_destroy(fw89_screen *s) {
	packages_wait_end(s);
	free(fw89_screen_data(s));
}

static const struct fw89_screen_definition info_def = {
        .id = "package", .build = info_build, .key = info_key, .destroy = info_destroy};

void package_show(fw89_app *app, const char *name) {
	struct package *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	snprintf(p->name, sizeof(p->name), "%s", name);
	if (!fw89_screen_push(app, &info_def, p))
		free(p);
}
