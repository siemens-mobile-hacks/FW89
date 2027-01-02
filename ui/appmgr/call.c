/* SPDX-License-Identifier: MIT */
/*
 * Calls (doc/ui/README.md, "Calls"): the dialler, which the idle screen's digits open, and the
 * call screen, a system screen in front of whatever ran while a call is
 * dialled, alerting, incoming, active or just ended. The stack's word comes from
 * services/telephony through the SDK (ui_call_state); the requests go back the same way
 * (fw89_telephony_*). The time of a call is counted here, from the event that said "active".
 * Typing *#06# in the dialler opens About (the IMEI) instead.
 */
#include <fw89/system/app.h>
#include <fw89/system/call.h>
#include <fw89/clock.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fw89/bus.h>
#include <fw89/audio.h>
#include <fw89/contacts.h>
#include <fw89/system/contact_photo.h>
#include <fw89/settings.h>
#include <fw89/sound.h>
#include <fw89/system/calls.h>
#include <fw89/system/speed.h>
#include <fw89/timer.h>

#include "ui/core.h"
#include "ui/missed.h"
#include "ui/sounds.h"
#include "sdk_port.h"

struct ui_call ui_call;
bool ui_call_shown, ui_dial_shown;

/* A dialled call the stack has not reported by then has failed: the screen goes back to the
 * dialler instead of saying "Dialling" forever (with layer 1 down nothing would ever end it). */
#define CALL_CONFIRM_MS 10000
/* The stack doesn't tell of a hold, swap or resume that the network refused. */
#define HOLD_ANSWER_MS 5000
/* The GSM code that shows the IMEI (3GPP TS 22.030); it opens About as soon as it is typed. */
#define DIAL_CODE_IMEI "*#06#"
#define DIAL_CODE_CHARGE "*#2427#" /* C-H-A-R: the charging diagnostics */

/* As the stock (doc/hw/gsm-call.md, "Automatic answer"). */
#define AUTO_ANSWER_MS 11000
/* The stock's pause in a number, and the time that one tone takes with the network's answers. */
#define PAUSE_MS 3000
#define TONE_MS 600

static fw89_screen *call_s, *dial_s;
static bool auto_answer; /* the call that rings since auto_ms is answered with a wired headset */
static uint32_t auto_ms;
static char dial_number[FW89_PHONE_NUMBER_MAX + 1];
/* The held call left for the dialler ("") or for this app, to dial a second number: the call screen
 * is back as soon as neither is in front (ui_call_return). */
static const char *aside;
static struct ui_call_details first; /* the held one, while fw89_call_dial() waits for the stack's word on the second */
static bool second_cancel; /* End came before the stack reported the second call */
static bool dial_overflow, dial_confirmation;
static bool hold_asked; /* a hold, swap or resume, at hold_ms, without an answer yet */
static uint32_t hold_ms;

static struct {
	lv_obj_t *state, *number, *under, *cause, *time; /* under: the number below its name */
	lv_obj_t *speaker, *mute; /* what Up and Down do, in the cause's place */
	uint32_t last_s;
	lv_obj_t *photo;
	lv_image_dsc_t image;
	struct contact_photo pixels;
	char photo_number[FW89_PHONE_NUMBER_MAX + 1];
} call_w;

/* The call's time: running while connected, frozen at its end. */
static bool active_call(uint8_t state) {
	return state == FW89_CALL_ACTIVE || state == FW89_CALL_ACTIVE_AND_HELD ||
	       state == FW89_CALL_JOINING || state == FW89_CALL_CONFERENCE;
}

/* The network ended the call and plays its announcement until End or its own release. */
static bool ending_call(void) {
	return ui_call.st.state == FW89_CALL_ACTIVE && ui_call.st.cause != 0;
}

static bool waiting_call(uint8_t state) {
	return state == FW89_CALL_WAITING || state == FW89_CALL_WAITING_WITH_HELD;
}

static bool have_app(const char *id) {
	const struct fw89_app_definition *def;

	for (unsigned i = 0; (def = fw89_app_at(i)); i++)
		if (!strcmp(def->id, id))
			return true;
	return false;
}

/* A second number is dialled while the first call is held. */
static bool second_call(uint8_t state) {
	return state == FW89_CALL_DIALING_WITH_HELD || state == FW89_CALL_ALERTING_WITH_HELD;
}

static uint32_t call_ms(void) {
	if (!ui_call.connected)
		return 0;
	if (ui_call.frozen) /* "ui-status callms=": a fixed time, for screenshots */
		return ui_call.frozen_ms;
	if (active_call(ui_call.st.state) || ui_call.st.state == FW89_CALL_HELD ||
	    ui_call.st.state == FW89_CALL_RECONNECTING)
		return ui_ms() - ui_call.active_ms;
	return ui_call.duration_ms;
}

