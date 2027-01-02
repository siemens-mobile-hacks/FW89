/* SPDX-License-Identifier: MIT */
/*
 * The picker of targets (doc/ui/README.md, "Targets"): what kind, then a list with the search of
 * Contacts.
 */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/jars.h>
#include <fw89/system/target_pick.h>

#include "ui/core.h"

#define QUERY_MAX 16
#define PIN_ITEM  "pin" /* the search's own, no target: the SIM's PIN, while it asks for it */

enum { CONTACT, NUMBER, APP, PAGE, ACTION, KINDS };

struct root {
	struct target_pick def;
	char title[64], number[FW89_PHONE_NUMBER_MAX + 1];
	fw89_screen *screen; /* NULL: the list of apps or pages is the first screen */
	int closing;
};

struct item {
	char *id, *name, *where;
	uint16_t icon;
	bool data;
};

struct list {
	struct root *root;
	bool own_root; /* which goes with the list */
	uint8_t kind; /* APP, PAGE or ACTION */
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
static bool finish(struct root *r, fw89_screen *s, const struct fw89_target *t, const char **why) {
	if (!r->def.chosen) {
		*why = r->def.done(t, r->def.ctx);
		return !*why;
	}
	struct fw89_launchable value;
	memcpy(value.id, t->id, sizeof(value.id));
	memcpy(value.name, t->name, sizeof(value.name));
	*why = NULL;
	return r->def.chosen(s, &value, r->def.ctx);
}

static bool save(struct root *r, fw89_screen *screen, const char *id, const char *name) {
	static struct fw89_target t;
	snprintf(t.id, sizeof(t.id), "%s", id);
	snprintf(t.name, sizeof(t.name), "%s", name);
	const char *error;
	bool accepted = finish(r, screen, &t, &error);
	if (error)
		fw89_error_show(error);
	return accepted;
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
	int d = fw89_name_compare(x->name, y->name);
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
		if (l->root && l->root->def.chosen) {
			/* Public pickers use the same visibility rules as launcher snapshots.
			   The system shortcut picker also offers hidden phone actions. */
			struct fw89_launchable item = {0};
			struct fw89_launchable_info info;
			memcpy(item.id, t.id, sizeof(item.id));
			if (!fw89_launchable_get_info(&item, &info) && !info.is_missing)
				add(l, item.id, info.name, NULL, info.icon, info.name_scrolls);
		} else {
			fw89_target_look(&t, &look);
			add(l, t.id, look.name, NULL, look.icon, look.data);
		}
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

static void add_actions(struct list *l) {
	static struct fw89_target t;
	struct fw89_target_look look;
	for (unsigned i = 0; fw89_idle_action_at(l->root->def.idle_place, i, &t); i++) {
		fw89_target_look(&t, &look);
		add(l, t.id, look.name, NULL, look.icon, false);
	}
}

static const struct item *item_at(struct list *l, unsigned i) {
	return i < l->nshown ? &l->items[l->shown[i]] : NULL;
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct item *it = item_at(fw89_screen_data(s), i);
	r->label = it ? it->name : "";
	if (!it)
		return;
	r->icon = it->icon;
	r->app_id = fw89_target_is(it->id, FW89_TARGET_JAVA) ? "j2me"
	                                                  : fw89_target_is(it->id, FW89_TARGET_APP);
	r->label_scrolls = it->data;
	if (it->where) {
		r->kind = FW89_ROW_DOUBLE;
		r->second_line = it->where;
	}
}

/* Whether the title is whole beside the digits typed. */
static bool fits(const char *title, const char *query) {
	int room = fw89_theme_size(FW89_SIZE_SCREEN_W) - 5 * fw89_theme_size(FW89_SIZE_SIDE_PADDING);
	return !query[0] || fw89_text_part_width(FW89_TEXT_TITLE, title, strlen(title)) +
	                                    fw89_text_part_width(FW89_TEXT_CAPTION_STRONG, query, strlen(query)) <=
	                            room;
}

static void build(fw89_screen *s) {
	struct list *l = fw89_screen_data(s);
	unsigned focus = l->top ? 0 : fw89_list_focused_row(s);
	l->top = false;
	const char *kind = fw89_tr(!l->root              ? "extras.search"
	                           : l->kind == PAGE   ? "target.page"
	                           : l->kind == ACTION ? "target.action"
	                                               : "target.app");
	fw89_screen_set_title(s, l->own_root && fits(l->root->title, l->query) ? l->root->title : kind);
	fw89_screen_set_title_badge(s, l->query[0] ? l->query : NULL);
	const char *right = fw89_tr(l->query[0] ? "ui.clear" : "ui.back");
	if (!l->nshown) {
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("target.none_found"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, right);
		return;
	}
	/* Search has apps and pages. */
	enum fw89_row_kind rows = !l->root ? FW89_ROW_MIXED : l->kind == PAGE ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
	fw89_screen_set_list(s, l->nshown, rows, row, 0);
	fw89_list_set_focused_row(s, focus < l->nshown ? focus : l->nshown - 1);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, right);
}

static void activate(fw89_screen *s, unsigned i) {
	struct list *l = fw89_screen_data(s);
	const struct item *it = item_at(l, i);
	if (!l->root) {
		if (it && !strcmp(it->id, PIN_ITEM)) {
			if (ui_status.registration == FW89_REG_PIN_REQUIRED)
				ui_sysmodal_show(UI_SYS_PIN, 0);
		} else if (it) {
			struct fw89_target t = {0};
			snprintf(t.id, sizeof(t.id), "%s", it->id);
			snprintf(t.name, sizeof(t.name), "%s", it->name);
			fw89_target_open(&t);
		}
		return;
	}
	fw89_screen *root = l->root->screen;
	if (it && save(l->root, s, it->id, it->name)) {
		fw89_screen_pop(s);
		if (root)
			fw89_screen_pop(root);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct list *l = fw89_screen_data(s);
	size_t len = strlen(l->query);
	int d = fw89_key_digit(k);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (d >= 0 && len == QUERY_MAX)
		return true;
	if (d >= 0)
		l->query[len++] = (char)('0' + d);
	else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT && len)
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
		fw89_event_unsubscribe(l->events);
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
	free_list(fw89_screen_data(s));
}
static const struct fw89_screen_definition list_def = {
        .id = "targets", .build = build, .key = key, .row_chosen = activate, .destroy = destroy};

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
		            fw89_name_equals(it->name, it[1].name);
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

static void java_changed(const struct fw89_system_event *ev, void *ctx) {
	static char was[FW89_TARGET_ID_MAX];
	struct list *l = ctx;
	(void)ev;
	if (!jars_newer(&l->jars) || !jars_get(&l->jars))
		return;
	const struct item *it = item_at(l, fw89_list_focused_row(l->screen));
	snprintf(was, sizeof(was), "%s", it ? it->id : "");
	add_java(l);
	search(l);
	for (unsigned i = 0; i < l->nshown; i++)
		if (!strcmp(item_at(l, i)->id, was))
			fw89_list_set_focused_row(l->screen, i);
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
	if (ui_status.registration == FW89_REG_PIN_REQUIRED)
		add(l, PIN_ITEM, fw89_tr(ui_pin_blocked() ? "ui.puk_title" : "ui.pin_title"), NULL,
		        FW89_ICON_SIM_CARD, false);
	add_apps(l);
	add_pages(l);
	search(l);
	if (!fw89_screen_push(app, &list_def, l))
		free_list(l);
}

static fw89_screen *open_list(fw89_app *app, struct root *root, uint8_t kind) {
	struct list *l = calloc(1, sizeof(*l));
	if (!l)
		return NULL;
	l->root = root;
	l->own_root = !root->screen;
	l->kind = kind;
	if (kind == PAGE)
		add_pages(l);
	else if (kind == ACTION)
		add_actions(l);
	else if (!root->def.kinds || (root->def.kinds & FW89_LAUNCHABLE_KIND_APP))
		add_apps(l);
	if (kind == APP && (!root->def.kinds || (root->def.kinds & FW89_LAUNCHABLE_KIND_JAVA)) && java_there()) {
		l->events = fw89_system_event_subscribe(app, FW89_SYSTEM_EVENT_JAVA, java_changed, l);
		if (jars_get(&l->jars))
			add_java(l);
	}
	search(l);
	l->screen = fw89_screen_push(app, &list_def, l);
	if (!l->screen) {
		l->own_root = false;
		free_list(l);
		return NULL;
	}
	return l->screen;
}

/* --- The kinds -------------------------------------------------------------------------------- */

static unsigned kinds(const struct root *r, uint8_t kind[KINDS]) {
	unsigned n = 0;
	bool only = r->def.only == TARGET_PICK_NUMBER;
	if (r->def.numbers || only) {
		if (fw89_contact_count() > 0)
			kind[n++] = CONTACT;
		kind[n++] = NUMBER;
	}
	if (only)
		return n;
	if (!r->def.kinds || (r->def.kinds & (FW89_LAUNCHABLE_KIND_APP | FW89_LAUNCHABLE_KIND_JAVA)))
		kind[n++] = APP;
	if (!r->def.kinds || (r->def.kinds & FW89_LAUNCHABLE_KIND_SETTINGS_PAGE))
		kind[n++] = PAGE;
	if (r->def.idle_place)
		kind[n++] = ACTION;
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
	        [ACTION] = {"target.action", FW89_ICON_KEY_PRESS},
	};
	uint8_t kind[KINDS];
	if (i >= kinds(fw89_screen_data(s), kind))
		return;
	r->icon = rows[kind[i]].icon;
	r->label = fw89_tr(rows[kind[i]].label);
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void root_build(fw89_screen *s) {
	struct root *r = fw89_screen_data(s);
	uint8_t kind[KINDS];
	fw89_screen_set_title(s, r->title);
	fw89_screen_set_list(s, kinds(r, kind), FW89_ROW_SINGLE, root_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK,
	        fw89_tr(r->def.only == TARGET_PICK_NUMBER ? "ui.back" : "ui.cancel"));
}

static bool save_number(struct root *r, const char *number, const char **why) {
	static struct fw89_target t;
	snprintf(t.id, sizeof(t.id), FW89_TARGET_NUMBER "%s", number);
	t.name[0] = 0;
	return finish(r, r->screen, &t, why);
}

static void close_root(void *ctx) {
	struct root *r = ctx;
	r->closing = 0;
	fw89_screen_pop(r->screen);
}

/* The editor and the contacts close themselves after this, and then the root under them. */
static void close_later(struct root *r, fw89_screen *s) {
	if (r->closing <= 0)
		r->closing = fw89_timer_start_once(fw89_screen_app(s), 1, close_root, r);
}

static bool typed(fw89_screen *s, const char *number, const char **why, void *context) {
	(void)context;
	struct root *r = fw89_screen_data(s);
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
		if (why)
			fw89_error_show(why);
		return false;
	}
	close_later(r, s);
	return true;
}

