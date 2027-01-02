/* SPDX-License-Identifier: MIT */
/*
 * Settings > SIM and network: the SIM's codes and its fixed dialling (doc/ui/README.md). The network
 * and the access point are network.c.
 *
 * A PIN2 goes to the SIM only as the user typed it, once. Fixed dialling is tried without one first:
 * the SIM remembers a right one until its reset, and asking without it costs no try.
 */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <fw89/system/sim.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "settings.h"

#define CODE_MAX 8
#define WAIT_MS  20000

/* --- What is on its way to the SIM ---------------------------------------------------------- */

static fw89_app *app;
static fw89_screen *page, *codes, *fixed; /* while they are open */
static int late;

static struct {
	bool waiting;
	bool switches, on; /* fixed dialling itself, else a place of its list */
	bool typed;        /* with a PIN2 */
	unsigned place;
	char name[FW89_FDN_NAME], number[FW89_FDN_NUMBER];
} fdn;
static int code_op = -1; /* the one that waits for its answer */

static struct {
	int op;
	unsigned step;
	fw89_screen *screens[3];
	char now[CODE_MAX + 1], next[CODE_MAX + 1];
} ask;

static void refresh(void) {
	if (page)
		fw89_list_refresh_visible_rows(page);
	if (codes)
		fw89_list_refresh_visible_rows(codes);
	if (fixed)
		fw89_list_refresh_visible_rows(fixed);
}

static void forget_codes(void) {
	memset(ask.now, 0, sizeof(ask.now));
	memset(ask.next, 0, sizeof(ask.next));
}

static void too_late(void *ctx) {
	(void)ctx;
	late = 0;
	code_op = -1;
	fdn.waiting = false;
	fw89_error_show(fw89_tr("ui.pin_failed"));
	refresh();
}

static void close_prompts(void *ctx);

static void answered(void) {
	close_prompts(NULL); /* before a question covers them */
	fw89_timer_stop(late);
	late = 0;
	code_op = -1;
	fdn.waiting = false;
}

static void wait_for_sim(void) {
	fw89_timer_stop(late);
	late = fw89_timer_start_once(app, WAIT_MS, too_late, NULL);
}

static bool busy(void) {
	return code_op >= 0 || fdn.waiting;
}

static const char *common_refusal(int err) {
	switch (err) {
	case -ENETDOWN:
		return "ui.call_gsm_off";
	case -ENODEV:
	case -ENOTCONN:
	case -ENOSYS:
		return "ui.simcode_no_sim";
	case -EAGAIN:
		return "phone.reading";
	case -ENOTSUP:
		return "phone.fixed_none";
	case -EBUSY: {
		struct fw89_status st;
		fw89_status_get(&st);
		return st.registration == FW89_REG_PIN_REQUIRED ? "ui.simcode_pin_first" : "ui.ussd_busy";
	}
	default:
		return "ui.pin_failed";
	}
}

static void tell(const char *one, const char *many, unsigned tries) {
	char buf[200];
	fw89_error_show(tries ? fw89_trn(many, (int)tries, buf, sizeof(buf)) : fw89_tr(one));
}

/* --- Typing codes --------------------------------------------------------------------------- */

static bool good(const char *text, size_t min) {
	size_t n = strlen(text);
	return n >= min && n <= CODE_MAX && strspn(text, "0123456789") == n;
}

static void ask_push(const char *title, bool (*done)(fw89_screen *, const char *, const char **, void *)) {
	struct fw89_editor_definition def = {
	        .title = fw89_tr(title), .max_characters = CODE_MAX, .done = done, .start_with_digits = true};
	fw89_secret_push(app, &def, NULL);
}

static void close_prompts(void *ctx) {
	(void)ctx;
	while (ask.step)
		fw89_screen_pop(ask.screens[--ask.step]);
}

static bool only_asks(int op) {
	return op == FW89_SIM_PIN_ON || op == FW89_SIM_PIN_OFF;
}

static const char *code_refusal(int op, int err) {
	if (err != -EPERM)
		return common_refusal(err);
	switch (op) {
	case FW89_SIM_CHANGE_PIN2:
		return "phone.pin2_blocked";
	case FW89_SIM_UNBLOCK_PIN2:
		return "ui.simcode_puk2_blocked";
	case FW89_SIM_CHANGE_PIN:
		return "ui.simcode_pin_off";
	default:
		return "ui.pin_failed";
	}
}