/* "0:05" once the call connected, nothing before. */
static void time_text(char *buf, size_t len) {
	if (!ui_call.connected || waiting_call(ui_call.st.state)) {
		buf[0] = '\0';
		return;
	}
	uint32_t s = call_ms() / 1000;

	snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static const char *state_text(void) {
	if (ending_call())
		return ui_tr("ui.call_ending");
	switch (ui_call.st.state) {
	case FW89_CALL_DIALING:
	case FW89_CALL_DIALING_WITH_HELD:
		return ui_tr("ui.call_dialing");
	case FW89_CALL_ALERTING:
	case FW89_CALL_ALERTING_WITH_HELD:
		return ui_tr("ui.call_alerting");
	case FW89_CALL_INCOMING:
		return ui_tr("ui.call_incoming");
	case FW89_CALL_HELD:
		return ui_tr("ui.call_held");
	case FW89_CALL_WAITING:
	case FW89_CALL_WAITING_WITH_HELD:
		return ui_tr("ui.call_waiting");
	case FW89_CALL_ACTIVE_AND_HELD:
		return ui_tr("ui.call_other_held");
	case FW89_CALL_JOINING:
		return ui_tr("ui.call_joining");
	case FW89_CALL_CONFERENCE:
		return ui_tr("ui.call_conference");
	case FW89_CALL_RECONNECTING:
		return ui_tr("ui.call_lost");
	case FW89_CALL_ENDED:
		return ui_tr("ui.call_ended");
	default:
		return "";
	}
}

/* Why a call ended, when the network said (GSM 04.08 cause values; 16, "normal", is the other
 * side hanging up or our own end: nothing to say). */
static const char *cause_name(uint8_t cause) {
	static const struct {
		uint8_t cause;
		const char *key;
	} causes[] = {
	        {1, "ui.call_cause_unassigned"}, {3, "ui.call_cause_no_route"},
	        {17, "ui.call_cause_busy"},       {18, "ui.call_cause_no_reply"},
	        {19, "ui.call_cause_no_answer"},  {21, "ui.call_cause_rejected"},
	        {22, "ui.call_cause_changed"},    {27, "ui.call_cause_out_of_order"},
	        {28, "ui.call_cause_invalid"},    {34, "ui.call_cause_no_channel"},
	        {38, "ui.call_cause_network"},    {41, "ui.call_cause_temporary"},
	        {42, "ui.call_cause_congestion"}, {47, "ui.call_cause_temporary"},
	};

	if (cause == 0 || cause == 16)
		return "";
	for (unsigned i = 0; i < sizeof(causes) / sizeof(causes[0]); i++)
		if (causes[i].cause == cause)
			return ui_tr(causes[i].key);
	return ui_tr("ui.call_cause_other");
}

/* A held call's keys for a second number (call_key). */
static bool second_offered(void) {
	return ui_call.st.state == FW89_CALL_HELD && !ui_status.locked;
}

/* The contact with this number, or "". */
static const char *name_of(const char *number) {
	static char of[FW89_PHONE_NUMBER_MAX + 1], name[97];
	static uint32_t generation;

	if (UI_SHELL_ONLY || !number[0])
		return "";
	if (strcmp(of, number) || generation != fw89_contact_generation()) {
		fw89_contact_find_by_number(number, NULL, name, sizeof(name));
		snprintf(of, sizeof(of), "%s", number);
		generation = fw89_contact_generation();
	}
	return name;
}

static const char *party_name(const char *number) {
	const char *name = name_of(number);

	return name[0] ? name : number[0] ? number : ui_tr("ui.call_anonymous");
}

/* As wide as the screen: a wider label would move the column's others out of it. */
static lv_obj_t *line(lv_obj_t *col, enum ui_type t, enum ui_color c, const char *text) {
	lv_obj_t *l = ui_label(col, t, c, text);

	lv_obj_set_width(l, LV_PCT(100));
	return l;
}

static void wrap_text(lv_obj_t *label, const char *text, int lines) {
	if (!strcmp(lv_label_get_text(label), text))
		return;
	lv_label_set_text(label, text);
	ui_label_wrap(label, lines);
}

/* A number is shown whole, the longest in three lines. */
static void party(void) {
	bool named = name_of(ui_call.st.number)[0] != '\0';

	if (strcmp(call_w.photo_number, ui_call.st.number)) {
		snprintf(call_w.photo_number, sizeof(call_w.photo_number), "%s", ui_call.st.number);
		uint32_t id;
		struct fw89_contact c;
		bool have = named && fw89_contact_find_by_number(ui_call.st.number, &id, NULL, 0) == 1 &&
		            !fw89_contact_get(id, &c) && photo_read(&c, &call_w.pixels);
		lv_obj_set_hidden(call_w.photo, !have);
		if (have) {
			struct contact_photo *p = &call_w.pixels;
			call_w.image = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
			                                        .cf = LV_COLOR_FORMAT_RGB565,
			                                        .w = p->w,
			                                        .h = p->h,
			                                        .stride = 2 * p->w},
			        .data_size = 2 * p->w * p->h,
			        .data = (const uint8_t *)p->px};
			lv_image_set_src(call_w.photo, &call_w.image);
		}
	}
	wrap_text(call_w.number, party_name(ui_call.st.number), named ? (UI_SQUARE ? 1 : 2) : 3);
	wrap_text(call_w.under, named ? ui_call.st.number : "", 2);
	lv_obj_set_hidden(call_w.under, !named);
}

/* --- The call lists (ui/sdk/call_log.c) --------------------------------------------------------- */

/* The calls under way, for their lists once they end: the one in front, and one held or waiting. */
static struct leg {
	bool used, dialled, connected;
	char number[FW89_PHONE_NUMBER_MAX + 1];
	char tones[FW89_PHONE_NUMBER_MAX + 1]; /* fw89_phone_number_dialed_length(); the first of them not sent yet is at: */
	uint8_t at;
	uint32_t when, active_ms;
	uint32_t tones_ms, tones_wait; /* since when, and how long, the next ones wait */
} legs[2];

static uint32_t unix_now(void) {
	struct fw89_date_time t;

	fw89_clock_get(&t);
	struct tm tm = {.tm_year = t.year - 1900, .tm_mon = t.month - 1, .tm_mday = t.day,
	        .tm_hour = t.hour, .tm_min = t.minute};
	int64_t now = ui_zone_utc(timegm(&tm) / 60) * 60;
	return now > 0 ? (uint32_t)now : 0;
}

/* The list has every call that ended: written once for each. */
static void leg_end(struct leg *l) {
	uint32_t ms = !l->connected ? 0 : ui_call.frozen ? ui_call.frozen_ms : ui_ms() - l->active_ms;
	enum calls_list list = l->dialled                       ? CALLS_DIALLED
	                       : l->connected || ui_call.handled ? CALLS_RECEIVED
	                                                         : CALLS_MISSED;
	char number[2 * FW89_PHONE_NUMBER_MAX + 1];
	snprintf(number, sizeof(number), "%s%s", l->number, l->tones);
	int err = calls_add(list, number, l->when, (ms + 999) / 1000);

	l->used = false;
	if (err)
		printf("ui: call list %d: error %d\n", list, err);
}

/* The pauses that come next, as on the stock (doc/hw/gsm-call.md, "Pauses in a number"). */
static void leg_pause(struct leg *l, uint32_t more_ms) {
	size_t n = strspn(l->tones + l->at, "pw");
	l->at += (uint8_t)n;
	l->tones_ms = ui_ms();
	l->tones_wait = more_ms + (uint32_t)n * PAUSE_MS;
}

static struct leg *leg_of(const char *number, bool offered) {
	struct leg *found = NULL;

	for (struct leg *l = legs; l < legs + 2; l++)
		if (l->used && !strcmp(l->number, number) &&
		    (!found || (offered ? !l->connected && !l->dialled : l->connected)))
			found = l;
	return found && offered && (found->connected || found->dialled) ? NULL : found;
}

/* The leg of a second number being dialled: never the held one, which may have the same number. */
static struct leg *leg_second(const char *number) {
	for (struct leg *l = legs; l < legs + 2; l++)
		if (l->used && l->dialled && !l->connected && !strcmp(l->number, number))
			return l;
	return NULL;
}

/* With two calls: the number of the one on hold. */
static const char *held_number(void) {
	const struct leg *shown = leg_of(ui_call.st.number, false);

	for (const struct leg *l = legs; l < legs + 2; l++)
		if (l->used && l != shown)
			return l->number;
	return "";
}

static struct leg *leg_new(const char *number, bool dialled) {
	struct leg *l = !legs[0].used ? &legs[0] : &legs[1];

	if (l->used)
		leg_end(l);
	*l = (struct leg){.used = true, .dialled = dialled, .when = unix_now()};
	snprintf(l->number, sizeof(l->number), "%s", number);
	return l;
}