static void root_activate(fw89_screen *s, unsigned i) {
	struct root *r = fw89_screen_data(s);
	uint8_t kind[KINDS];
	if (i >= kinds(r, kind))
		return;
	if (kind[i] == CONTACT) {
		struct fw89_contact_picker p = {.title = r->title, .chosen = chosen};
		fw89_contact_picker_push(fw89_screen_app(s), &p, r);
	} else if (kind[i] == NUMBER) {
		struct fw89_editor_definition ed = {.title = r->title,
		        .text = r->number,
		        .max_characters = FW89_PHONE_NUMBER_MAX,
		        .done = typed};
		fw89_number_push(fw89_screen_app(s), &ed, r);
	} else {
		open_list(fw89_screen_app(s), r, kind[i]);
	}
}

static void root_destroy(fw89_screen *s) {
	struct root *r = fw89_screen_data(s);
	fw89_timer_stop(r->closing);
	free(r);
}

static const struct fw89_screen_definition root_def = {.id = "target",
        .build = root_build,
        .row_chosen = root_activate,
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
		s = open_list(app, r, def->only == TARGET_PICK_PAGE ? PAGE : APP);
	else
		s = r->screen = fw89_screen_push(app, &root_def, r);
	if (!s)
		free(r);
	return s;
}


fw89_screen *fw89_launchable_picker_push(fw89_app *app,
        const struct fw89_launchable_picker *def, void *ctx) {
	const unsigned programs = FW89_LAUNCHABLE_KIND_APP | FW89_LAUNCHABLE_KIND_JAVA;
	const unsigned allowed = programs | FW89_LAUNCHABLE_KIND_PHONE_NUMBER |
	                         FW89_LAUNCHABLE_KIND_SETTINGS_PAGE;
	if (!app || !def || !def->chosen || !def->kinds || (def->kinds & ~allowed))
		return NULL;
	struct target_pick pick = {.kinds = def->kinds, .chosen = def->chosen, .ctx = ctx,
	        .title = def->title ? def->title : "", .number = def->initial_number,
	        .numbers = (def->kinds & FW89_LAUNCHABLE_KIND_PHONE_NUMBER) != 0};
	if (!(def->kinds & ~programs))
		pick.only = TARGET_PICK_APP;
	else if (def->kinds == FW89_LAUNCHABLE_KIND_SETTINGS_PAGE)
		pick.only = TARGET_PICK_PAGE;
	else if (def->kinds == FW89_LAUNCHABLE_KIND_PHONE_NUMBER)
		pick.only = TARGET_PICK_NUMBER;
	return target_pick(app, &pick);
}
