/* SPDX-License-Identifier: MIT */
/*
 * Settings > SIM and network: the choice of the network and the access point (doc/ui/README.md). The
 * results of a choice are told by the UI core (ui/appmgr/network.c), in front of whatever is shown.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/system/phone.h>

#include "settings.h"

static fw89_screen *choice, *search, *point; /* while they are open */
static unsigned searched;                    /* the state that search shows */

static bool under_way(unsigned state) {
	return state == PHONE_NETWORK_SEARCHING || state == PHONE_NETWORK_LIST || state == PHONE_NETWORK_TRYING;
}

static bool refused(int err) {
	if (err)
		fw89_error_show(fw89_tr(err == -ENETDOWN ? "ui.call_gsm_off" : "phone.not_ready"));
	return err != 0;
}

/* --- Looking for networks ------------------------------------------------------------------- */

static void search_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char name[PHONE_NETWORK_NAME], sub[48];
	struct phone_network n;
	char bars[4];
	(void)s;
	if (phone_network_get(i, &n))
		return;
	snprintf(name, sizeof(name), "%s", n.name);
	snprintf(bars, sizeof(bars), "%u", n.signal);
	r->label = name;
	r->second_line = n.forbidden ? fw89_tr("phone.forbidden") : st_subst(sub, sizeof(sub), "phone.signal", bars);
	r->label_scrolls = true;
}

static void search_build(fw89_screen *s) {
	static char trying[120];
	struct phone_networks now;
	phone_networks(&now);
	search = s;
	searched = now.state;
	fw89_screen_set_title(s, fw89_tr("phone.networks"));
	if (now.state == PHONE_NETWORK_LIST) {
		fw89_screen_set_list(s, now.found, FW89_ROW_DOUBLE, search_row, 0);
		fw89_list_enable_digit_shortcuts(s);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.cancel"));
		return;
	}
	bool tries = now.state == PHONE_NETWORK_TRYING;
	fw89_screen_set_empty_message(s, FW89_ICON_GLOBE,
	        tries ? st_subst(trying, sizeof(trying), "phone.trying", now.last.name) :
	                fw89_tr("phone.searching"),
	        fw89_tr(tries ? "phone.trying_hint" : "phone.searching_hint"));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.cancel"));
}

static void search_activate(fw89_screen *s, unsigned row) {
	struct phone_network n;
	(void)s;
	if (!phone_network_get(row, &n))
		(void)refused(phone_network_choose(&n));
}

/* Back is "Cancel" here. END leaves too, but lets a chosen network go on. */
static bool search_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if (k->type == FW89_KEY_PRESS && k->role == FW89_KEY_ROLE_SOFT_RIGHT)
		(void)phone_network_cancel();
	return false;
}

static void search_destroy(fw89_screen *s) {
	struct phone_networks now;
	(void)s;
	search = NULL;
	phone_networks(&now);
	if (now.state == PHONE_NETWORK_SEARCHING || now.state == PHONE_NETWORK_LIST)
		(void)phone_network_cancel();
}

static const struct fw89_screen_definition search_def = {.id = "network-search",
        .build = search_build,
        .key = search_key,
        .row_chosen = search_activate,
        .destroy = search_destroy};

/* --- By itself or by hand ------------------------------------------------------------------- */

static void choice_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct phone_networks now;
	(void)s;
	phone_networks(&now);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = now.manual == (i == 1);
	r->label = fw89_tr(i ? "phone.by_hand" : "phone.automatic");
	r->second_line = i && now.manual ? phone_summary() : fw89_tr(i ? "phone.by_hand_sub" : "phone.automatic_sub");
	r->second_line_scrolls = true;
}

