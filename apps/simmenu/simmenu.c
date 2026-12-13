/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>

#include <fw89/fw89.h>

struct state {
	struct fw89_sim_menu *menu;
	const char *text;
	int count;
	unsigned selected;
};

static void display(fw89_screen *s) {
	struct state *m = fw89_screen_ctx(s);
	fw89_title_data(s, fw89_sim_menu_label(m->menu, m->selected));
	fw89_textview(s, m->text);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_CENTER)
		return false;
	fw89_screen_pop(s);
	return true;
}

static void done(fw89_screen *s) {
	struct state *m = fw89_screen_ctx(s);
	fw89_sim_menu_done(m->menu);
	m->text = NULL;
}

static const struct fw89_screen_def info = {.id = "siminfo", .build = display,
        .key = key, .destroy = done};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *m = fw89_screen_ctx(s);
	r->kind = FW89_ROW_SINGLE;
	r->flags = FW89_ROW_DATA;
	r->label = fw89_sim_menu_label(m->menu, i + 1);
}

static void build(fw89_screen *s) {
	struct state *m = fw89_screen_ctx(s);
	if (m->count <= 0) {
		fw89_title(s, fw89_tr("simmenu.name"));
		fw89_textview(s, fw89_tr(m->count == -ENOTCONN ? "simmenu.no_card" : "simmenu.empty"));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	const char *name = fw89_sim_menu_label(m->menu, 0);
	if (*name)
		fw89_title_data(s, name);
	else
		fw89_title(s, fw89_tr("simmenu.name"));
	fw89_list(s, m->count, -1, row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void select_item(fw89_screen *s, unsigned i) {
	struct state *m = fw89_screen_ctx(s);
	if (m->count <= 0 || i >= (unsigned)m->count)
		return;
	m->selected = i + 1;
	if (fw89_sim_menu_select(m->menu, m->selected, &m->text)) {
		fw89_toast(fw89_tr("simmenu.failed"), FW89_ICON_WARNING);
		return;
	}
	if (!fw89_screen_push(fw89_screen_app(s), &info, m))
		done(s);
}

static const struct fw89_screen_def list = {.id = "simmenu", .build = build,
        .activate = select_item};

static int create(fw89_app *app) {
	struct state *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	fw89_app_set_data(app, m);
	m->count = fw89_sim_menu_open(&m->menu);
	return fw89_screen_push(app, &list, m) ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	struct state *m = fw89_app_data(app);
	if (m)
		fw89_sim_menu_close(m->menu);
	free(m);
}

const struct fw89_app_def fw89_app_simmenu = {.id = "simmenu", .name = "simmenu.name",
        .status = "simmenu.name", .icon = FW89_ICON_SIM_CARD, .create = create, .destroy = destroy};