/* The stack's word on the calls, before ui_call takes it. The leg of the call it names. */
static struct leg *legs_follow(const struct ui_call_details *c) {
	bool offered = c->state == FW89_CALL_INCOMING || waiting_call(c->state);
	bool two = waiting_call(c->state) || second_call(c->state) || c->state == FW89_CALL_ACTIVE_AND_HELD ||
	           c->state == FW89_CALL_JOINING || c->state == FW89_CALL_CONFERENCE;
	/* A lost link names one party. A held one goes on with it, one not connected yet is over. */
	bool lost = c->state == FW89_CALL_RECONNECTING;
	bool over = c->state == FW89_CALL_NONE || c->state == FW89_CALL_ENDED;
	struct leg *l = over                    ? NULL
	                : second_call(c->state) ? leg_second(c->number)
	                                        : leg_of(c->number, offered);

	if (!UI_HAS_GSM)
		return NULL;
	for (struct leg *o = legs; o < legs + 2; o++)
		if (o->used && o != l && !two && !(lost && o->connected))
			leg_end(o);
	if (over)
		return NULL;
	if (!l)
		l = leg_new(c->number, !offered);
	if (!l->connected && !c->cause && (active_call(c->state) || c->state == FW89_CALL_HELD)) {
		l->connected = true;
		l->active_ms = ui_ms();
		leg_pause(l, 0);
	}
	return l;
}

/* Sends what is due of the answered call's tones. A call on hold keeps them until it goes on. */
static uint32_t tones_tick(void) {
	if (ui_call.st.state != FW89_CALL_ACTIVE && ui_call.st.state != FW89_CALL_ACTIVE_AND_HELD)
		return UI_TICK_NONE;
	struct leg *l = leg_of(ui_call.st.number, false);
	if (!l || !l->connected || !l->tones[l->at])
		return UI_TICK_NONE;
	if (ui_ms() - l->tones_ms >= l->tones_wait) {
		char tones[FW89_PHONE_NUMBER_MAX + 1];
		size_t n = strcspn(l->tones + l->at, "pw");
		snprintf(tones, sizeof(tones), "%.*s", (int)n, l->tones + l->at);
		l->at += (uint8_t)n;
		int err = fw89_call_send_tones(tones);
		if (err)
			printf("ui: tones after a pause: error %d\n", err);
		leg_pause(l, (uint32_t)n * TONE_MS);
	}
	return l->tones[l->at] ? ui_tick_until(l->tones_ms + l->tones_wait) : UI_TICK_NONE;
}

/* --- The call screen ------------------------------------------------------------------------ */

static bool call_incoming(void) {
	return ui_call.st.state == FW89_CALL_INCOMING || waiting_call(ui_call.st.state);
}

static bool call_over(void) {
	return ui_call.st.state == FW89_CALL_ENDED;
}

/* Above the time: why the call ended, who is on hold, or what else can be done. */
static const char *cause_text(void) {
	static char text[128];

	if (second_call(ui_call.st.state))
		return ui_tr("ui.call_first_held");
	if (ui_call.st.state == FW89_CALL_ACTIVE_AND_HELD) {
		snprintf(text, sizeof(text), "%s: %s", ui_tr("ui.call_held"), party_name(held_number()));
		return text;
	}
	if (second_offered()) {
		snprintf(text, sizeof(text), "%s%s%s", ui_tr("ui.call_second"), have_app("contacts") ? "\n" : "",
		        have_app("contacts") ? ui_tr("ui.dial_contacts") : "");
		return text;
	}
	return ui_call.st.state == FW89_CALL_ENDED || ending_call() ? cause_name(ui_call.st.cause) : "";
}

static enum ui_color state_color(void) {
	return call_over() || ending_call()           ? UI_C_CALL_ENDED
	       : call_incoming()                      ? UI_C_CALL_INCOMING
	       : ui_call.st.state == FW89_CALL_ACTIVE ? UI_C_CALL_ACTIVE
	       : ui_call.st.state == FW89_CALL_HELD   ? UI_C_CALL_ENDED
	                                              : UI_C_CALL_OUTGOING;
}

/* Up and Down switch the loudspeaker and the microphone, from the dialling on. */
static bool call_switches(void) {
	return (active_call(ui_call.st.state) || ui_call.st.state == FW89_CALL_DIALING ||
	               ui_call.st.state == FW89_CALL_ALERTING || second_call(ui_call.st.state)) &&
	       !ending_call();
}

static void call_switch_lines(void) {
	const bool shown = call_switches();

	ui_label_update(call_w.speaker,
	        ui_tr(ui_call.speaker ? "ui.call_speaker_off" : "ui.call_speaker_on"));
	ui_label_update(call_w.mute, ui_tr(ui_call.muted ? "ui.call_unmute" : "ui.call_mute"));
	lv_obj_set_style_text_color(
	        call_w.speaker, ui_color(ui_call.speaker ? UI_C_ACCENT_SECONDARY : UI_C_TEXT2), 0);
	lv_obj_set_style_text_color(
	        call_w.mute, ui_color(ui_call.muted ? UI_C_ACCENT_SECONDARY : UI_C_TEXT2), 0);
	lv_obj_set_hidden(call_w.speaker, !shown);
	lv_obj_set_hidden(call_w.mute, !shown);
	lv_obj_set_hidden(call_w.cause, shown && !second_call(ui_call.st.state) &&
	                                        ui_call.st.state != FW89_CALL_ACTIVE_AND_HELD);
}

static void call_refresh(void) {
	char buf[16];

	if (!call_s->obj)
		return;
	ui_label_update(call_w.state, state_text());
	lv_obj_set_style_text_color(call_w.state, ui_color(state_color()), 0);
	party();
	wrap_text(call_w.cause, cause_text(), 2);
	call_switch_lines();
	time_text(buf, sizeof(buf));
	ui_label_update(call_w.time, buf);
	call_w.last_s = call_ms() / 1000;
	ui_changed();
}