static void choice_build(fw89_screen *s) {
	struct phone_networks now;
	phone_networks(&now);
	choice = s;
	fw89_screen_set_title(s, fw89_tr("phone.network"));
	fw89_screen_set_list(s, 2, FW89_ROW_DOUBLE, choice_row, now.manual);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void choice_activate(fw89_screen *s, unsigned row) {
	struct phone_networks now;
	fw89_app *app = fw89_screen_app(s);
	phone_networks(&now);
	if (row == 1) {
		if (!under_way(now.state)) {
			struct fw89_status st;
			fw89_status_get(&st);
			if (st.registration == FW89_REG_PIN_REQUIRED) {
				fw89_error_show(fw89_tr("ui.simcode_pin_first"));
				return;
			}
			if (refused(phone_network_search()))
				return;
			phone_networks(&now); /* without a SIM it is over already */
		}
		if (under_way(now.state))
			fw89_screen_push(app, &search_def, NULL);
	} else if (now.manual || under_way(now.state)) {
		if (!refused(phone_network_automatic()))
			fw89_toast_show(fw89_tr("phone.automatic_now"), FW89_ICON_GLOBE);
	}
}

static void choice_destroy(fw89_screen *s) {
	(void)s;
	choice = NULL;
}

static const struct fw89_screen_definition choice_def = {.id = "network", .build = choice_build,
        .row_chosen = choice_activate, .destroy = choice_destroy};

void network_push(fw89_app *app) {
	fw89_screen_push(app, &choice_def, NULL);
}

const char *network_summary(void) {
	static char text[FW89_NETWORK_NAME + 32];
	struct phone_networks now;
	phone_networks(&now);
	snprintf(text, sizeof(text), "%s · %s",
	        fw89_tr(now.manual ? "phone.by_hand" : "phone.automatic_short"), phone_summary());
	return text;
}

void network_changed(void) {
	struct phone_networks now;
	phone_networks(&now);
	if (choice)
		fw89_list_refresh_visible_rows(choice);
	if (!search)
		return;
	if (!under_way(now.state))
		fw89_screen_pop(search);
	else if (now.state != searched)
		fw89_screen_rebuild(search);
}

/* --- The access point ----------------------------------------------------------------------- */

enum { A_NAME, A_USER, A_PASSWORD, A_DEFAULT, A_COUNT };

static unsigned field;

static const char *access_text(void) {
	static struct phone_access a;
	(void)phone_access_get(&a);
	return a.name;
}

const char *access_summary(void) {
	return access_text();
}

static void access_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const labels[] = {
	        "phone.access_name", "phone.access_user", "phone.access_password", "phone.access_default"};
	static struct phone_access a;
	int own = phone_access_get(&a);
	(void)s;
	r->label = fw89_tr(labels[i]);
	r->second_line_scrolls = true;
	if (i == A_NAME)
		r->second_line = a.name;
	else if (i == A_USER)
		r->second_line = a.user[0] ? a.user : fw89_tr("phone.access_none");
	else if (i == A_PASSWORD)
		r->second_line = fw89_tr(a.password[0] ? "phone.access_set" : "phone.access_none");
	else
		r->second_line = fw89_tr(own == 1 ? "phone.access_default_sub" : "phone.access_default_on");
	if (i != A_NAME && i != A_USER)
		r->dimmed = i == A_DEFAULT && own != 1;
	memset(a.password, 0, sizeof(a.password));
}

static void access_build(fw89_screen *s) {
	point = s;
	fw89_screen_set_title(s, fw89_tr("phone.access_point"));
	fw89_screen_set_list(s, A_COUNT, FW89_ROW_DOUBLE, access_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool access_typed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct phone_access a;
	(void)s;
	(void)phone_access_get(&a);
	char *into = field == A_NAME ? a.name : field == A_USER ? a.user : a.password;
	size_t room = field == A_NAME ? sizeof(a.name) : sizeof(a.user);
	if (strlen(text) >= room) {
		*why = fw89_tr("phone.access_long");
		return false;
	}
	bool same = !strcmp(into, text);
	strcpy(into, text);
	int err = same ? 0 : phone_access_set(&a);
	memset(&a, 0, sizeof(a));
	if (err) {
		*why = fw89_tr(err == -EINVAL ? "phone.access_bad" : "phone.access_unsaved");
		return false;
	}
	if (point)
		fw89_list_refresh_visible_rows(point);
	return true;
}

static void default_confirmed(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	if (phone_access_set(NULL))
		fw89_error_show(fw89_tr("phone.access_unsaved"));
	fw89_list_refresh_visible_rows(s);
}

/* Typed anew: the kept one is not shown. */
static void type_password(fw89_app *app) {
	struct fw89_editor_definition def = {.title = fw89_tr("phone.access_password"),
	        .max_characters = PHONE_ACCESS_SECRET - 1,
	        .done = access_typed};
	fw89_secret_push(app, &def, NULL);
}

static void password_chosen(fw89_screen *s, int i) {
	const char *why = NULL;
	if (i == 0)
		type_password(fw89_screen_app(s));
	else if (i == 1 && !access_typed(s, "", &why, NULL))
		fw89_error_show(why);
}

static void access_activate(fw89_screen *s, unsigned row) {
	struct phone_access a;
	fw89_app *app = fw89_screen_app(s);
	int own = phone_access_get(&a);
	struct fw89_editor_definition def = {.kind = FW89_EDITOR_ACCOUNT,
	        .max_characters = row == A_NAME ? PHONE_ACCESS_NAME - 1 : PHONE_ACCESS_SECRET - 1, .done = access_typed};
	field = row;
	if (row == A_NAME || row == A_USER) {
		def.title = fw89_tr(row == A_NAME ? "phone.access_name" : "phone.access_user");
		def.text = row == A_NAME ? a.name : a.user;
		fw89_editor_push(app, &def, NULL);
	} else if (row == A_PASSWORD) {
		const char *items[] = {fw89_tr("phone.edit"), fw89_tr("phone.delete")};
		if (a.password[0])
			fw89_sheet(s, fw89_tr("phone.access_password"), items, 2, 0, password_chosen);
		else
			type_password(app);
	} else if (own == 1) {
		struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
		        .tone = FW89_DIALOG_WARNING,
		        .title = fw89_tr("phone.access_reset"),
		        .text = fw89_tr("phone.access_reset_text"),
		        .accept_label = fw89_tr("phone.access_default"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = default_confirmed};
		fw89_dialog_show(s, &d);
	}
	memset(a.password, 0, sizeof(a.password));
}

static void access_destroy(fw89_screen *s) {
	(void)s;
	point = NULL;
}

static const struct fw89_screen_definition access_def = {.id = "access-point", .build = access_build,
        .row_chosen = access_activate, .destroy = access_destroy};

void access_push(fw89_app *app) {
	fw89_screen_push(app, &access_def, NULL);
}
