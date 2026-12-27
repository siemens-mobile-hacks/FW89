/* SPDX-License-Identifier: MIT */
/*
 * The picker of targets (doc/ui/README.md, "Targets"): what kind, then a list with the search of
 * Contacts.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/jars.h>
#include <fw89/system/target_pick.h>
#include "shortcuts.h"

#define QUERY_MAX 16

struct root {
	struct target_pick def;
	char title[64], number[FW89_NUMBER_MAX + 1];
	fw89_screen *screen; /* NULL: the list of apps or pages is the first screen */
	fw89_timer *closing;
};

struct item {
	char *id, *name, *where;
	uint16_t icon;
	bool data;
};

struct list {
	struct root *root;
	bool own_root; /* which goes with the list */
	bool pages;
	struct item *items;
	unsigned n, cap;
	uint16_t *shown; /* the items the query finds */
	unsigned nshown;
	char query[QUERY_MAX + 1];
	bool top; /* the next build focuses the first item, for a new search */
	fw89_screen *screen;
	struct jars jars;
	int events; /* the subscription to changes of jars */
};

/* --- Finishing -------------------------------------------------------------------------------- */

/* True when it was saved: then the picker's screens are to be closed, the list first. */
static bool save(struct root *r, const char *id, const char *name) {
	static struct fw89_target t;
	snprintf(t.id, sizeof(t.id), "%s", id);
	snprintf(t.name, sizeof(t.name), "%s", name);
	const char *error = r->def.done(&t, r->def.ctx);
	if (error)
		fw89_error(error);
	return !error;
}

/* --- The lists -------------------------------------------------------------------------------- */

static void item_free(struct item *it) {
	free(it->id);
	free(it->name);
	free(it->where);
}

/* What there is no memory for is left out. */
static void add(struct list *l, const char *id, const char *name, const char *where, uint16_t icon,
        bool data) {
	if (l->n == l->cap) {
		unsigned cap = l->cap + 32;
		struct item *items = realloc(l->items, cap * sizeof(*items));
		if (!items)
			return;
		l->items = items;
		l->cap = cap;
	}
	struct item it = {strdup(id), strdup(name), where ? strdup(where) : NULL, icon, data};
	if (!it.id || !it.name)
		item_free(&it);
	else
		l->items[l->n++] = it;
}

static int by_name(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	int d = fw89_collate(x->name, y->name);
	return d ? d : strcmp(x->id, y->id);
}

static void search(struct list *l) {
	l->nshown = 0;
	free(l->shown);
	l->shown = malloc((l->n ? l->n : 1) * sizeof(*l->shown));
	for (unsigned i = 0; l->shown && i < l->n; i++)
		if (!l->query[0] || fw89_name_matches(l->items[i].name, l->query))
			l->shown[l->nshown++] = (uint16_t)i;
}

static void add_apps(struct list *l) {
	static struct fw89_target t;
	struct fw89_target_look look;
	for (unsigned i = 0; fw89_target_app_at(i, &t); i++) {
		fw89_target_look(&t, &look);
		add(l, t.id, look.name, NULL, look.icon, look.data);
	}
	qsort(l->items, l->n, sizeof(*l->items), by_name);
}

static void add_pages(struct list *l) {
	const struct fw89_settings_page *p;
	char id[64], where[96];
	for (unsigned i = 0; (p = fw89_settings_page_at(i)); i++) {
		snprintf(id, sizeof(id), FW89_TARGET_PAGE "%s", p->id);
		fw89_settings_page_where(p->id, where, sizeof(where));
		add(l, id, fw89_tr(p->name), where, p->icon, false);
	}
}

static const struct item *item_at(struct list *l, unsigned i) {
	return i < l->nshown ? &l->items[l->shown[i]] : NULL;
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct item *it = item_at(fw89_screen_ctx(s), i);
	r->label = it ? it->name : "";
	if (!it)
		return;
	r->icon = it->icon;
	r->app = fw89_target_is(it->id, FW89_TARGET_JAVA) ? "j2me"
	                                                  : fw89_target_is(it->id, FW89_TARGET_APP);
	r->flags = it->data ? FW89_ROW_DATA : 0;
	if (it->where) {
		r->kind = FW89_ROW_DOUBLE;
		r->sub = it->where;
	}
}

/* Whether the title is whole beside the digits typed. */
static bool fits(const char *title, const char *query) {
	int room = fw89_ui_size(FW89_SIZE_SCREEN_W) - 5 * fw89_ui_size(FW89_SIZE_PAD);
	return !query[0] || fw89_text_width(FW89_TEXT_TITLE, title, strlen(title)) +
	                                    fw89_text_width(FW89_TEXT_CAPTION_STRONG, query, strlen(query)) <=
	                            room;
}

