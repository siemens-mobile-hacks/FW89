/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/ussd.h>

#include "ui/core.h"

/* A USSD session belongs to the dialler, including while another screen covers it, or to the app
   whose number the code was (fw89_dial). */
static struct {
	uint32_t id, polled;
	fw89_app *app; /* or NULL */
	struct fw89_ussd result;
	char code[FW89_USSD_CODE], reply[FW89_USSD_CODE];
	bool editing, overflow;
} session;

static bool live(void) {
	return session.result.status == -EINPROGRESS || session.result.more;
}

static const char *failure(int error) {
	switch (error) {
	case -ENETDOWN:
	case -ENETUNREACH:
	case -ENOTCONN:
		if (ui_status.registration == FW89_REG_UNREGISTERED)
			return ui_tr(ui_call_refusal(-ENETUNREACH));
		return ui_tr("ui.call_no_network");
	case -EACCES:
	case -EAGAIN:
		return ui_tr(ui_call_refusal(error));
	case -EPERM:
		return ui_tr("messages.disabled");
	case -EBUSY:
		return ui_tr("ui.ussd_busy");
	case -ETIMEDOUT:
		return ui_tr("ui.ussd_timeout");
	default:
		return ui_tr("ui.ussd_failed");
	}
}

static void build(fw89_screen *s) {
	const struct fw89_ussd *r = &session.result;
	fw89_title_data(s, session.code);
	if (session.editing) {
		bool typed = session.reply[0] != 0;
		fw89_textview(s, typed ? session.reply : ui_tr("ui.ussd_input"));
		fw89_softkeys(s, typed ? ui_tr("ui.ussd_send") : NULL,
		        typed ? FW89_ICON_CHECK : FW89_ICON_NONE, ui_tr(typed ? "ui.clear" : "ui.back"));
	} else if (r->status == -EINPROGRESS) {
		fw89_textview(s, ui_tr("ui.ussd_wait"));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, ui_tr("ui.cancel"));
	} else {
		const char *text = r->status ? failure(r->status) : r->text;
		fw89_textview(s, *text ? text : ui_tr("ui.ussd_empty"));
		fw89_softkeys(s, r->more ? ui_tr("ui.ussd_reply") : NULL, FW89_ICON_CHECK,
		        ui_tr(r->more ? "ui.cancel" : "ui.done"));
	}
}

static void pending(void) {
	session.polled = ui_ms();
	session.result = (struct fw89_ussd){.status = -EINPROGRESS};
	session.editing = session.overflow = false;
	session.reply[0] = 0;
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	bool send = k->role == FW89_ROLE_SEND || k->role == FW89_ROLE_CENTER ||
	            k->role == FW89_ROLE_SOFT_LEFT;
	size_t n = strlen(session.reply);
	int d = fw89_key_digit(k);
	if (session.result.more && (d >= 0 || k->code == FW89_KC_STAR || k->code == FW89_KC_HASH)) {
		if (n == sizeof(session.reply) - 1) {
			session.overflow = true;
			ui_toast_show(ui_tr("ui.dial_long"), FW89_ICON_WARNING);
			return true;
		}
		session.editing = true;
		session.reply[n] = d >= 0 ? '0' + d : k->code == FW89_KC_STAR ? '*' : '#';
		session.reply[n + 1] = 0;
	} else if (session.editing && k->role == FW89_ROLE_SOFT_RIGHT) {
		session.overflow = false;
		if (n)
			session.reply[n - 1] = 0;
		else
			session.editing = session.overflow = false;
	} else if (k->role == FW89_ROLE_SOFT_RIGHT || k->role == FW89_ROLE_END ||
	           (send && !live())) {
		ui_call_close_dialler();
		return true;
	} else if (send && session.result.more) {
		if (session.overflow) {
			ui_error_show(ui_tr("ui.dial_long"));
			return true;
		}
		if (!session.editing) {
			session.editing = true;
		} else if (n) {
			int err = fw89_ussd_reply(session.id, session.reply);
			if (err) {
				ui_error_show(failure(err));
				return true;
			}
			pending();
		}
	} else {
		return false; /* Up and Down scroll the network response. */
	}
	s->text_scroll = 0;
	ui_rebuild_all();
	return true;
}

static const struct fw89_screen_def def = {.id = "ussd", .build = build, .key = key};
static fw89_screen screen = {.def = &def, .sk_icon = FW89_ICON_NONE};

fw89_screen *ui_ussd_screen(void) {
	return session.id ? &screen : NULL;
}

bool ui_ussd_over(const fw89_app *app) {
	return session.id && session.app == app;
}

void ui_ussd_start(const char *code, fw89_app *app) {
	uint32_t id;
	int err = fw89_ussd_send(code, &id);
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
	memset(&session, 0, sizeof(session));
}

void ui_ussd_changed(uint32_t id) {
	if (!session.id || session.id != id || !live())
		return;
	struct fw89_ussd result = {0};
	int err = fw89_ussd_get(id, &result);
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
	session.editing = session.overflow = false;
	session.reply[0] = 0;
	screen.text_scroll = 0;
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
