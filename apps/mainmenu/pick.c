/* SPDX-License-Identifier: MIT */
/*
 * The picker of targets (doc/ui/README.md, "Targets"): what kind, then a list with the search of
 * Contacts. The apps are there at once; the Java programs join them once their folders are read.
 */
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/jars.h>
#include <fw89/system/target_pick.h>

#define QUERY_MAX  16
#define SCAN_STACK (16 * 1024)
#define SCAN_POLL  50 /* ms */

struct root {
	struct target_pick def;
	char title[64], number[FW89_NUMBER_MAX + 1];
	fw89_screen *screen;
	fw89_timer *closing;
};

struct item {
	char *id, *name, *where;
	uint16_t icon;
	bool data;
};

struct scan;
struct list {
	struct root *root;
	bool pages;
	struct item *items;
	unsigned n, cap;
	uint16_t *shown; /* the items the query finds */
	unsigned nshown;
	char query[QUERY_MAX + 1];
	bool top; /* the next build focuses the first item, for a new search */
	struct scan *scan; /* the Java programs, while they are read */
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

static void build(fw89_screen *s) {
	struct list *l = fw89_screen_ctx(s);
	unsigned focus = l->top ? 0 : fw89_list_focus(s);
	l->top = false;
	fw89_title(s, fw89_tr(l->pages ? "target.page" : "target.app"));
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
	fw89_screen *root = l->root->screen;
	if (it && save(l->root, it->id, it->name)) {
		fw89_screen_pop(s);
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

static void scan_drop(struct scan *c);

static void destroy(fw89_screen *s) {
	struct list *l = fw89_screen_ctx(s);
	scan_drop(l->scan);
	for (unsigned i = 0; i < l->n; i++)
		item_free(&l->items[i]);
	free(l->items);
	free(l->shown);
	free(l);
}

static const struct fw89_screen_def list_def = {.id = "targets",
        .build = build,
        .key = key,
        .activate = activate,
        .destroy = destroy};

/* --- The Java programs ------------------------------------------------------------------------ */

struct scan {
	fw89_screen *screen;
	fw89_timer *poll;
	bool card;
	struct java_jar *jars;
	int n;
	atomic_bool dropped, ended;
	atomic_int users; /* the thread and the UI: the last one frees it */
};

static void scan_unuse(struct scan *c) {
	if (atomic_fetch_sub(&c->users, 1) != 1)
		return;
	free(c->jars);
	free(c);
}

static void *scan_run(void *arg) {
	struct scan *c = arg;
	c->n = jars_scan("", c->card, &c->dropped, &c->jars);
	atomic_store(&c->ended, true);
	scan_unuse(c);
	return NULL;
}

static void scan_drop(struct scan *c) {
	if (!c)
		return;
	fw89_timer_stop(c->poll);
	atomic_store(&c->dropped, true);
	scan_unuse(c);
}

/* Two programs of one title have their files' names instead. */
static bool title_taken(const struct scan *c, int i) {
	for (int k = 0; k < c->n; k++)
		if (k != i && fw89_same_name(c->jars[k].title, c->jars[i].title))
			return true;
	return false;
}

static void scan_add(struct list *l, const struct scan *c) {
	static char id[FW89_TARGET_ID_MAX], was[FW89_TARGET_ID_MAX];
	const struct item *it = item_at(l, fw89_list_focus(c->screen));
	snprintf(was, sizeof(was), "%s", it ? it->id : "");
	for (int i = 0; i < c->n; i++) {
		const struct java_jar *j = &c->jars[i];
		snprintf(id, sizeof(id), FW89_TARGET_JAVA "%s", j->path);
		add(l, id, title_taken(c, i) ? j->name : j->title, NULL, FW89_ICON_COFFEE, true);
	}
	qsort(l->items, l->n, sizeof(*l->items), by_name);
	search(l);
	for (unsigned i = 0; i < l->nshown; i++)
		if (!strcmp(item_at(l, i)->id, was))
			fw89_list_set_focus(c->screen, i);
	fw89_screen_rebuild(c->screen);
}

static void scan_poll(void *arg) {
	struct scan *c = arg;
	struct list *l = fw89_screen_ctx(c->screen);
	if (!atomic_load(&c->ended))
		return;
	fw89_timer_stop(c->poll);
	l->scan = NULL;
	if (c->n > 0)
		scan_add(l, c);
	scan_unuse(c);
}

/* Below the UI's priority: it never holds up a key. */
static bool scan_thread(struct scan *c) {
	struct sched_param p;
	pthread_attr_t attr;
	pthread_t thread;
	int policy;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, SCAN_STACK);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_getschedparam(pthread_self(), &policy, &p) == 0 && policy != SCHED_OTHER) {
		p.sched_priority = p.sched_priority > 11 ? p.sched_priority - 10 : 1;
		pthread_attr_setschedpolicy(&attr, policy);
		pthread_attr_setschedparam(&attr, &p);
		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	}
	int err = pthread_create(&thread, &attr, scan_run, c);
	pthread_attr_destroy(&attr);
	return !err;
}

static void scan_start(struct list *l, fw89_screen *s) {
	static const struct fw89_target java = {.id = FW89_TARGET_APP "j2me"};
	struct fw89_target_look look;
	struct fw89_status st;
	fw89_target_look(&java, &look);
	struct scan *c = look.missing ? NULL : calloc(1, sizeof(*c));
	if (!c)
		return;
	fw89_status_get(&st);
	c->screen = s;
	c->card = st.card == FW89_CARD_MOUNTED;
	atomic_store(&c->users, 2);
	c->poll = fw89_timer_start(fw89_screen_app(s), SCAN_POLL, true, scan_poll, c);
	if (c->poll && scan_thread(c)) {
		l->scan = c;
		return;
	}
	fw89_timer_stop(c->poll);
	free(c);
}

static void open_list(fw89_screen *s, bool pages) {
	struct list *l = calloc(1, sizeof(*l));
	if (!l)
		return;
	l->root = fw89_screen_ctx(s);
	l->pages = pages;
	if (pages)
		add_pages(l);
	else
		add_apps(l);
	search(l);
	fw89_screen *list = fw89_screen_push(fw89_screen_app(s), &list_def, l);
	if (!pages)
		scan_start(l, list);
}

/* --- The kinds -------------------------------------------------------------------------------- */

enum { CONTACT, NUMBER, APP, PAGE };

static unsigned kinds(const struct root *r, uint8_t kind[4]) {
	unsigned n = 0;
	if (r->def.numbers) {
		if (fw89_contact_count() > 0)
			kind[n++] = CONTACT;
		kind[n++] = NUMBER;
	}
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
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.cancel"));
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
		open_list(s, kind[i] == PAGE);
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
	fw89_screen *s = fw89_screen_push(app, &root_def, r);
	if (s)
		r->screen = s;
	else
		free(r);
	return s;
}
