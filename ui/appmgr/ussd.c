/* SPDX-License-Identifier: MIT */
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/sms.h>
#include <fw89/system/ussd.h>
#include <telephony/ussd.h>

#include "ui/core.h"
#include "ui/sounds.h"

/* A USSD session belongs to the dialler, including while another screen covers it, or to the app
   whose number the code was (fw89_call_dial). One that the network opened comes to the front over
   whatever is there; a call stays in front of it. */
static struct {
	uint32_t id, polled;
	fw89_app *app; /* or NULL */
	struct fw89_ussd result;
	char code[FW89_USSD_CODE];
	fw89_screen *editor; /* of the reply, while the user writes it, or NULL */
} session;
static uint32_t network_seen; /* the last session of the network's that was shown */

#define REPLY_MAX 182 /* septets */

static bool live(void) {
	return session.result.status == -EINPROGRESS || session.result.more;
}

static const char *failure(int error) {
	switch (error) {
	case -ENETDOWN:
	case -ENETUNREACH:
	case -ENOTCONN:
		return ui_tr(ui_call_refusal(-ENETUNREACH));
	case -EACCES:
	case -EAGAIN:
		return ui_tr(ui_call_refusal(error));
	case -EPERM:
		return ui_tr("messages.disabled");
	case -EBUSY:
		return ui_tr("ui.ussd_busy");
	case -ETIMEDOUT:
		return ui_tr("ui.ussd_timeout");
	case -ECONNABORTED:
		return ui_tr("ui.ussd_gone");
	case -EILSEQ:
		return ui_tr("ui.ussd_letters");
	case -E2BIG:
		return ui_tr("messages.long");
	default:
		return ui_tr("ui.ussd_failed");
	}
}

static bool from_network(void) {
	return session.id & TELEPHONY_USSD_NETWORK;
}

static void build(fw89_screen *s) {
	const struct fw89_ussd *r = &session.result;
	if (from_network())
		fw89_screen_set_title(s, ui_tr("ui.ussd_network"));
	else
		fw89_title_data(s, session.code);
	if (r->status == -EINPROGRESS) {
		fw89_textview(s, ui_tr("ui.ussd_wait"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, ui_tr("ui.cancel"));
	} else {
		const char *text = r->status ? failure(r->status) : r->text;
		fw89_textview(s, *text ? text : ui_tr("ui.ussd_empty"));
		fw89_screen_set_softkeys(s, r->more ? ui_tr("ui.ussd_reply") : NULL, FW89_ICON_CHECK,
		        ui_tr(r->more ? "ui.cancel" : "ui.done"));
	}
}

static void pending(void) {
	session.polled = ui_ms();
	session.result = (struct fw89_ussd){.status = -EINPROGRESS};
}

static void editor_close(void) {
	fw89_screen *s = session.editor;
	session.editor = NULL;
	if (s)
		ui_screen_drop(s);
}

bool ui_ussd_editor_back(const fw89_screen *s) {
	if (!s || s != session.editor)
		return false;
	editor_close();
	return true;
}

/* The editor closes after it returned true. */
static bool send_reply(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	(void)s;
	int err = *text ? fw89_ussd_reply(session.id, text) : 0;
	if (err) {
		*why = failure(err);
		return false;
	}
	if (*text)
		pending();
	return true;
}

/* The septets, when the text is of the GSM alphabet, which alone can be sent. */
static int septets(const char *text, unsigned *used, unsigned *limit, void *context) {
	(void)context;
	struct fw89_sms_length count;
	int err = fw89_sms_get_length(text, &count);
	if (err && err != -E2BIG)
		return err;
	if (!count.gsm_alphabet)
		return -EINVAL;
	unsigned n = count.units_used;
	*used = n;
	*limit = REPLY_MAX;
	return n > REPLY_MAX ? -E2BIG : 0;
}

/* Most answers are a digit of a menu; # changes to letters. */
static void write_reply(int digit) {
	char text[2] = {digit < 0 ? '\0' : (char)('0' + digit), '\0'};
	struct fw89_editor_definition e = {.title = ui_tr("ui.ussd_reply"),
	        .text = text,
	        .max_characters = REPLY_MAX,
	        .done = send_reply,
	        .start_with_digits = true,
	        .count = septets};
	session.editor = ui_editor_system(&e);
	ui_show_front();
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if (k->type != FW89_KEY_PRESS)
		return false;
	bool send = k->role == FW89_KEY_ROLE_SEND || k->role == FW89_KEY_ROLE_CENTER ||
	            k->role == FW89_KEY_ROLE_SOFT_LEFT;
	int d = fw89_key_digit(k);
	if (session.result.more && (d >= 0 || send)) {
		write_reply(d);
	} else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END || (send && !live())) {
		ui_call_close_dialler();
	} else {
		return false; /* Up and Down scroll the network response. */
	}
	return true;
}

