/* SPDX-License-Identifier: MIT */
/* The dialled, missed and received calls (doc/ui/README.md, "Call lists"). */
#include <fw89/system/clock.h>
#include <fw89/system/call.h>
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/calls.h>

enum { CALL, MESSAGE, ADD, DETAILS, DELETE, DELETE_ALL, CONTACTS, SHOW };
#define ACTIONS (SHOW + CALLS_LISTS - 1)

struct calls {
	fw89_screen *s;
	enum calls_list list;
	int n; /* or a negative errno */
	struct calls_entry e[CALLS_MAX];
	char names[CALLS_MAX][97], subs[CALLS_MAX][64], text[160];
	uint8_t actions[ACTIONS];
	/* What the options, or the question after them, are about: a call may move the list under them. */
	struct {
		enum calls_list list;
		struct calls_entry e;
		char name[97];
	} of;
};

static const struct {
	const char *id, *title, *none;
} lists[CALLS_LISTS] = {
        {"dialled", "calls.dialled", "calls.none_dialled"},
        {"missed", "calls.missed", "calls.none_missed"},
        {"received", "calls.received", "calls.none_received"},
};

static const char *who(const char *name, const struct calls_entry *e) {
	return name[0] ? name : e->number[0] ? e->number : fw89_tr("ui.call_anonymous");
}

static void length_text(char *buf, size_t len, uint32_t s) {
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60),
		        (unsigned)(s % 60));
	else
		snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

/* "14:41, 1:05" and "14:41, 3 calls". */
static void sub_text(struct calls *c, unsigned i) {
	char *buf = c->subs[i], length[16];
	size_t len = sizeof(c->subs[i]);

	fw89_format_date_time_short(c->e[i].when, buf, len);
	if (c->e[i].seconds) {
		length_text(length, sizeof(length), c->e[i].seconds);
		snprintf(buf + strlen(buf), len - strlen(buf), ", %s", length);
	}
	if (c->list == CALLS_MISSED && c->e[i].times > 1) {
		strncat(buf, ", ", len - strlen(buf) - 1);
		fw89_trn("calls.times", c->e[i].times, buf + strlen(buf), len - strlen(buf));
	}
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct calls *c = fw89_screen_data(s);

	r->label = who(c->names[i], &c->e[i]);
	r->second_line = c->subs[i];
	r->label_scrolls = true;
}