static void call_body(fw89_screen *s, lv_obj_t *body) {
	(void)s;
	char buf[16];
	lv_obj_t *c = ui_col(body, 0);

	lv_obj_set_size(c, UI_SCREEN_W, LV_PCT(100));
	lv_obj_set_style_pad_top(c, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_M, 0);
	lv_obj_set_style_pad_bottom(c, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_M, 0);
	lv_obj_set_style_pad_hor(c, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(c, LV_FLEX_ALIGN_START, 0);

	lv_obj_t *header = ui_row(c, UI_SPACE_XS);
	lv_obj_set_width(header, LV_PCT(100));
	call_w.photo = lv_image_create(header);
	call_w.photo_number[0] = 0;
	lv_obj_set_hidden(call_w.photo, true);
	call_w.state = line(header, UI_T_CAPTION, state_color(), state_text());
	lv_obj_set_width(call_w.state, 0);
	lv_obj_set_flex_grow(call_w.state, 1);
	call_w.number = line(c, UI_SQUARE ? UI_T_BODY_STRONG : UI_T_HEADLINE, UI_C_TEXT, "");
	call_w.under = line(c, UI_SQUARE ? UI_T_CAPTION : UI_T_BODY, UI_C_TEXT2, "");
	party();

	lv_obj_t *space = ui_box(c);
	lv_obj_set_width(space, 1);
	lv_obj_set_flex_grow(space, 1);
	call_w.cause = line(c, UI_T_CAPTION, UI_C_TEXT2, "");
	wrap_text(call_w.cause, cause_text(), 2);
	call_w.speaker = line(c, UI_T_CAPTION, UI_C_TEXT2, "");
	call_w.mute = line(c, UI_T_CAPTION, UI_C_TEXT2, "");
	call_switch_lines();
	time_text(buf, sizeof(buf));
	call_w.time = ui_label(c, UI_SQUARE ? UI_T_HEADLINE : UI_T_DISPLAY, UI_C_TEXT, buf);
	call_w.last_s = call_ms() / 1000;
}

static void call_softkeys(fw89_screen *s) {
	if (call_incoming())
		fw89_screen_set_softkeys(s, ui_tr("ui.call_answer"), FW89_ICON_CHECK | FW89_ICON_FILL,
		        ui_tr("ui.call_reject"));
	else if (call_over())
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, ui_tr("ui.done"));
	else if (ui_call.st.state == FW89_CALL_JOINING || ui_call.st.state == FW89_CALL_RECONNECTING ||
	         ending_call())
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, ui_tr("ui.call_end"));
	else if (ui_call.st.state == FW89_CALL_ACTIVE_AND_HELD)
		fw89_screen_set_softkeys(s, ui_tr("ui.call_swap"), FW89_ICON_CHECK, ui_tr("ui.call_end"));
	else if (ui_call.st.state == FW89_CALL_ACTIVE || ui_call.st.state == FW89_CALL_HELD)
		fw89_screen_set_softkeys(s, ui_tr(ui_call.st.state == FW89_CALL_ACTIVE ? "ui.call_hold" :
		        "ui.call_resume"), FW89_ICON_X, ui_tr("ui.call_end"));
	else
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_X, ui_tr("ui.call_end"));
}

static void call_build(fw89_screen *s) {
	s->body = UI_BODY_CUSTOM;
	call_softkeys(s);
}

static unsigned dial_from_idle; /* the key press that opened the dialler (ui_appmgr_presses) */

/* A call that is over does not lead back into the dialler with its number. */
static void dial_forget(void) {
	ui_ussd_close();
	dial_overflow = false;
	dial_confirmation = false;
	ui_dial_shown = false;
	memset(dial_number, 0, sizeof(dial_number));
}

/* After a call: a number half typed when it came is still there. */
static void dial_forget_dialled(void) {
	if (!ui_dial_shown || !dial_number[0] || ui_ussd_screen())
		dial_forget();
}

static void call_done(void) {
	/* The screen showed how it ended: the stack may forget the call. */
	if (ui_call.st.state == FW89_CALL_ENDED)
		fw89_call_dismiss_ended();
	ui_call_shown = false;
	/* Not back into the dialler with the number called: the idle screen, or what the network
	   asked during the call. */
	if (ui_ussd_asked())
		ui_call_show_ussd();
	else
		dial_forget_dialled();
	ui_show_front();
}

/* Away from the held call, to app or ("") to the dialler. */
static void call_leave(const char *app) {
	aside = app;
	ui_call_shown = false;
}

static void second_from_app(const char *app, const char *arg) {
	if (!have_app(app))
		return;
	call_leave(app);
	if (fw89_app_start(app, arg))
		ui_show_front();
}

/* Before anything is put in front: the call, when what it was left for is gone. */
void ui_call_return(void) {
	if (!aside)
		return;
	ui_call_shown = false;
	const fw89_screen *f = ui_front();
	if (aside[0] ? !ui_dial_shown && !(f->app && !strcmp(f->app->def->id, aside)) : !ui_dial_shown) {
		aside = NULL;
		ui_call_shown = true;
	}
}

bool ui_call_dial_in_front(void) {
	return (aside || dial_confirmation) && ui_dial_shown;
}

/* The second call was not made or is over: the held one is in front again. */
static void second_failed(uint8_t cause) {
	const char *why = cause_name(cause);

	if (why[0])
		ui_error_show(why);
	else
		ui_toast_show(ui_tr("ui.call_ended"), FW89_ICON_X);
}

static void call_hangup(void) {
	ui_ring_silence();
	if (ui_call.waiting && second_call(ui_call.st.state)) {
		/* The stack may still have the held call only: End would be for that one. */
		second_cancel = true;
	} else if (call_incoming()) {
		ui_call.handled = true;
		fw89_call_reject();
	} else {
		fw89_call_hang_up();
	}
}

/* The dialled call the stack never took up: cancelled, and the screen closed. */
static void call_abandon(bool to_dialler) {
	fw89_call_hang_up();
	legs_follow(&(struct ui_call_details){0});
	memset(&ui_call, 0, sizeof(ui_call));
	ui_call_shown = false;
	if (to_dialler) {
		ui_dial_shown = dial_number[0]; /* else an app dialled */
		ui_error_show(ui_tr("ui.call_failed"));
	} else {
		dial_forget();
	}
	ui_show_front();
}

static void call_answer(void) {
	ui_ring_silence();
	ui_call.handled = true;
	fw89_call_answer();
}

/* The accessory's state is asked for at the end: it may have been plugged in or out meanwhile. */
static void auto_answer_due(void) {
	struct fw89_playback p;

	auto_answer = false;
	if (ui_call.st.state == FW89_CALL_INCOMING && !ui_call.handled && !fw89_audio_query_playback(&p) && p.headset) {
		printf("ui: call answered automatically\n");
		call_answer();
	}
}

static void auto_answer_arm(void) {
	struct fw89_sound_profile p;
	int32_t on = 0;

	fw89_sound_profile_get(fw89_sound_profile_current(), &p);
	auto_answer = !fw89_system_setting_get(FW89_SYSTEM_SETTING_AUTO_ANSWER, &on) && on && p.ring_volume;
	auto_ms = ui_ms();
}

static void call_switch(bool speaker, bool muted) {
	int err = sdk_audio_call_set(&speaker, &muted);

	if (err)
		ui_error_show(ui_tr("tools.failed"));
	else
		ui_call_audio(speaker, muted);
}

void ui_call_volume(int step) {
	unsigned levels, level = sdk_audio_call_volume_step(step, &levels);
	ui_hud_show(level, levels);
}

static void hold_failed(void) {
	hold_asked = false;
	ui_toast_show(ui_tr(ui_call.st.state == FW89_CALL_HELD ? "ui.call_resume_failed" : "ui.call_hold_failed"),
	        FW89_ICON_WARNING);
}

