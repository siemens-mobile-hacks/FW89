/* SPDX-License-Identifier: MIT */
/* The list of contacts (fw89/contacts.h, fw89_contact_picker_push; doc/ui/README.md, "Contacts"): the
 * Contacts app's first screen, and what other apps choose a number from. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/contacts.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

#define QUERY_MAX 16

struct pick {
	struct fw89_contact_picker def;
	char title[64], query[QUERY_MAX + 1];
	void *ctx;
	uint32_t *ids;
	unsigned n;
	int count, err;
	uint32_t generation;
	bool top; /* the next build focuses the first contact, for a new search */
	uint32_t wanted; /* the next build focuses this one; or 0 */
	struct fw89_contact chosen;
	uint8_t slots[FW89_CONTACT_MAX_NUMBERS];
};

static struct pick *pick_of(fw89_screen *s) {
	return fw89_screen_data(s);
}

static void search(struct pick *p) {
	p->n = 0;
	p->generation = fw89_contact_generation();
	p->count = fw89_contact_count();
	p->err = p->count < 0 ? p->count : 0;
	free(p->ids);
	p->ids = NULL;
	if (p->count <= 0)
		return;
	p->ids = malloc((unsigned)p->count * sizeof(*p->ids));
	int n = p->ids ? fw89_contact_search(p->query, p->ids, (unsigned)p->count) : -ENOMEM;
	if (n < 0)
		p->err = n;
	else
		p->n = (unsigned)n;
}

static uint32_t focused(fw89_screen *s) {
	struct pick *p = pick_of(s);
	unsigned i = fw89_list_focused_row(s);
	return i < p->n ? p->ids[i] : 0;
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static struct fw89_contact c;
	struct pick *p = pick_of(s);
	r->label = i >= p->n || fw89_contact_get(p->ids[i], &c) ? "" : c.name;
	r->icon = FW89_ICON_USER;
	r->label_scrolls = true;
}

/* The digits typed; of more than fit beside the title, the last ones. */
static const char *pill(const struct pick *p, const char *title) {
	static char text[QUERY_MAX + 4];
	const char *q = p->query;
	int room = fw89_theme_size(FW89_SIZE_SCREEN_W) - 5 * fw89_theme_size(FW89_SIZE_SIDE_PADDING) -
	           fw89_text_part_width(FW89_TEXT_TITLE, title, strlen(title));
	snprintf(text, sizeof(text), "%s", q);
	while (q[0] && q[1] && fw89_text_part_width(FW89_TEXT_CAPTION_STRONG, text, strlen(text)) > room)
		snprintf(text, sizeof(text), "...%s", ++q);
	return q[0] ? text : NULL;
}

static void find(const struct pick *p, uint32_t id, unsigned *focus) {
	for (unsigned i = 0; i < p->n; i++)
		if (p->ids[i] == id)
			*focus = i;
}

static void build(fw89_screen *s) {
	struct pick *p = pick_of(s);
	unsigned focus = p->top ? 0 : fw89_list_focused_row(s);
	if (p->generation != fw89_contact_generation()) {
		/* The same contact stays focused, wherever it is now. */
		uint32_t id = focused(s);
		search(p);
		find(p, id, &focus);
	}
	find(p, p->wanted, &focus);
	p->top = false;
	p->wanted = 0;
	const char *title = p->title[0] ? p->title : fw89_tr("contacts.name");
	fw89_screen_set_title(s, title);
	fw89_screen_set_title_badge(s, pill(p, title));
	const char *left = p->def.options ? fw89_tr("ui.options") : NULL;
	const char *right =
	        fw89_tr(p->query[0] ? "ui.clear" : p->def.options ? "ui.back" : "ui.cancel");
	if (!p->n) {
		if (p->err)
			fw89_screen_set_empty_message(s, FW89_ICON_WARNING | FW89_ICON_FILL, fw89_tr("contacts.unreadable"), NULL);
		else if (p->query[0])
			fw89_screen_set_empty_message(s, FW89_ICON_USER, fw89_tr("contacts.none_found"), NULL);
		else
			fw89_screen_set_empty_message(s, FW89_ICON_USER, fw89_tr("contacts.none"),
			        p->def.options ? fw89_tr("contacts.none_hint") : NULL);
		fw89_screen_set_softkeys(s, left, FW89_ICON_NONE, right);
		return;
	}
	fw89_screen_set_list(s, p->n, FW89_ROW_SINGLE, row, 0);
	fw89_list_set_focused_row(s, focus < p->n ? focus : p->n - 1);
	fw89_screen_set_softkeys(s, left, FW89_ICON_CHECK, right);
}