static void build(fw89_screen *s) {
	struct calls *c = fw89_screen_data(s);
	struct calls_entry first = c->e[0];
	char pill[8];

	c->n = calls_read(c->list, c->e);
	fw89_screen_set_title(s, fw89_tr(lists[c->list].title));
	snprintf(pill, sizeof(pill), "%u/%u", (unsigned)c->list + 1, (unsigned)CALLS_LISTS);
	fw89_screen_set_title_badge(s, pill);
	if (c->n <= 0) {
		fw89_screen_set_empty_message(s, FW89_ICON_CLOCK, fw89_tr(c->n ? "calls.unreadable" : lists[c->list].none),
		        NULL);
		fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	for (int i = 0; i < c->n; i++) {
		c->names[i][0] = 0;
		if (c->e[i].number[0])
			fw89_contact_find_by_number(c->e[i].number, NULL, c->names[i], sizeof(c->names[i]));
		sub_text(c, (unsigned)i);
	}
	fw89_screen_set_list(s, (unsigned)c->n, FW89_ROW_DOUBLE, row, 0);
	/* A call since: it is at the top, and the green key repeats it. */
	if (first.when != c->e[0].when || strcmp(first.number, c->e[0].number))
		fw89_list_set_focused_row(s, 0);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void show(struct calls *c, enum calls_list list) {
	c->list = list;
	memset(&c->e[0], 0, sizeof(c->e[0]));
	fw89_screen_rebuild(c->s);
}

static void dial(const struct calls_entry *e) {
	if (e->number[0])
		fw89_call_place_confirmed(e->number);
	else
		fw89_error_show(fw89_tr("calls.withheld"));
}

static void call(fw89_screen *s, unsigned i) {
	struct calls *c = fw89_screen_data(s);
	dial(&c->e[i]);
}

static void deleted(fw89_screen *s, int i) {
	struct calls *c = fw89_screen_data(s);
	unsigned focus = fw89_list_focused_row(s);

	if (calls_delete(c->of.list, i))
		fw89_error_show(fw89_tr("tools.failed"));
	memset(&c->e[0], 0, sizeof(c->e[0]));
	fw89_screen_rebuild(s);
	if (i >= 0 && c->n > 0)
		fw89_list_set_focused_row(s, focus < (unsigned)c->n ? focus : (unsigned)c->n - 1);
}

/* Its number called again meanwhile: that call wasn't asked about. */
static void delete_one(fw89_screen *s, bool yes) {
	struct calls *c = fw89_screen_data(s);

	if (!yes)
		return;
	int n = calls_read(c->of.list, c->e);
	for (int i = 0; i < n; i++)
		if (c->e[i].when == c->of.e.when && !strcmp(c->e[i].number, c->of.e.number)) {
			deleted(s, i);
			return;
		}
	fw89_screen_rebuild(s);
}

static void delete_all(fw89_screen *s, bool yes) {
	if (yes)
		deleted(s, -1);
}

static void details(fw89_screen *s) {
	struct calls *c = fw89_screen_data(s);
	const struct calls_entry *e = &c->of.e;
	char length[16];
	size_t len = sizeof(c->text);

	fw89_format_message_time(e->when, c->text, len);
	if (e->seconds) {
		length_text(length, sizeof(length), e->seconds);
		snprintf(c->text + strlen(c->text), len - strlen(c->text), "\n%s: %s",
		        fw89_tr("calls.length"), length);
	} else if (c->of.list == CALLS_DIALLED) {
		snprintf(c->text + strlen(c->text), len - strlen(c->text), "\n%s",
		        fw89_tr("calls.not_connected"));
	}
	strncat(c->text, "\n", len - strlen(c->text) - 1);
	fw89_trn("calls.times", e->times, c->text + strlen(c->text), len - strlen(c->text));
	struct fw89_dialog d = {.icon = FW89_ICON_CLOCK,
	        .title = fw89_tr(lists[c->of.list].title),
	        .subject = who(c->of.name, e),
	        .subject_info = c->of.name[0] ? e->number : NULL,
	        .text = c->text,
	        .dismiss_label = fw89_tr("ui.done")};
	fw89_dialog_show(s, &d);
}

static void ask(fw89_screen *s, const char *title, const char *name,
        void (*done)(fw89_screen *, bool)) {
	struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = title,
	        .subject = name,
	        .accept_label = fw89_tr("calls.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = done};
	fw89_dialog_show(s, &d);
}

static void chosen(fw89_screen *s, int index) {
	struct calls *c = fw89_screen_data(s);
	char arg[8 + FW89_PHONE_NUMBER_MAX];

	if (index < 0)
		return;
	uint8_t action = c->actions[index];
	switch (action) {
	case CALL:
		dial(&c->of.e);
		break;
	case MESSAGE:
	case ADD:
		snprintf(arg, sizeof(arg), "%s:%s", action == ADD ? "add" : "to", c->of.e.number);
		if (fw89_app_start(action == ADD ? "contacts" : "messages", arg))
			fw89_error_show(fw89_tr("tools.failed"));
		break;
	case DETAILS:
		details(s);
		break;
	case DELETE:
		ask(s, fw89_tr("calls.delete_ask"), who(c->of.name, &c->of.e), delete_one);
		break;
	case DELETE_ALL:
		ask(s, fw89_tr("calls.delete_all_ask"), fw89_tr(lists[c->of.list].title), delete_all);
		break;
	case CONTACTS:
		fw89_app_start("contacts", NULL);
		break;
	default:
		show(c, action - SHOW);
	}
}

static void options(fw89_screen *s) {
	struct calls *c = fw89_screen_data(s);
	const char *items[ACTIONS];
	unsigned n = 0;
	const char *title = fw89_tr("ui.options");

	c->of.list = c->list;
	if (c->n > 0) {
		unsigned i = fw89_list_focused_row(s);
		c->of.e = c->e[i];
		strcpy(c->of.name, c->names[i]);
		title = who(c->of.name, &c->of.e);
		if (c->of.e.number[0]) {
			items[n] = fw89_tr("ui.call"), c->actions[n++] = CALL;
			items[n] = fw89_tr("contacts.message"), c->actions[n++] = MESSAGE;
			if (!c->of.name[0])
				items[n] = fw89_tr("contacts.add_number"), c->actions[n++] = ADD;
		}
		items[n] = fw89_tr("calls.details"), c->actions[n++] = DETAILS;
		items[n] = fw89_tr("calls.delete"), c->actions[n++] = DELETE;
	}
	/* What the left and right keys do. */
	for (unsigned l = 0; l < CALLS_LISTS; l++)
		if (l != c->list)
			items[n] = fw89_tr(lists[l].title), c->actions[n++] = (uint8_t)(SHOW + l);
	if (c->n > 0)
		items[n] = fw89_tr("calls.delete_all"), c->actions[n++] = DELETE_ALL;
	items[n] = fw89_tr("contacts.name"), c->actions[n++] = CONTACTS;
	fw89_sheet(s, title, items, n, 0, chosen);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct calls *c = fw89_screen_data(s);

	if (k->type != FW89_KEY_PRESS)
		return false;
	switch (k->role) {
	case FW89_KEY_ROLE_SOFT_LEFT:
		options(s);
		return true;
	case FW89_KEY_ROLE_LEFT:
		show(c, (c->list + CALLS_LISTS - 1) % CALLS_LISTS);
		return true;
	case FW89_KEY_ROLE_RIGHT:
		show(c, (c->list + 1) % CALLS_LISTS);
		return true;
	case FW89_KEY_ROLE_SEND:
		if (c->n > 0)
			call(s, fw89_list_focused_row(s));
		return true;
	default:
		return false;
	}
}

static const struct fw89_screen_definition def = {
        .id = "calls", .build = build, .row_chosen = call, .key = key};

static int create(fw89_app *app) {
	struct calls *c = calloc(1, sizeof(*c));

	if (!c)
		return -ENOMEM;
	fw89_app_set_data(app, c);
	c->s = fw89_screen_push(app, &def, c);
	return c->s ? 0 : -ENOMEM;
}

static void open_list(fw89_app *app, const char *arg) {
	for (unsigned l = 0; l < CALLS_LISTS; l++)
		if (!strcmp(arg, lists[l].id))
			show(fw89_app_data(app), l);
}

static void destroy(fw89_app *app) {
	free(fw89_app_data(app));
}

const struct fw89_app_definition fw89_app_calls = {.id = "calls",
        .name = "calls.name",
        .icon = FW89_ICON_CLOCK,
        .create = create,
        .open = open_list,
        .destroy = destroy};