/* err: what the stack said to a hold, swap or resume. -EBUSY: the one before still waits. */
static void hold_requested(int err) {
	if (err && err != -EBUSY) {
		hold_failed();
	} else if (!hold_asked) {
		hold_asked = true;
		hold_ms = ui_ms();
	}
}

static uint32_t hold_tick(void) {
	if (!hold_asked)
		return UI_TICK_NONE;
	if (ui_ms() - hold_ms < HOLD_ANSWER_MS)
		return ui_tick_until(hold_ms + HOLD_ANSWER_MS);
	hold_failed();
	return UI_TICK_ACTIVE;
}

/* What a key types into a number, or 0. */
static char number_key(const struct fw89_key *k) {
	int d = fw89_key_digit(k);

	return d >= 0                            ? (char)('0' + d)
	       : k->code == FW89_KEY_CODE_STAR ? '*'
	       : k->code == FW89_KEY_CODE_HASH ? '#'
	                                       : 0;
}

static bool call_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	if ((k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT) && !call_incoming() && !call_over()) {
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT)
			ui_call_volume(k->role == FW89_KEY_ROLE_RIGHT ? 1 : -1);
		return true;
	}
	/* A held Answer must not become End when the call connects. */
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (ui_call.waiting && !second_call(ui_call.st.state) &&
	    (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_RIGHT ||
	     k->role == FW89_KEY_ROLE_END)) {
		call_abandon(false);
		return true;
	}
	if (call_over()) {
		bool send = k->role == FW89_KEY_ROLE_SEND, types = number_key(k) && !ui_status.locked;
		fw89_screen *f;

		if (!send && !types && k->role != FW89_KEY_ROLE_SOFT_RIGHT && k->role != FW89_KEY_ROLE_END &&
		    k->role != FW89_KEY_ROLE_CENTER)
			return true;
		call_done();
		/* On to the idle screen or a number half typed. Not to an app, nor Send to such a number:
		   that would call at once. */
		f = ui_front();
		if ((types && f == dial_s) ||
		    ((types || send) && !ui_status.locked && !f->app && !strcmp(f->def->id, "home")))
			ui_screen_key(f, k);
		return true;
	}
	if (active_call(ui_call.st.state) && !ending_call()) {
		if (number_key(k)) {
			const char tone[] = {number_key(k), 0};
			fw89_call_send_tones(tone);
			return true;
		}
		if (ui_call.st.state == FW89_CALL_ACTIVE_AND_HELD && k->role == FW89_KEY_ROLE_CENTER) {
			if (fw89_call_join() < 0)
				ui_error_show(ui_tr("ui.call_join_failed"));
			return true;
		}
		if (ui_call.st.state == FW89_CALL_JOINING && k->role == FW89_KEY_ROLE_CENTER)
			return true;
		if ((ui_call.st.state == FW89_CALL_ACTIVE || ui_call.st.state == FW89_CALL_ACTIVE_AND_HELD) &&
		    k->role == FW89_KEY_ROLE_SOFT_LEFT) {
			hold_requested(fw89_call_hold());
			return true;
		}
	}
	if (call_switches() && !ui_call.waiting &&
	    (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		if (k->role == FW89_KEY_ROLE_UP)
			call_switch(!ui_call.speaker, ui_call.muted);
		else
			call_switch(ui_call.speaker, !ui_call.muted);
		return true;
	}
	if (ui_call.st.state == FW89_CALL_HELD && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		hold_requested(fw89_call_resume());
		return true;
	}
	if (second_offered()) {
		if (number_key(k)) {
			const char digit[] = {number_key(k), 0};

			dial_confirmation = false;
			ui_dial_shown = false;
			dial_number[0] = '\0';
			call_leave("");
			ui_call_open_dialler(digit);
			return true;
		}
		if (k->role == FW89_KEY_ROLE_DOWN || k->role == FW89_KEY_ROLE_SEND) {
			if (k->role == FW89_KEY_ROLE_DOWN)
				second_from_app("contacts", NULL);
			else
				second_from_app("calls", "dialled");
			return true;
		}
	}
	if (call_incoming() && (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT ||
	                        k->role == FW89_KEY_ROLE_SEND)) {
		call_answer();
		return true;
	}
	if (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_RIGHT ||
	    k->role == FW89_KEY_ROLE_END) {
		call_hangup();
		return true;
	}
	return false;
}

static const struct fw89_screen_definition call_def = {
        .id = "call", .build = call_build, .key = call_key};

/* --- The dialler ---------------------------------------------------------------------------- */

static bool is_ussd(const char *number) {
	size_t len = fw89_phone_number_dialed_length(number);
	return len > 1 && (number[0] == '*' || number[0] == '#') && number[len - 1] == '#';
}

/* Signs alone are no number, as a + typed first. */
static bool dial_ready(void) {
	return strpbrk(dial_number, "0123456789") != NULL;
}

/* Without GSM the dialler is for the codes and for keeping a number. */
static const char *dial_action(void) {
	if (!dial_ready() || !UI_HAS_GSM)
		return NULL;
	return ui_tr(is_ussd(dial_number) ? "ui.ussd_send" : "ui.call");
}

static void dial_refresh(void) {
	if (!dial_s->obj)
		return;
	fw89_screen_set_softkeys(dial_s, dial_action(), FW89_ICON_NONE,
	        dial_number[0] ? ui_tr("ui.clear") : ui_tr("ui.back"));
	ui_changed();
}

static lv_obj_t *dial_hint_label, *dial_number_label, *dial_down_label; /* while dial_s is built */

static const char *dial_hint(void) {
	return dial_number[0] ? name_of(dial_number) : ui_tr("ui.dial_hint");
}

/* What Down does, at the bottom. */
static const char *dial_down(void) {
	if (!have_app("contacts") || name_of(dial_number)[0])
		return "";
	return ui_tr(dial_number[0] ? "ui.dial_save" : "ui.dial_contacts");
}