static void build(fw89_screen *s) {
	struct list *l = fw89_screen_ctx(s);
	unsigned focus = l->top ? 0 : fw89_list_focus(s);
	l->top = false;
	const char *kind = fw89_tr(!l->root ? "extras.search" : l->pages ? "target.page" : "target.app");
	fw89_title(s, l->own_root && fits(l->root->title, l->query) ? l->root->title : kind);
	fw89_title_pill(s, l->query[0] ? l->query : NULL);
	const char *right = fw89_tr(l->query[0] ? "ui.clear" : "ui.back");
	if (!l->nshown) {
		fw89_empty(s, FW89_ICON_SQUARES_FOUR, fw89_tr("target.none_found"), NULL);
		fw89_softkeys(s, NULL, FW89_ICON_NONE, right);
		return;
	}
	fw89_list(s, l->nshown, l->pages ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE, row, 0);
	fw89_list_set_focus(s, focus < l->nshown ? focus : l->nshown - 1);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, right);
}

static void activate(fw89_screen *s, unsigned i) {
	struct list *l = fw89_screen_ctx(s);
	const struct item *it = item_at(l, i);
	if (!l->root) {
		if (it) {
			struct fw89_target t = {0};
			snprintf(t.id, sizeof(t.id), "%s", it->id);
			snprintf(t.name, sizeof(t.name), "%s", it->name);
			fw89_target_open(&t);
		}
		return;
	}
	fw89_screen *root = l->root->screen;
	if (it && save(l->root, it->id, it->name)) {
		fw89_screen_pop(s);
		if (root)
			fw89_screen_pop(root);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct list *l = fw89_screen_ctx(s);
	size_t len = strlen(l->query);
	int d = fw89_key_digit(k);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (d >= 0 && len == QUERY_MAX)
		return true;
	if (d >= 0)
		l->query[len++] = (char)('0' + d);
	else if (k->role == FW89_ROLE_SOFT_RIGHT && len)
		len--;
	else
		return false;
	l->query[len] = 0;
	search(l);
	l->top = true;
	fw89_screen_rebuild(s);
	return true;
}

static void free_list(struct list *l) {
	if (l->events > 0)
		fw89_unsubscribe(l->events);
	jars_put(&l->jars);
	for (unsigned i = 0; i < l->n; i++)
		item_free(&l->items[i]);
	free(l->items);
	free(l->shown);
	if (l->own_root)
		free(l->root);
	free(l);
}

static void destroy(fw89_screen *s) {
	free_list(fw89_screen_ctx(s));
}
static const struct fw89_screen_def list_def = {
        .id = "targets", .build = build, .key = key, .activate = activate, .destroy = destroy};

/* --- The Java programs ------------------------------------------------------------------------ */

static bool is_java(const struct item *it) {
	return fw89_target_is(it->id, FW89_TARGET_JAVA) != NULL;
}

/* The programs of the list in place of those shown before. Two of one title are told apart by
   their files' names: sorted, they are neighbours. */
static void add_java(struct list *l) {
	static char id[FW89_TARGET_ID_MAX];
	char name[FW89_JAVA_NAME_MAX + 1];
	unsigned n = 0;
	for (unsigned i = 0; i < l->n; i++)
		if (is_java(&l->items[i]))
			item_free(&l->items[i]);
		else
			l->items[n++] = l->items[i];
	l->n = n;
	for (unsigned i = 0; i < l->jars.n; i++) {
		snprintf(id, sizeof(id), FW89_TARGET_JAVA "%s", jars_path(&l->jars, i));
		add(l, id, jars_title(&l->jars, i, name), NULL, FW89_ICON_COFFEE, true);
	}
	qsort(l->items, l->n, sizeof(*l->items), by_name);
	bool same = false, any = false;
	for (unsigned i = 0; i < l->n; i++) {
		struct item *it = &l->items[i];
		bool next = i + 1 < l->n && is_java(it) && is_java(it + 1) &&
		            fw89_same_name(it->name, it[1].name);
		if (same || next) {
			const char *file = strrchr(it->id, '/') + 1;
			char *own = strndup(file, strlen(file) - 4); /* without .jar */
			if (own) {
				free(it->name);
				it->name = own;
				any = true;
			}
		}
		same = next;
	}
	if (any)
		qsort(l->items, l->n, sizeof(*l->items), by_name);
}

static void java_changed(const struct fw89_event *ev, void *ctx) {
	static char was[FW89_TARGET_ID_MAX];
	struct list *l = ctx;
	(void)ev;
	if (!jars_newer(&l->jars) || !jars_get(&l->jars))
		return;
	const struct item *it = item_at(l, fw89_list_focus(l->screen));
	snprintf(was, sizeof(was), "%s", it ? it->id : "");
	add_java(l);
	search(l);
	for (unsigned i = 0; i < l->nshown; i++)
		if (!strcmp(item_at(l, i)->id, was))
			fw89_list_set_focus(l->screen, i);
	fw89_screen_rebuild(l->screen);
}

static bool java_there(void) {
	static const struct fw89_target java = {.id = FW89_TARGET_APP "j2me"};
	struct fw89_target_look look;
	fw89_target_look(&java, &look);
	return !look.missing;
}

void target_search(fw89_app *app) {
	struct list *l = calloc(1, sizeof(*l));
	if (!l)
		return;
	add_apps(l);
	add_pages(l);
	search(l);
	if (!fw89_screen_push(app, &list_def, l))
		free_list(l);
}

static fw89_screen *open_list(fw89_app *app, struct root *root, bool pages) {
	struct list *l = calloc(1, sizeof(*l));
	if (!l)
		return NULL;
	l->root = root;
	l->own_root = !root->screen;
	l->pages = pages;
	if (pages)
		add_pages(l);
	else
		add_apps(l);
	if (!pages && java_there()) {
		l->events = fw89_subscribe(app, FW89_EV_MASK(FW89_EV_JAVA), java_changed, l);
		if (jars_get(&l->jars))
			add_java(l);
	}
	search(l);
	return l->screen = fw89_screen_push(app, &list_def, l);
}

/* --- The kinds -------------------------------------------------------------------------------- */

enum { CONTACT, NUMBER, APP, PAGE };

static unsigned kinds(const struct root *r, uint8_t kind[4]) {
	unsigned n = 0;
	bool only = r->def.only == TARGET_PICK_NUMBER;
	if (r->def.numbers || only) {
		if (fw89_contact_count() > 0)
			kind[n++] = CONTACT;
		kind[n++] = NUMBER;
	}
	if (only)
		return n;
	kind[n++] = APP;
	kind[n++] = PAGE;
	return n;
}

static void root_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const struct {
		const char *label;
		uint16_t icon;
	} rows[] = {
	        [CONTACT] = {"contacts.from", FW89_ICON_USER},
	        [NUMBER] = {"contacts.enter_number", FW89_ICON_DEVICE_MOBILE},
	        [APP] = {"target.app", FW89_ICON_SQUARES_FOUR},
	        [PAGE] = {"target.page", FW89_ICON_GEAR_SIX},
	};
	uint8_t kind[4];
	if (i >= kinds(fw89_screen_ctx(s), kind))
		return;
	r->icon = rows[kind[i]].icon;
	r->label = fw89_tr(rows[kind[i]].label);
	r->tail = FW89_TAIL_NEXT;
}

