/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/sim_menu.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include <fw89/fw89.h>

struct state {
	struct fw89_sim_menu *menu;
	const char *text;
	int count;
	unsigned selected;
	int poll;
	fw89_app *app;
	atomic_uint users;
	atomic_bool ready;
	bool acknowledge;
	int result;
};

static void release(struct state *m) {
	if (atomic_fetch_sub(&m->users, 1) == 1) {
		fw89_sim_menu_close(m->menu);
		free(m);
	}
}

static void *request(void *ctx) {
	struct state *m = ctx;
	if (m->acknowledge)
		fw89_sim_menu_dismiss_text(m->menu);
	else
		m->result = fw89_sim_menu_select_item(m->menu, m->selected, &m->text);
	atomic_store(&m->ready, true);
	release(m);
	return NULL;
}

static void complete(void *ctx);

/* Closing the app drops only the UI's reference. The card still gets its
 * response even if the user has already left the menu. */
static bool start(fw89_screen *s, bool acknowledge) {
	struct state *m = fw89_screen_data(s);
	m->acknowledge = acknowledge;
	atomic_store(&m->ready, false);
	m->poll = fw89_timer_start_repeating(fw89_screen_app(s), 40, complete, m);
	if (m->poll <= 0)
		return false;
	pthread_attr_t attr;
	pthread_t worker;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	atomic_fetch_add(&m->users, 1);
	int err = pthread_create(&worker, &attr, request, m);
	pthread_attr_destroy(&attr);
	if (err) {
		fw89_timer_stop(m->poll);
		m->poll = 0;
		release(m);
	}
	return !err;
}

static void display(fw89_screen *s) {
	struct state *m = fw89_screen_data(s);
	fw89_title_data(s, fw89_sim_menu_label(m->menu, m->selected));
	fw89_textview(s, m->text);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_CENTER)
		return false;
	fw89_screen_pop(s);
	return true;
}

static void done(fw89_screen *s) {
	struct state *m = fw89_screen_data(s);
	m->text = NULL;
	if (!start(s, true))
		fw89_sim_menu_dismiss_text(m->menu);
}

static const struct fw89_screen_definition info = {.id = "siminfo", .build = display,
        .key = key, .destroy = done};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct state *m = fw89_screen_data(s);
	r->kind = FW89_ROW_SINGLE;
	r->label_scrolls = true;
	r->label = fw89_sim_menu_label(m->menu, i + 1);
}

static void build(fw89_screen *s) {
	struct state *m = fw89_screen_data(s);
	if (m->count <= 0) {
		fw89_screen_set_title(s, fw89_tr("simmenu.name"));
		fw89_textview(s, fw89_tr(m->count == -ENOTCONN ? "simmenu.no_card" : "simmenu.empty"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	const char *name = fw89_sim_menu_label(m->menu, 0);
	if (*name)
		fw89_title_data(s, name);
	else
		fw89_screen_set_title(s, fw89_tr("simmenu.name"));
	fw89_screen_set_list(s, m->count, FW89_ROW_MIXED, row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void select_item(fw89_screen *s, unsigned i) {
	struct state *m = fw89_screen_data(s);
	if (m->poll > 0 || m->count <= 0 || i >= (unsigned)m->count)
		return;
	m->selected = i + 1;
	if (!start(s, false))
		fw89_error_show(fw89_tr("simmenu.failed"));
}

static void complete(void *ctx) {
	struct state *m = ctx;
	if (!atomic_load(&m->ready))
		return;
	fw89_timer_stop(m->poll);
	m->poll = 0;
	if (m->acknowledge)
		return;
	if (m->result == -ENODATA) {
		fw89_toast_show(fw89_tr("ui.done"), FW89_ICON_CHECK);
		return;
	}
	if (m->result) {
		fw89_error_show(fw89_tr("simmenu.failed"));
		return;
	}
	if (!fw89_screen_push(m->app, &info, m))
		fw89_sim_menu_dismiss_text(m->menu);
}

static const struct fw89_screen_definition list = {.id = "simmenu", .build = build,
        .row_chosen = select_item};

static int create(fw89_app *app) {
	struct state *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	m->app = app;
	atomic_init(&m->users, 1);
	atomic_init(&m->ready, false);
	fw89_app_set_data(app, m);
	m->count = fw89_sim_menu_open(&m->menu);
	return fw89_screen_push(app, &list, m) ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	struct state *m = fw89_app_data(app);
	if (m) {
		fw89_timer_stop(m->poll);
		release(m);
	}
}

const struct fw89_app_definition fw89_app_simmenu = {.id = "simmenu", .name = "simmenu.name",
        .status_line = "simmenu.name", .icon = FW89_ICON_SIM_CARD, .create = create, .destroy = destroy};