static bool code_typed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	static const char *const next[] = {"ui.puk_new_title", "phone.pin2_new", "phone.pin2_new"};
	static const char *const again[] = {
	        "ui.puk_repeat_title", "phone.pin2_repeat", "phone.pin2_repeat"};
	/* Back from a later prompt: this one is on top again. */
	for (unsigned i = 0; i < 3; i++)
		if (ask.screens[i] == s)
			ask.step = i;
	bool puk2 = ask.op == FW89_SIM_UNBLOCK_PIN2 && ask.step == 0;

	if (!good(text, puk2 ? 8 : 4)) {
		*why = fw89_tr(puk2 ? "phone.puk2_short" : "phone.code_short");
		return false;
	}
	ask.screens[ask.step] = s;
	if (ask.step == 0)
		strcpy(ask.now, text);
	else if (ask.step == 1)
		strcpy(ask.next, text);
	else if (strcmp(ask.next, text)) {
		*why = fw89_tr("phone.differ");
		return false;
	}
	if (!only_asks(ask.op) && ask.step < 2) {
		ask.step++;
		ask.screens[ask.step] = NULL;
		ask_push(ask.step == 1 ? next[ask.op] : again[ask.op], code_typed);
		return true; /* not the top any more: it stays for Back */
	}
	int err = fw89_sim_change_code(
	        (enum fw89_sim_code)ask.op, ask.now, only_asks(ask.op) ? NULL : ask.next);
	forget_codes();
	if (err) {
		fw89_error_show(fw89_tr(code_refusal(ask.op, err)));
	} else {
		code_op = ask.op;
		wait_for_sim();
		fw89_toast_show(fw89_tr("ui.pin_checking"), FW89_ICON_SIM_CARD);
	}
	if (ask.step)
		fw89_timer_start_once(app, 1, close_prompts, NULL);
	return true;
}

static void ask_code(int op) {
	static const char *const titles[] = {
	        "phone.pin_now", "phone.pin2_now", "phone.puk2_now", "phone.pin_now", "phone.pin_now"};
	forget_codes();
	memset(ask.screens, 0, sizeof(ask.screens));
	ask.op = op;
	ask.step = 0;
	ask_push(titles[op], code_typed);
}

/* --- SIM codes ------------------------------------------------------------------------------ */

enum { C_ASK, C_PIN, C_PIN2, C_PUK2, C_COUNT };

static int lock_state(struct fw89_sim_lock *l) {
	int err = fw89_sim_get_lock_state(l);
	struct fw89_status st;
	fw89_status_get(&st);
	return err ? err : st.registration == FW89_REG_PIN_REQUIRED ? -EBUSY : 0;
}

static const char *tries_text(int tries, char *buf, size_t len) {
	if (tries < 0)
		return NULL;
	return tries ? fw89_trn("ui.pin_tries", tries, buf, len) : fw89_tr("phone.blocked");
}

static void codes_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const labels[] = {
	        "phone.ask_pin", "phone.change_pin", "phone.change_pin2", "phone.unblock_pin2"};
	static char sub[C_COUNT][48];
	struct fw89_sim_lock l;
	(void)s;
	if (fw89_sim_get_lock_state(&l))
		l = (struct fw89_sim_lock){-1, -1, -1, -1, -1, -1};
	r->label = fw89_tr(labels[i]);
	if (i == C_ASK) {
		r->kind = FW89_ROW_SINGLE;
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = l.pin_on == 1;
		return;
	}
	if (i == C_PIN && l.pin_on == 0) {
		r->kind = FW89_ROW_DOUBLE;
		r->second_line = fw89_tr("phone.pin_off");
		r->dimmed = true;
		return;
	}
	r->second_line = tries_text(i == C_PIN ? l.pin_tries : i == C_PIN2 ? l.pin2_tries : l.puk2_tries,
	        sub[i], sizeof(sub[i]));
	r->kind = r->second_line ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
}