static void root_build(fw89_screen *s) {
	struct root *r = fw89_screen_ctx(s);
	uint8_t kind[4];
	fw89_title(s, r->title);
	fw89_list(s, kinds(r, kind), FW89_ROW_SINGLE, root_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK,
	        fw89_tr(r->def.only == TARGET_PICK_NUMBER ? "ui.back" : "ui.cancel"));
}

static bool save_number(struct root *r, const char *number, const char **why) {
	static struct fw89_target t;
	snprintf(t.id, sizeof(t.id), FW89_TARGET_NUMBER "%s", number);
	t.name[0] = 0;
	*why = r->def.done(&t, r->def.ctx);
	return !*why;
}

static void close_root(void *ctx) {
	struct root *r = ctx;
	r->closing = NULL;
	fw89_screen_pop(r->screen);
}

/* The editor and the contacts close themselves after this, and then the root under them. */
static void close_later(struct root *r, fw89_screen *s) {
	if (!r->closing)
		r->closing = fw89_timer_start(fw89_screen_app(s), 1, false, close_root, r);
}

static bool typed(fw89_screen *s, const char *number, const char **why) {
	struct root *r = fw89_screen_ctx(s);
	if (!save_number(r, number, why))
		return false;
	close_later(r, s);
	return true;
}

static bool chosen(fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx) {
	struct root *r = ctx;
	const char *why;
	(void)c;
	if (!save_number(r, number, &why)) {
		fw89_error(why);
		return false;
	}
	close_later(r, s);
	return true;
}

static void root_activate(fw89_screen *s, unsigned i) {
	struct root *r = fw89_screen_ctx(s);
	uint8_t kind[4];
	if (i >= kinds(r, kind))
		return;
	if (kind[i] == CONTACT) {
		struct fw89_contact_pick p = {.title = r->title, .done = chosen};
		fw89_contact_pick(fw89_screen_app(s), &p, r);
	} else if (kind[i] == NUMBER) {
		struct fw89_editor_def ed = {.title = r->title,
		        .text = r->number,
		        .max = FW89_NUMBER_MAX,
		        .done = typed};
		fw89_number_push(fw89_screen_app(s), &ed, r);
	} else {
		open_list(fw89_screen_app(s), r, kind[i] == PAGE);
	}
}

static void root_destroy(fw89_screen *s) {
	struct root *r = fw89_screen_ctx(s);
	fw89_timer_stop(r->closing);
	free(r);
}

static const struct fw89_screen_def root_def = {.id = "target",
        .build = root_build,
        .activate = root_activate,
        .destroy = root_destroy};

fw89_screen *target_pick(fw89_app *app, const struct target_pick *def) {
	struct root *r = calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->def = *def;
	snprintf(r->title, sizeof(r->title), "%s", def->title);
	snprintf(r->number, sizeof(r->number), "%s", def->number ? def->number : "");
	fw89_screen *s;
	if (def->only == TARGET_PICK_APP || def->only == TARGET_PICK_PAGE)
		s = open_list(app, r, def->only == TARGET_PICK_PAGE);
	else
		s = r->screen = fw89_screen_push(app, &root_def, r);
	if (!s)
		free(r);
	return s;
}