static void finish(fw89_screen *s, const char *number) {
	struct pick *p = pick_of(s);
	if (p->def.chosen && p->def.chosen(s, &p->chosen, number, p->ctx))
		fw89_screen_pop(s);
}

static void number_chosen(fw89_screen *s, int i) {
	struct pick *p = pick_of(s);
	if (i >= 0)
		finish(s, p->chosen.numbers[p->slots[i]].number);
}

static void activate(fw89_screen *s, unsigned i) {
	struct pick *p = pick_of(s);
	if (i >= p->n || fw89_contact_get(p->ids[i], &p->chosen))
		return;
	if (p->def.whole_contact) {
		finish(s, NULL);
		return;
	}
	const char *items[FW89_CONTACT_MAX_NUMBERS];
	unsigned n = 0;
	for (unsigned k = 0; k < FW89_CONTACT_MAX_NUMBERS; k++)
		if (p->chosen.numbers[k].number[0]) {
			items[n] = p->chosen.numbers[k].number;
			p->slots[n++] = (uint8_t)k;
		}
	if (!n)
		fw89_toast_show(fw89_tr("contacts.no_number"), FW89_ICON_INFO);
	else if (n == 1)
		finish(s, items[0]);
	else
		fw89_sheet(s, p->chosen.name, items, n, 0, number_chosen);
}

static void set_query(fw89_screen *s, size_t len, int digit) {
	struct pick *p = pick_of(s);
	if (digit >= 0)
		p->query[len++] = (char)('0' + digit);
	p->query[len] = 0;
	search(p);
	p->top = true;
	fw89_screen_rebuild(s);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct pick *p = pick_of(s);
	size_t len = strlen(p->query);
	int d = fw89_key_digit(k);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (d >= 0) {
		if (len < QUERY_MAX && p->count > 0)
			set_query(s, len, d);
		return true;
	}
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_RIGHT:
			if (!len)
				return false;
			set_query(s, len - 1, -1);
			return true;
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (p->def.options)
				p->def.options(s, focused(s), p->ctx);
			return p->def.options != NULL;
		case FW89_KEY_ROLE_SEND:
			if (p->def.send && focused(s))
				p->def.send(s, focused(s), p->ctx);
			return p->def.send != NULL;
		default:
			return false;
	}
}

static void destroy(fw89_screen *s) {
	struct pick *p = pick_of(s);
	free(p->ids);
	free(p);
}

static const struct fw89_screen_definition screen = {.id = "contacts",
        .build = build,
        .key = key,
        .row_chosen = activate,
        .destroy = destroy};

void fw89_contact_picker_focus(fw89_screen *s, uint32_t id) {
	pick_of(s)->wanted = id;
}

static void set_aside(void) {
	char path[128], shown[160], text[320];
	if (fw89_contact_set_aside_damaged_file(path, sizeof(path)))
		return;
	fw89_folder_display(shown, sizeof(shown), path);
	snprintf(text, sizeof(text), "%s\n%s", fw89_tr("contacts.damaged"), shown);
	fw89_error_show(text);
}

fw89_screen *fw89_contact_picker_push(fw89_app *app, const struct fw89_contact_picker *def, void *ctx) {
	struct pick *p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	p->def = *def;
	p->ctx = ctx;
	snprintf(p->title, sizeof(p->title), "%s", def->title ? def->title : "");
	search(p);
	if (p->err == -EBADMSG) {
		set_aside();
		search(p);
	}
	fw89_screen *s = fw89_screen_push(app, &screen, p);
	if (!s) {
		free(p->ids);
		free(p);
	}
	return s;
}
