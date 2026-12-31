/* SPDX-License-Identifier: MIT */
/*
 * The dialler's codes for the SIM's PINs (TS 22.030 6.6.2; doc/ui/README.md, "Calls"):
 *   **04*PIN*new*new#   **042*PIN2*new*new#   **05*PUK*new*new#   **052*PUK2*new*new#
 * Whatever begins like one stays in the phone. Only a complete one goes to the SIM, once.
 */
#include <fw89/system/sim.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <telephony/telephony.h>

#include "ui/core.h"

static const struct code {
	const char *start;
	uint8_t first; /* the digits of the code in the first place: at least */
	int8_t op;     /* enum fw89_sim_code, or -1: the PUK, fw89_sim_unblock_pin() */
	const char *form;
} codes[] = {
        {"**04*", 4, FW89_SIM_CHANGE_PIN, "ui.simcode_pin_form"},
        {"**042*", 4, FW89_SIM_CHANGE_PIN2, "ui.simcode_pin2_form"},
        {"**05*", 8, -1, "ui.simcode_puk_form"},
        {"**052*", 8, FW89_SIM_UNBLOCK_PIN2, "ui.simcode_puk2_form"},
};

#define WAIT_MS 15000

static bool waiting, waiting_puk;
static uint32_t asked_ms;

bool ui_sim_code(const char *text) {
	return telephony_sim_code_text(text);
}

static const struct code *code_of(const char *text) {
	for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
		if (!strncmp(text, codes[i].start, strlen(codes[i].start)))
			return &codes[i];
	return NULL;
}

/* The digits up to the separator end, at least min of them. The text after it, or NULL. */
static const char *field(const char *p, char *out, size_t min, char end) {
	size_t n = strspn(p, "0123456789");

	if (n < min || n > 8 || p[n] != end)
		return NULL;
	memcpy(out, p, n);
	out[n] = '\0';
	return p + n + 1;
}

static bool parse(const struct code *c, const char *text, char now[9], char next[9], char again[9]) {
	const char *p = text + strlen(c->start);

	return (p = field(p, now, c->first, '*')) && (p = field(p, next, 4, '*')) &&
	       (p = field(p, again, 4, '#')) && !*p;
}

bool ui_sim_code_complete(const char *text) {
	char now[9], next[9], again[9];
	const struct code *c = code_of(text);
	bool ok = c && parse(c, text, now, next, again);

	memset(now, 0, sizeof(now));
	memset(next, 0, sizeof(next));
	memset(again, 0, sizeof(again));
	return ok;
}

static const char *refusal(const struct code *c, int err) {
	switch (err) {
	case -ENETDOWN:
		return "ui.call_gsm_off";
	case -ENODEV:
	case -ENOTCONN:
	case -ENOSYS:
		return "ui.simcode_no_sim";
	case -EBUSY:
		/* The PUK: the SIM asks for nothing. Else it asks for its PIN first. */
		if (c->op < 0)
			return "ui.simcode_not_blocked";
		return ui_status.registration == FW89_REG_PIN_REQUIRED ? "ui.simcode_pin_first" :
		                                                         "ui.ussd_busy";
	case -EPERM:
		if (c->op < 0)
			return ui_pin_blocked() ? "ui.puk_dead" : "ui.simcode_not_blocked";
		return c->op == FW89_SIM_CHANGE_PIN2  ? "ui.simcode_pin2_blocked" :
		       c->op == FW89_SIM_UNBLOCK_PIN2 ? "ui.simcode_puk2_blocked" :
		                                        "ui.simcode_pin_off";
	default:
		return "ui.pin_failed";
	}
}

int ui_sim_code_send(const char *text) {
	char now[9] = "", next[9] = "", again[9] = "";
	const struct code *c = code_of(text);
	int err = -EINVAL;

	if (!c || !parse(c, text, now, next, again)) {
		ui_error_show(ui_tr(c ? c->form : "ui.simcode_unknown"));
	} else if (strcmp(next, again)) {
		ui_error_show(ui_tr("ui.simcode_differ"));
	} else {
		err = c->op < 0 ? fw89_sim_unblock_pin(now, next) :
		                  fw89_sim_change_code((enum fw89_sim_code)c->op, now, next);
		if (err) {
			ui_error_show(ui_tr(refusal(c, err)));
		} else {
			waiting = c->op >= 0;
			waiting_puk = c->op < 0;
			asked_ms = ui_ms();
			ui_toast_show(ui_tr("ui.pin_checking"), FW89_ICON_SIM_CARD);
		}
	}
	memset(now, 0, sizeof(now));
	memset(next, 0, sizeof(next));
	memset(again, 0, sizeof(again));
	return err;
}

/* The dialler asked, and not long ago: not an app, nor the PIN dialog. */
static bool ours(bool *flag) {
	bool mine = *flag && ui_ms() - asked_ms < WAIT_MS;

	*flag = false;
	return mine;
}

static void tell(const char *one, const char *many, uint8_t tries) {
	char buf[UI_STR_LONGEST + 1];

	ui_error_show(tries ? ui_trn(many, tries, buf, sizeof(buf)) : ui_tr(one));
}

void ui_sim_code_result(uint8_t op, uint8_t result, uint8_t tries) {
	static const char *const done[] = {"ui.simcode_pin_done", "ui.simcode_pin2_done",
	        "ui.simcode_puk2_done"};

	if (op >= sizeof(done) / sizeof(done[0]) || !ours(&waiting))
		return;
	if (result == FW89_PIN_OK)
		ui_toast_show(ui_tr(done[op]), FW89_ICON_SIM_CARD);
	else if (result == FW89_PIN_BLOCKED && op != FW89_SIM_CHANGE_PIN)
		ui_error_show(ui_tr(op == FW89_SIM_CHANGE_PIN2 ? "ui.simcode_pin2_blocked" :
		                                                 "ui.simcode_puk2_blocked"));
	else if (result == FW89_PIN_WRONG)
		tell(op == FW89_SIM_CHANGE_PIN  ? "ui.pin_wrong" :
		     op == FW89_SIM_CHANGE_PIN2 ? "ui.simcode_pin2_wrong" :
		                                  "ui.simcode_puk2_wrong",
		        op == FW89_SIM_CHANGE_PIN  ? "ui.simcode_pin_tries" :
		        op == FW89_SIM_CHANGE_PIN2 ? "ui.simcode_pin2_tries" :
		                                     "ui.simcode_puk2_tries",
		        tries);
	else if (result == FW89_PIN_ERROR)
		tell("ui.pin_failed", "ui.pin_failed_tries", tries);
	/* The PIN blocked: the PUK dialog comes by itself. */
}

/* The PUK's answer; ui_puk_result() tells a good one, and the dialog a dead SIM. */
void ui_sim_code_puk_result(uint8_t result, uint8_t tries) {
	if (result == FW89_PIN_ASKED || !ours(&waiting_puk))
		return;
	if (result == FW89_PIN_WRONG)
		tell("ui.puk_wrong", "ui.puk_wrong_tries", tries);
	else if (result == FW89_PIN_BLOCKED)
		ui_error_show(ui_tr("ui.puk_dead"));
	else if (result == FW89_PIN_ERROR)
		tell("ui.pin_failed", "ui.puk_failed_tries", tries);
}