static const struct fw89_screen_definition def = {.id = "ussd", .build = build, .key = key};
static fw89_screen screen = {.def = &def, .sk_icon = FW89_ICON_NONE};

fw89_screen *ui_ussd_screen(void) {
	return !session.id ? NULL : session.editor ? session.editor : &screen;
}

bool ui_ussd_over(const fw89_app *app) {
	return session.id && session.app == app;
}

void ui_ussd_start(const char *code, fw89_app *app) {
	uint32_t id;
	int err = fw89_ussd_start(code, &id);
	if (err) {
		ui_error_show(failure(err));
		return;
	}
	session.id = id;
	session.app = app;
	snprintf(session.code, sizeof(session.code), "%s", code);
	pending();
	screen.text_scroll = 0;
	ui_show_front();
}

void ui_ussd_close(void) {
	if (session.id && live()) {
		int err = fw89_ussd_cancel(session.id);
		if (err && err != -ENOENT && err != -EALREADY)
			ui_error_show(ui_tr("ui.ussd_cancel_failed"));
	}
	editor_close();
	memset(&session, 0, sizeof(session));
}

bool ui_ussd_asked(void) {
	return session.id && from_network() && live();
}

/* The network began: its text shows at once, over anything but a call. */
static void network_began(uint32_t id) {
	struct fw89_ussd result;
	if (id == network_seen || fw89_ussd_get_result(id, &result) || result.status)
		return;
	network_seen = id;
	ui_ussd_close();
	session.id = id;
	session.result = result;
	session.app = ui_ussd_place();
	screen.text_scroll = 0;
	if (ui_test.trace)
		printf("ui: ussd id=%u from the network, more=%u text=%s\n", (unsigned)id,
		        (unsigned)result.more, result.text);
	if (ui_call_shown)
		ui_notice_show(ui_tr("ui.ussd_network"), result.text);
	if (ui_call_shown && !result.more) {
		ui_ussd_close();
		return;
	}
	if (!session.app && !ui_call_shown)
		ui_call_show_ussd();
	ui_power_lit();
	ui_show_front();
	if (ui_front() == &screen)
		ui_rebuild_all();
	if (!ui_call_shown)
		ui_ring_message();
}

void ui_ussd_changed(uint32_t id) {
	if (session.id != id && (id & TELEPHONY_USSD_NETWORK)) {
		network_began(id);
		return;
	}
	if (!session.id || session.id != id || !live())
		return;
	struct fw89_ussd result = {0};
	int err = fw89_ussd_get_result(id, &result);
	if (err)
		result.status = err;
	if (result.status == -EINPROGRESS)
		return;
	if (session.result.more && result.more && !result.status &&
	    !strcmp(result.text, session.result.text))
		return;
	if (ui_test.trace)
		printf("ui: ussd id=%u status=%d more=%u text=%s\n", (unsigned)id, result.status,
		        (unsigned)result.more, result.text);
	session.result = result;
	screen.text_scroll = 0;
	bool written = session.editor != NULL;
	editor_close();
	if (written)
		ui_show_front();
	if (ui_front() == &screen) {
		ui_power_lit();
		ui_rebuild_all();
	}
}

uint32_t ui_ussd_tick(void) {
	/* Recover a dropped bus notification from the service's retained result. */
	if (!session.id || session.result.status != -EINPROGRESS)
		return UI_TICK_NONE;
	if (ui_ms() - session.polled >= 1000) {
		session.polled = ui_ms();
		ui_ussd_changed(session.id);
	}
	if (!session.id || session.result.status != -EINPROGRESS)
		return UI_TICK_NONE;
	uint32_t elapsed = ui_ms() - session.polled;
	return elapsed < 1000 ? 1000 - elapsed : 0;
}