static void dial_body(fw89_screen *s, lv_obj_t *body) {
	(void)s;
	ui_set_area(body, UI_C_DIALER_BACKGROUND);
	lv_obj_t *c = ui_col(body, 0);

	lv_obj_set_size(c, UI_SCREEN_W, LV_PCT(100));
	lv_obj_set_style_pad_top(c, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_M, 0);
	lv_obj_set_style_pad_hor(c, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(c, LV_FLEX_ALIGN_START, 0);
	dial_hint_label = line(c, UI_T_CAPTION, UI_C_DIALER_SECONDARY_FOREGROUND, dial_hint());
	dial_number_label = line(c, UI_T_HEADLINE, UI_C_DIALER_NUMBER, dial_number);
	ui_label_wrap(dial_number_label, 0);
	dial_down_label = ui_label(c, UI_T_CAPTION, UI_C_DIALER_SECONDARY_FOREGROUND, dial_down());
	lv_obj_set_ignore_layout(dial_down_label, true);
	lv_obj_align(dial_down_label, LV_ALIGN_BOTTOM_MID, 0, -UI_SPACE_S);
}

/* A digit typed or cleared: only the number, the hint and the softkeys change, so only they are
   drawn again (a rebuild redrew the whole screen for every digit). */
static void dial_typed(void) {
	if (!dial_s->obj) {
		ui_rebuild_all();
		return;
	}
	lv_label_set_text(dial_hint_label, dial_hint());
	lv_label_set_text(dial_down_label, dial_down());
	lv_label_set_text(dial_number_label, dial_number);
	dial_refresh();
}

static void dial_build(fw89_screen *s) {
	s->body = UI_BODY_CUSTOM;
	fw89_screen_set_softkeys(s, dial_action(), FW89_ICON_NONE,
	        dial_number[0] ? ui_tr("ui.clear") : ui_tr("ui.back"));
}

static void dial_close(void) {
	dial_confirmation = false;
	ui_dial_shown = false;
	ui_show_front();
}

const char *ui_call_refusal(int err) {
	if (ui_status.registration == FW89_REG_PIN_REQUIRED &&
	        (err == -ENETDOWN || err == -ENETUNREACH || err == -ENOTCONN))
		return ui_pin_wanted();
	if (err == -ENETUNREACH && ui_status.registration == FW89_REG_OFF)
		return "ui.simcode_no_sim";
	if (err == -EBUSY && ui_call.st.state == FW89_CALL_ACTIVE)
		return "ui.call_hold_first";
	if (err == -ENETUNREACH && ui_status.registration == FW89_REG_UNREGISTERED)
		return ui_status.limit == UI_LIMIT_NO_TRANSMIT ? "ui.call_no_transmit" :
		                                                 "ui.call_not_registered";
	if (err == -ENETDOWN || err == -ENETUNREACH || err == -ENOTCONN)
		return "ui.call_no_network";
	if (err == -EACCES)
		return "ui.call_fixed";
	if (err == -EAGAIN)
		return "ui.call_sim_reading";
	return "ui.call_failed";
}

void fw89_call_dial(const char *number) {
	if (!number || !*number || strlen(number) > FW89_PHONE_NUMBER_MAX) {
		ui_error_show(ui_tr("ui.call_failed"));
		return;
	}
	dial_number[0] = 0;
	dial_confirmation = true;
	ui_call_open_dialler(number);
}

void fw89_call_place_confirmed(const char *number) {
	if (ui_sim_code(number)) {
		/* PINs don't stay on the screen, nor go anywhere but the SIM. */
		if (ui_sim_code_send(number) == 0 && ui_dial_shown) {
			dial_forget();
			ui_show_front();
		}
		return;
	}
	if (ui_status.registration == FW89_REG_RADIO_OFF) {
		/* No emergency calls either, as in flight mode. */
		ui_error_show(ui_tr("ui.call_gsm_off"));
		return;
	}
	if (strlen(number) > FW89_PHONE_NUMBER_MAX) {
		ui_error_show(ui_tr("ui.dial_long"));
		return;
	}
	char dialled[FW89_PHONE_NUMBER_MAX + 1];
	const size_t len = fw89_phone_number_dialed_length(number);
	snprintf(dialled, sizeof(dialled), "%.*s", (int)len, number);
	if (is_ussd(dialled)) {
		ui_ussd_start(dialled, ui_front()->app);
		return;
	}
	int err = fw89_call_start(dialled);
	if (err != 0) {
		/* To be called again once there is a network; no fixed dialling's refusal, as on the stock. */
		if (err == -ENETDOWN || err == -ENETUNREACH || err == -ENOTCONN || err == -EAGAIN)
			calls_add(CALLS_DIALLED, number, unix_now(), 0);
		ui_error_show(ui_tr(ui_call_refusal(err)));
		return;
	}
	/* The stack's word follows within half a second; the screen shows the call from here. */
	bool second = ui_call.st.state == FW89_CALL_HELD;
	const bool speaker = second && ui_call.speaker, muted = second && ui_call.muted;
	if (second)
		first = ui_call.st;
	aside = NULL;
	second_cancel = false;
	memset(&ui_call, 0, sizeof(ui_call));
	ui_call.waiting = true;
	ui_call.dialled_ms = ui_ms();
	ui_call.speaker = speaker;
	ui_call.muted = muted;
	ui_call.st.state = second ? FW89_CALL_DIALING_WITH_HELD : FW89_CALL_DIALING;
	strcpy(ui_call.st.number, dialled);
	struct leg *l = legs_follow(&ui_call.st);
	if (l)
		strcpy(l->tones, number + len);
	dial_confirmation = false;
	ui_dial_shown = false;
	ui_call_shown = true;
	call_refresh();
	ui_show_front();
}

static void dial_now(void) {
	if (!UI_HAS_GSM)
		return;
	if (dial_overflow)
		ui_error_show(ui_tr("ui.dial_long"));
	else if (dial_ready())
		fw89_call_place_confirmed(dial_number);
}

/* The contacts, or the number typed to keep in one. */
static void dial_to_contacts(void) {
	char arg[8 + FW89_PHONE_NUMBER_MAX] = "";

	if (!have_app("contacts") || dial_overflow)
		return;
	if (dial_number[0])
		snprintf(arg, sizeof(arg), "add:%s", dial_number);
	dial_forget();
	if (aside)
		aside = "contacts";
	if (fw89_app_start("contacts", arg[0] ? arg : NULL))
		ui_show_front();
}

/* A digit held as the first of a number (doc/ui/README.md, "Speed dial"). */
static void speed_key(unsigned key) {
	static struct fw89_target t;
	const char *number;
	if (speed_read(key, &t)) {
		ui_error_show(ui_tr("tools.failed"));
	} else if ((number = fw89_target_is(t.id, FW89_TARGET_NUMBER))) {
		strcpy(dial_number, number);
		dial_typed();
		dial_now();
	} else if (aside || (t.id[0] && ui_appmgr_presses() != dial_from_idle)) {
		/* In the dialler digits are for numbers: this one stays typed. */
		ui_toast_show(ui_tr("speeddial.on_idle"), FW89_ICON_INFO);
	} else {
		char arg[8];
		snprintf(arg, sizeof(arg), "speed:%u", key % 10);
		dial_forget();
		ui_show_front();
		if (t.id[0])
			fw89_target_open(&t);
		else
			ui_app_launch("shortcuts", arg, true);
	}
}

static bool dial_key(fw89_screen *s, const struct fw89_key *k) {
	(void)s;
	int d = fw89_key_digit(k);
	size_t n = strlen(dial_number);

	if (UI_HAS_GSM && k->type == FW89_KEY_LONG_PRESS && d > 0 && n == 1 && dial_number[0] == '0' + d) {
		speed_key((unsigned)d);
		return true;
	}
	if (k->type == FW89_KEY_LONG_PRESS && d == 0) {
		/* PRESS already entered 0, including when it opened the dialler. */
		if (n == 1 && dial_number[0] == '0') {
			dial_number[0] = '+';
			dial_typed();
		} else if (n > 1 && dial_number[n - 1] == '0' && !dial_overflow) {
			dial_number[n - 1] = 'p';
			dial_typed();
		}
		return true;
	}
	if (k->type == FW89_KEY_LONG_PRESS && k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		if (n > 0) {
			dial_overflow = false;
			dial_number[0] = '\0';
			dial_typed();
		}
		return true;
	}
	/* Held on the idle screen, as on the stock: its press opened the dialler. */
	if (!UI_SHELL_ONLY && k->type == FW89_KEY_LONG_PRESS && k->code == FW89_KEY_CODE_STAR &&
	        ui_appmgr_presses() == dial_from_idle && !aside) {
		dial_forget();
		ui_show_front();
		ui_ringtones_toggle();
		return true;
	}
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (d >= 0 || k->code == FW89_KEY_CODE_STAR || k->code == FW89_KEY_CODE_HASH) {
		if (n == sizeof(dial_number) - 1) {
			dial_overflow = true;
			ui_toast_show(ui_tr("ui.dial_long"), FW89_ICON_WARNING);
			return true;
		}
		dial_number[n] = d >= 0 ? (char)('0' + d) : k->code == FW89_KEY_CODE_STAR ? '*' : '#';
		dial_number[n + 1] = '\0';
		if (!strcmp(dial_number, DIAL_CODE_IMEI)) {
			/* Typed, not dialled: About, which shows the IMEI; the code is dropped. */
			dial_forget();
			if (aside)
				aside = "about";
			if (fw89_app_start("about", NULL) != 0)
				ui_show_front();
			return true;
		}
		if (!strcmp(dial_number, DIAL_CODE_CHARGE)) {
			dial_forget();
			ui_show_front();
			ui_charge_diag_open();
			return true;
		}
		if (k->code == FW89_KEY_CODE_HASH && ui_sim_code_complete(dial_number)) {
			dial_typed();
			dial_now();
			return true;
		}
		dial_typed();
		return true;
	}
	switch (k->role) {
	case FW89_KEY_ROLE_CENTER:
	case FW89_KEY_ROLE_SOFT_LEFT:
	case FW89_KEY_ROLE_SEND:
		dial_now();
		return true;
	case FW89_KEY_ROLE_SOFT_RIGHT:
	case FW89_KEY_ROLE_END:
		if (n > 0) {
			dial_overflow = false;
			dial_number[n - 1] = '\0';
			dial_typed();
		} else {
			dial_close();
		}
		return true;
	case FW89_KEY_ROLE_DOWN:
		dial_to_contacts();
		return true;
	default:
		return false;
	}
}

static const struct fw89_screen_definition dial_def = {.id = "dial", .build = dial_build, .key = dial_key};

/* --- For the app manager and the SDK -------------------------------------------------------- */

static fw89_screen *sys_screen(const struct fw89_screen_definition *def,
        void (*custom)(fw89_screen *, lv_obj_t *)) {
	fw89_screen *s = lv_malloc_zeroed(sizeof(*s));

	LV_ASSERT_MALLOC(s);
	s->def = def;
	s->custom = custom;
	s->sk_icon = FW89_ICON_NONE;
	return s;
}

void ui_call_init(void) {
	call_s = sys_screen(&call_def, call_body);
	dial_s = sys_screen(&dial_def, dial_body);
}

/* The idle screen's digit (or the Send key with NULL): the dialler, with that digit typed. */
void ui_call_open_dialler(const char *digit) {
	dial_from_idle = ui_appmgr_presses();
	if (digit && strlen(digit) < sizeof(dial_number) - strlen(dial_number))
		strcat(dial_number, digit);
	else if (!digit)
		dial_number[0] = '\0';
	if (!ui_dial_shown) {
		ui_dial_shown = true;
		ui_show_front();
	} else {
		dial_refresh();
	}
}

/* Digit KEY held on the idle screen, where its press did nothing yet. */
void ui_call_speed_dial(unsigned key) {
	const char digit[2] = {(char)('0' + key)};
	ui_call_open_dialler(digit);
	speed_key(key);
}

void ui_call_open_list(void) {
	if (!have_app("calls") || fw89_app_start("calls", "dialled") != 0)
		ui_call_open_dialler(NULL);
}

void ui_call_show_ussd(void) {
	dial_overflow = false;
	memset(dial_number, 0, sizeof(dial_number));
	ui_dial_shown = true;
}

/* END outside a call: the dialler closes with its number. */
void ui_call_close_dialler(void) {
	dial_forget();
}

/* ui/appmgr's stack: the call screen over any app, the dialler over the system screens. */
fw89_screen *ui_call_screen(void) {
	return call_s;
}

fw89_screen *ui_dial_screen(void) {
	fw89_screen *ussd = ui_ussd_screen();
	return ussd ? ussd : dial_s;
}

bool ui_call_takes_keys(void) {
	/* The call screen's keys work with the keypad locked too: answered, ended. */
	return ui_call_shown;
}

bool ui_call_ringing(void) {
	return ui_call.st.state == FW89_CALL_INCOMING || waiting_call(ui_call.st.state);
}

bool ui_call_connected(void) {
	return ui_call.st.state != FW89_CALL_NONE && ui_call.st.state != FW89_CALL_DIALING &&
	       ui_call.st.state != FW89_CALL_ALERTING && ui_call.st.state != FW89_CALL_INCOMING && !call_over();
}

bool ui_call_live(void) {
	/* An active call continues while another task is in front. */
	return (ui_call_shown || aside || ui_call.st.state == FW89_CALL_ACTIVE) && !call_over();
}

/* Forward the call screen's keys where the lock or a system dialog would stop them. */
void ui_call_key(const struct fw89_key *k) {
	call_key(call_s, k);
	ui_show_front();
}

void ui_call_audio(bool speaker, bool muted) {
	if (speaker == ui_call.speaker && muted == ui_call.muted)
		return;
	ui_call.speaker = speaker;
	ui_call.muted = muted;
	if (ui_call_shown)
		call_refresh();
}

/* The caller gave up, or the network did, before the user did anything. */
static bool missed(uint8_t before, uint8_t now) {
	if (ui_call.handled)
		return false;
	return before == FW89_CALL_INCOMING ? now == FW89_CALL_ENDED || now == FW89_CALL_NONE
	                                    : waiting_call(before) && !waiting_call(now) &&
	                                              now != FW89_CALL_INCOMING;
}

void ui_call_state(const struct ui_call_details *c) {
	uint8_t before = ui_call.st.state;
	bool was_ending = ending_call();
	bool unseen = missed(before, c->state);

	hold_asked = false;
	if (c->state != FW89_CALL_INCOMING)
		auto_answer = false;
	const struct leg *leg = legs_follow(c);
	ui_ring_call(c->state == FW89_CALL_INCOMING, active_call(c->state));
	if (waiting_call(c->state) && c->state != before)
		ui_ring_waiting();
	if (c->state != FW89_CALL_HELD)
		aside = NULL;
	if (c->state == FW89_CALL_RECONNECTING && before != FW89_CALL_RECONNECTING)
		ui_ring_call_lost();
	if (c->state == FW89_CALL_NONE) {
		/* Cleared: by the screen's Done, or here when it was not shown. */
		bool shown = ui_call_shown;
		if (unseen)
			ui_missed_call(ui_call.st.number, unix_now());
		memset(&ui_call, 0, sizeof(ui_call));
		if (shown) {
			ui_call_shown = false;
			dial_forget_dialled();
			ui_show_front();
		}
		return;
	}
	if (unseen)
		ui_missed_call(ui_call.st.number, unix_now());
	if (unseen && before == FW89_CALL_INCOMING) {
		/* The notice says it all: back to what the call covered. */
		fw89_call_dismiss_ended();
		memset(&ui_call, 0, sizeof(ui_call));
		ui_call_shown = false;
		ui_show_front();
		ui_layer_call();
		return;
	}
	if ((c->state == FW89_CALL_INCOMING || waiting_call(c->state)) && c->state != before) {
		if (before != FW89_CALL_INCOMING && !waiting_call(before))
			ui_call.handled = false;
		if (c->state == FW89_CALL_INCOMING)
			auto_answer_arm();
		ui_power_lit();
	}
	if (before == FW89_CALL_JOINING && c->state == FW89_CALL_ACTIVE_AND_HELD)
		ui_error_show(ui_tr("ui.call_join_failed"));
	if (second_call(before) && c->state == FW89_CALL_HELD)
		second_failed(c->cause);
	if (second_cancel && second_call(c->state))
		fw89_call_hang_up();
	second_cancel = false;
	if (before == FW89_CALL_ENDED && c->state != FW89_CALL_ENDED) {
		/* Another call before the ended one was cleared: its time is not this one's. */
		ui_call.connected = ui_call.frozen = false;
		ui_call.duration_ms = 0;
	}
	ui_call.st = *c;
	ui_call.waiting = false;
	if ((c->state == FW89_CALL_ACTIVE && !c->cause && !active_call(before) && before != FW89_CALL_HELD &&
	     before != FW89_CALL_RECONNECTING && !waiting_call(before)) || (c->state == FW89_CALL_ACTIVE_AND_HELD && waiting_call(before))) {
		ui_call.connected = true;
		ui_call.active_ms = ui_ms();
		ui_call.duration_ms = 0;
	}
	/* Each party has its own time. */
	if (leg && !waiting_call(c->state)) {
		ui_call.connected = leg->connected;
		if (leg->connected)
			ui_call.active_ms = leg->active_ms;
	}
	if (c->state == FW89_CALL_ENDED && before != FW89_CALL_ENDED) {
		if (ui_call.connected && before != FW89_CALL_NONE)
			ui_call.duration_ms = ui_ms() - ui_call.active_ms;
		if (!ui_call_shown) {
			/* Not on the screen (the call was never shown here): say so, and let it go. */
			ui_toast_show(ui_tr("ui.call_ended"), FW89_ICON_X);
			fw89_call_dismiss_ended();
			ui_show_front();
			return;
		}
	}
	if (ui_call_shown) {
		if ((before != c->state || was_ending != ending_call()) && call_s->obj)
			call_softkeys(call_s);
		call_refresh();
		ui_layer_call();
	} else if (before != FW89_CALL_ACTIVE || c->state != before || c->cause) {
		ui_call_shown = true;
		ui_show_front();
	}
}

static uint32_t screen_tick(void) {
	char buf[16];
	uint32_t ms = call_ms(), s = ms / 1000;

	if (ui_call_shown && ui_call.waiting && ui_ms() - ui_call.dialled_ms >= CALL_CONFIRM_MS) {
		if (second_call(ui_call.st.state)) {
			ui_error_show(ui_tr("ui.call_failed"));
			ui_call.st.state = FW89_CALL_NONE; /* no word on how it ended */
			ui_call_state(&first);
			return UI_TICK_ACTIVE;
		}
		call_abandon(true);
		return UI_TICK_ACTIVE;
	}
	if (auto_answer && ui_ms() - auto_ms >= AUTO_ANSWER_MS)
		auto_answer_due();
	if (!ui_call_shown)
		return UI_TICK_NONE;
	uint32_t next = ui_call.waiting ? ui_tick_until(ui_call.dialled_ms + CALL_CONFIRM_MS)
	                : auto_answer   ? ui_tick_until(auto_ms + AUTO_ANSWER_MS)
	                                : UI_TICK_NONE;
	if (ui_call.connected && !ui_call.frozen)
		next = ui_tick_min(next, 1000u - ms % 1000u);
	if (!call_s->obj || s == call_w.last_s)
		return next;
	call_w.last_s = s;
	time_text(buf, sizeof(buf));
	ui_label_update(call_w.time, buf);
	ui_changed();
	return next;
}

uint32_t ui_call_tick(void) {
	return ui_tick_min(ui_tick_min(tones_tick(), hold_tick()), screen_tick());
}

/* "ui-status call=none|dialing|alerting|incoming|active|held|ended|lost number=N cause=N
 * callms=N": what services/telephony would publish; callms freezes the call's time. */
int ui_call_status_set(const char *k, const char *v) {
	static const char *const names[] = {"none", "dialing", "alerting", "incoming", "active",
	                                    "held", "ended", "waiting", "waiting-held", "two", "joining", "conference",
	                                    "lost", "dialing-held", "alerting-held"};

	if (!strcmp(k, "callms")) {
		char *end;
		long ms = strtol(v, &end, 10);

		if (*end != '\0' || ms < 0)
			return false;
		ui_call.connected = true;
		ui_call.frozen = true;
		ui_call.frozen_ms = (uint32_t)ms;
		if (ui_call_shown)
			call_refresh();
		return true;
	}

	if (!strcmp(k, "call")) {
		for (uint8_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
			if (!strcmp(v, names[i])) {
				struct ui_call_details c = ui_call.st;

				if (i == FW89_CALL_NONE)
					memset(&c, 0, sizeof(c));
				c.state = i;
				ui_call_event(&c);
				return true;
			}
		}
		return false;
	}
	if (!strcmp(k, "number")) {
		if (strlen(v) > FW89_PHONE_NUMBER_MAX)
			return false;
		snprintf(ui_call.st.number, sizeof(ui_call.st.number), "%s", v);
		if (ui_call_shown)
			call_refresh();
		return true;
	}
	if (!strcmp(k, "cause")) {
		char *end;

		ui_call.st.cause = (uint8_t)strtoul(v, &end, 10);
		if (ui_call_shown && (call_over() || ending_call())) {
			if (call_s->obj)
				call_softkeys(call_s);
			call_refresh();
		}
		return *end == '\0';
	}
	return false;
}