static void message(fw89_screen *s, const char *key) {
	fw89_textview(s, fw89_tr(key));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void codes_build(fw89_screen *s) {
	struct fw89_sim_lock l;
	int err = lock_state(&l);
	codes = NULL;
	fw89_screen_set_title(s, fw89_tr("phone.codes"));
	if (err) {
		message(s, common_refusal(err));
		return;
	}
	codes = s;
	fw89_screen_set_list(s, C_COUNT, FW89_ROW_MIXED, codes_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void codes_activate(fw89_screen *s, unsigned row) {
	struct fw89_sim_lock l;
	(void)s;
	int err = lock_state(&l);
	if (!err && busy())
		err = -EBUSY;
	if (err) {
		fw89_error_show(fw89_tr(common_refusal(err)));
	} else if (row == C_ASK && l.pin_on < 0) {
		fw89_error_show(fw89_tr("phone.reading"));
	} else if (row == C_ASK) {
		ask_code(l.pin_on ? FW89_SIM_PIN_OFF : FW89_SIM_PIN_ON);
	} else if (row == C_PIN && l.pin_on == 0) {
		fw89_error_show(fw89_tr("ui.simcode_pin_off"));
	} else if (row == C_PIN2 && l.pin2_tries == 0) {
		fw89_error_show(fw89_tr("phone.pin2_blocked"));
	} else if (row == C_PUK2 && l.puk2_tries == 0) {
		fw89_error_show(fw89_tr("ui.simcode_puk2_blocked"));
	} else if (row == C_PUK2 && l.pin2_tries > 0) {
		fw89_error_show(fw89_tr("phone.pin2_not_blocked"));
	} else {
		ask_code(row == C_PIN ? FW89_SIM_CHANGE_PIN :
		         row == C_PIN2 ? FW89_SIM_CHANGE_PIN2 : FW89_SIM_UNBLOCK_PIN2);
	}
}

static void codes_destroy(fw89_screen *s) {
	(void)s;
	codes = NULL;
}

static const struct fw89_screen_definition codes_def = {.id = "sim-codes", .build = codes_build,
        .row_chosen = codes_activate, .destroy = codes_destroy};

/* --- Fixed dialling ------------------------------------------------------------------------- */

#define F_FIRST 2 /* the switch and the caption above the numbers */

static uint8_t places[250]; /* taken ones; a SIM's record number is a byte */
static unsigned n_places, free_place;
static char row_name[FW89_FDN_NAME], row_number[FW89_FDN_NUMBER];

static bool fdn_on(void) {
	struct fw89_sim_lock l;
	return !fw89_sim_get_lock_state(&l) && l.fdn == 1;
}

/* 0, or why there is no list. */
static int read_places(void) {
	int n = fw89_sim_fixed_dialing_count();
	n_places = free_place = 0;
	for (int i = 1; i <= n && n_places < sizeof(places); i++) {
		if (fw89_sim_fixed_dialing_get_entry((unsigned)i, row_name, row_number) < 0)
			continue;
		if (row_number[0] || row_name[0])
			places[n_places++] = (uint8_t)i;
		else if (!free_place)
			free_place = (unsigned)i;
	}
	return n < 0 ? n : 0;
}

static void send_fdn(const char *pin2);

static bool pin2_typed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	if (!good(text, 4)) {
		*why = fw89_tr("phone.code_short");
		return false;
	}
	send_fdn(text);
	return true;
}

static const char *fdn_refusal(int err) {
	switch (err) {
	case -EPERM:
		return "phone.pin2_blocked";
	case -E2BIG:
		return "phone.number_long";
	case -ENAMETOOLONG:
		return "phone.name_long";
	case -EINVAL:
		return "phone.number_bad";
	case -EACCES:
		return "ui.pin_failed";
	default:
		return common_refusal(err);
	}
}

static int fdn_request(const char *pin2) {
	int err = fdn.switches ? fw89_sim_fixed_dialing_set_enabled(fdn.on, pin2) :
	                         fw89_sim_fixed_dialing_set_entry(fdn.place, fdn.name, fdn.number, pin2);
	if (!err) {
		fdn.waiting = true;
		fdn.typed = pin2 != NULL;
		wait_for_sim();
	}
	return err;
}

static void send_fdn(const char *pin2) {
	int err = fdn_request(pin2);
	if (err)
		fw89_error_show(fw89_tr(fdn_refusal(err)));
}

static bool name_typed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	snprintf(fdn.name, sizeof(fdn.name), "%s", text);
	int err = busy() ? -EBUSY : fdn_request(NULL);
	if (err) {
		*why = fw89_tr(fdn_refusal(err));
		return false;
	}
	fw89_timer_start_once(app, 1, close_prompts, NULL);
	return true;
}

static bool number_typed(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	const char *digits = text + (text[0] == '+');
	size_t n = strlen(digits);
	if (!n || n > 20 || strspn(digits, "0123456789*#?") != n) {
		*why = fw89_tr(n > 20 ? "phone.number_long" : "phone.number_bad");
		return false;
	}
	snprintf(fdn.number, sizeof(fdn.number), "%s", text);
	ask.screens[0] = s;
	ask.step = 1;
	struct fw89_editor_definition def = {.kind = FW89_EDITOR_TEXT | FW89_EDITOR_OPTIONAL,
	        .title = fw89_tr("phone.fixed_name"),
	        .text = fdn.name,
	        .max_characters = FW89_FDN_NAME / 2, .done = name_typed};
	fw89_editor_push(app, &def, NULL);
	return true; /* stays below for Back */
}

static void edit_place(unsigned place) {
	fdn.switches = false;
	fdn.place = place;
	int cut = fw89_sim_fixed_dialing_get_entry(place, fdn.name, fdn.number);
	if (cut < 0) {
		fw89_error_show(fw89_tr(common_refusal(cut)));
		return;
	}
	struct fw89_editor_definition def = {.title = fw89_tr("phone.fixed_number"), .text = fdn.number,
	        .max_characters = 21, .done = number_typed};
	fw89_number_push(app, &def, NULL);
}

static void switch_confirmed(fw89_screen *s, bool yes) {
	(void)s;
	if (yes)
		send_fdn(NULL);
}

static void delete_confirmed(fw89_screen *s, bool yes) {
	(void)s;
	if (!yes)
		return;
	fdn.switches = false;
	fdn.name[0] = fdn.number[0] = '\0';
	send_fdn(NULL);
}

static void fixed_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == 0) {
		r->kind = FW89_ROW_SINGLE;
		r->label = fw89_tr("phone.fixed");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = fdn_on();
	} else if (i == 1) {
		r->kind = FW89_ROW_SECTION;
		r->label = fw89_tr("phone.fixed_list");
	} else if (i - F_FIRST < n_places) {
		int cut = fw89_sim_fixed_dialing_get_entry(places[i - F_FIRST], row_name, row_number);
		if (cut < 0)
			row_name[0] = row_number[0] = '\0';
		r->kind = row_name[0] ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE;
		r->label_scrolls = true;
		r->second_line_scrolls = true;
		r->dimmed = cut;
		r->label = row_name[0] ? row_name : row_number;
		r->second_line = cut == 1 ? fw89_tr("phone.fixed_cut") : row_name[0] ? row_number : NULL;
	} else {
		r->kind = FW89_ROW_SINGLE;
		r->label = fw89_tr(free_place ? "phone.fixed_add" : "phone.fixed_full");
		r->dimmed = !(free_place);
		r->icon = free_place ? FW89_ICON_PENCIL_SIMPLE : FW89_ICON_NONE;
	}
}

static void fixed_build(fw89_screen *s) {
	int err = read_places();
	fixed = s;
	fw89_screen_set_title(s, fw89_tr("phone.fixed"));
	if (err) {
		message(s, common_refusal(err));
		return;
	}
	unsigned focus = fw89_list_focused_row(s);
	fw89_screen_set_list(s, F_FIRST + n_places + 1, FW89_ROW_MIXED, fixed_row, focus);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void fixed_changed(void) {
	if (fixed)
		fw89_screen_rebuild(fixed);
}

enum { A_EDIT, A_DELETE, A_ADD };

static int entry_at(unsigned row) {
	return row >= F_FIRST && row - F_FIRST < n_places ? places[row - F_FIRST] : 0;
}

static void ask_delete(fw89_screen *s) {
	struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("phone.fixed_delete"),
	        .subject = row_name[0] ? row_name : row_number,
	        .accept_label = fw89_tr("phone.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = delete_confirmed};
	fw89_dialog_show(s, &d);
}

static void chosen(fw89_screen *s, int i) {
	int place = entry_at(fw89_list_focused_row(s));
	int action = place ? i : A_ADD;
	if (i < 0)
		return;
	if (action == A_ADD) {
		edit_place(free_place);
	} else if (action == A_EDIT) {
		edit_place((unsigned)place);
	} else {
		fdn.place = (unsigned)place;
		fw89_sim_fixed_dialing_get_entry(fdn.place, row_name, row_number);
		ask_delete(s);
	}
}

static void options(fw89_screen *s) {
	const char *items[3];
	unsigned n = 0;
	int place = entry_at(fw89_list_focused_row(s));
	if (place) {
		items[n++] = fw89_tr("phone.edit");
		items[n++] = fw89_tr("phone.delete");
		fw89_sim_fixed_dialing_get_entry((unsigned)place, row_name, row_number);
	}
	if (free_place)
		items[n++] = fw89_tr("phone.fixed_add");
	if (n)
		fw89_sheet(s, !place ? fw89_tr("phone.fixed") : row_name[0] ? row_name : row_number, items,
		        n, 0, chosen);
}

static void switch_fixed(fw89_screen *s) {
	fdn.switches = true;
	fdn.on = !fdn_on();
	if (!fdn.on || n_places) {
		send_fdn(NULL);
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = fw89_tr("phone.fixed_empty_title"),
	        .text = fw89_tr("phone.fixed_empty_text"),
	        .accept_label = fw89_tr("phone.switch_on"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = switch_confirmed};
	fw89_dialog_show(s, &d);
}

static bool fixed_busy(void) {
	if (busy())
		fw89_error_show(fw89_tr("ui.ussd_busy"));
	return busy();
}

static void fixed_activate(fw89_screen *s, unsigned row) {
	if (fixed_busy())
		return;
	if (row == 0)
		switch_fixed(s);
	else if (entry_at(row))
		options(s);
	else if (free_place)
		edit_place(free_place);
}

static bool fixed_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	if (!fixed_busy())
		options(s);
	return true;
}

static void fixed_destroy(fw89_screen *s) {
	(void)s;
	fixed = NULL;
}

static const struct fw89_screen_definition fixed_def = {.id = "fixed-dialling", .build = fixed_build,
        .key = fixed_key, .row_chosen = fixed_activate, .destroy = fixed_destroy};

/* --- The SIM's answers ---------------------------------------------------------------------- */

static void code_answered(int op, int result, unsigned tries) {
	static const char *const done[] = {"ui.simcode_pin_done", "ui.simcode_pin2_done",
	        "ui.simcode_puk2_done", "phone.ask_on", "phone.ask_off"};
	bool pin2 = op == FW89_SIM_CHANGE_PIN2, puk2 = op == FW89_SIM_UNBLOCK_PIN2;

	answered();
	if (result == FW89_PIN_OK)
		fw89_toast_show(fw89_tr(done[op]), FW89_ICON_SIM_CARD);
	else if (result == FW89_PIN_WRONG)
		tell(pin2 ? "ui.simcode_pin2_wrong" : puk2 ? "ui.simcode_puk2_wrong" : "ui.pin_wrong",
		        pin2 ? "ui.simcode_pin2_tries" :
		        puk2 ? "ui.simcode_puk2_tries" :
		               "ui.simcode_pin_tries",
		        tries);
	else if (result == FW89_PIN_BLOCKED && (pin2 || puk2))
		fw89_error_show(fw89_tr(pin2 ? "phone.pin2_blocked" : "ui.simcode_puk2_blocked"));
	else if (result == FW89_PIN_ERROR)
		tell("ui.pin_failed", "ui.pin_failed_tries", tries);
	/* The PIN blocked: the system asks for the PUK by itself. */
}

static void fdn_answered(int result, unsigned tries) {
	bool typed = fdn.typed;

	answered();
	if (result == FW89_PIN_OK) {
		fw89_toast_show(fw89_tr(fdn.switches ? fdn.on ? "phone.fixed_on" : "phone.fixed_off" :
		                   fdn.number[0] ? "phone.fixed_saved" : "phone.fixed_deleted"),
		        FW89_ICON_SIM_CARD);
	} else if (result == FW89_PIN_BLOCKED) {
		fw89_error_show(fw89_tr("phone.pin2_blocked"));
	} else if (result == FW89_PIN_ERROR) {
		fw89_error_show(fw89_tr("phone.fixed_failed"));
	} else {
		/* Asked for, or typed wrong: what the user entered is still there. */
		ask_push("phone.pin2_now", pin2_typed);
		if (typed)
			tell("ui.simcode_pin2_wrong", "ui.simcode_pin2_tries", tries);
	}
	fixed_changed();
}

void phone_event(const struct fw89_event *ev) {
	if (ev->type == FW89_EVENT_NETWORK) {
		network_changed();
		refresh();
	}
}

void phone_sim_event(const struct fw89_system_event *ev, void *ctx) {
	(void)ctx;
	if (ev->type != FW89_SYSTEM_EVENT_SIM_CODE)
		return;
	int op = ev->action;
	if (op <= FW89_SIM_PIN_OFF && op == code_op)
		code_answered(op, ev->result, ev->tries_left);
	else if (op > FW89_SIM_PIN_OFF && fdn.waiting)
		fdn_answered(ev->result, ev->tries_left);
	refresh();
}

/* --- The page ------------------------------------------------------------------------------- */

enum { P_NETWORK, P_ACCESS, P_ANSWER, P_CODES, P_FIXED, P_COUNT };

const char *phone_summary(void) {
	static char name[FW89_NETWORK_NAME], provider[FW89_NETWORK_NAME];
	struct fw89_status st;
	struct fw89_sim_lock l;
	fw89_status_get(&st);
	if (st.registration == FW89_REG_RADIO_OFF)
		return fw89_tr("phone.off");
	if (st.registration == FW89_REG_OFF)
		return fw89_tr(fw89_sim_get_lock_state(&l) == -ENETDOWN ? "phone.off" : "phone.no_sim");
	return !fw89_network_name(name, provider) && name[0] ? name : fw89_tr("phone.no_network");
}

static const char *fixed_state(void) {
	struct fw89_sim_lock l;
	switch (lock_state(&l)) {
	case 0:
		return l.fdn < 0 ? "settings.unknown" : l.fdn ? "phone.on" : "phone.is_off";
	case -ENOTSUP:
		return "phone.is_off";
	case -EBUSY:
		return "ui.simcode_pin_first";
	case -ENETDOWN:
		return "phone.off";
	case -ENODEV:
		return "phone.no_sim";
	default:
		return "settings.unknown";
	}
}

static void page_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const labels[] = {"phone.network", "phone.access_point",
	        "phone.auto_answer", "phone.codes", "phone.fixed"};
	(void)s;
	r->kind = FW89_ROW_DOUBLE;
	r->tail = FW89_ROW_TAIL_ARROW;
	r->label = fw89_tr(labels[i]);
	switch (i) {
	case P_NETWORK:
		r->second_line = network_summary();
		r->second_line_scrolls = true;
		break;
	case P_ACCESS:
		r->second_line = access_summary();
		r->second_line_scrolls = true;
		break;
	case P_ANSWER:
		r->second_line = fw89_tr("phone.auto_answer_sub");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = st_get(FW89_SYSTEM_SETTING_AUTO_ANSWER) != 0;
		break;
	case P_CODES:
		r->second_line = fw89_tr("phone.codes_sub");
		break;
	default:
		r->second_line = fw89_tr(fixed_state());
		break;
	}
}

static void page_build(fw89_screen *s) {
	page = s;
	fw89_screen_set_title(s, fw89_tr("phone.name"));
	fw89_screen_set_list(s, P_COUNT, FW89_ROW_MIXED, page_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

void phone_codes_push(fw89_app *a) {
	fw89_screen_push(a, &codes_def, NULL);
}

void phone_fixed_push(fw89_app *a) {
	fw89_screen_push(a, &fixed_def, NULL);
}

static void page_activate(fw89_screen *s, unsigned row) {
	switch (row) {
	case P_NETWORK:
		network_push(app);
		break;
	case P_ACCESS:
		access_push(app);
		break;
	case P_ANSWER:
		st_set(FW89_SYSTEM_SETTING_AUTO_ANSWER, !st_get(FW89_SYSTEM_SETTING_AUTO_ANSWER));
		fw89_list_refresh_visible_rows(s);
		break;
	case P_CODES:
		phone_codes_push(app);
		break;
	default:
		phone_fixed_push(app);
		break;
	}
}

static void page_destroy(fw89_screen *s) {
	(void)s;
	page = NULL;
}

static const struct fw89_screen_definition page_def = {
        .id = "phone", .build = page_build, .row_chosen = page_activate, .destroy = page_destroy};

void phone_push(fw89_app *a) {
	fw89_screen_push(a, &page_def, NULL);
}

void phone_start(fw89_app *a) {
	app = a;
	codes = fixed = page = NULL;
	late = 0;
	code_op = -1;
	fdn.waiting = false;
	ask.step = 0;
	forget_codes();
}
