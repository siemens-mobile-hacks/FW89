/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/clock.h>
#include "sim_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <fw89/fw89.h>

#include "sim_decode.h"

struct text {
	char *out;
	size_t size, len;
	const struct fw89_sim_info *i;
	enum sim_reader reader;
	time_t start; /* the clock at the switch-on */
};

static void add(struct text *t, const char *format, ...) __attribute__((format(__printf__, 2, 3)));
static void add(struct text *t, const char *format, ...) {
	va_list ap;

	va_start(ap, format);
	int n = vsnprintf(t->out + t->len, t->size - t->len, format, ap);
	va_end(ap);
	if (n > 0)
		t->len = t->len + (size_t)n < t->size ? t->len + (size_t)n : t->size - 1;
}

static const char *tr(const char *id) {
	char whole[40];

	snprintf(whole, sizeof(whole), "developer.sim_%s", id);
	return fw89_tr(whole);
}

static void heading(struct text *t, const char *id) {
	add(t, "%s%s\n", t->reader == SIM_READER_SCREEN ? FW89_TEXT_VIEW_HEADING : "\n", tr(id));
}

static void label(struct text *t, const char *id) {
	add(t, "%s: ", tr(id));
}

static void word(struct text *t, const char *id, const char *value) {
	add(t, "%s: %s\n", tr(id), tr(value));
}

static void number(struct text *t, const char *id, unsigned long n) {
	add(t, "%s: %lu\n", tr(id), n);
}

/* Only what happened. */
static void some(struct text *t, const char *id, unsigned long n) {
	if (n)
		number(t, id, n);
}

/* On the screen the status bar's time. In a file the system log's: UTC, with the uptime to order by. */
static void moment(struct text *t, uint32_t at_s, bool seconds) {
	const time_t at = t->start + (time_t)at_s;
	struct tm tm;
	struct fw89_date_time local;

	if (t->reader == SIM_READER_FILE) {
		if (gmtime_r(&at, &tm))
			add(t, "%02d:%02d:%02d UTC", tm.tm_hour, tm.tm_min, tm.tm_sec);
		add(t, " (up=%lu)", (unsigned long)at_s);
	} else if (fw89_local_time_from_unix((uint32_t)at, &local) == 0) {
		add(t, "%02d:%02d", local.hour, local.minute);
		if (seconds)
			add(t, ":%02d", (int)(at % 60));
	}
}

static void duration(struct text *t, uint32_t us) {
	if (us < 10000)
		add(t, "%lu.%lu %s", (unsigned long)(us / 1000), (unsigned long)(us % 1000 / 100),
		        tr("ms"));
	else
		add(t, "%lu %s", (unsigned long)(us / 1000), tr("ms"));
}

/* On the screen with a dash that no line breaks at. */
static void network(struct text *t, const char *n) {
	if (t->reader == SIM_READER_SCREEN)
		add(t, "%.3s–%s", n, n + 4);
	else
		add(t, "%s", n);
}

static void command(struct text *t, uint8_t ins, uint16_t file) {
	const char *name = sim_command(ins);

	if (name)
		add(t, "%s", name);
	else
		add(t, "%02X", ins);
	if (!file)
		return;
	name = sim_file(file);
	add(t, " %04X%s%s%s", file, name ? " (" : "", name ? name : "", name ? ")" : "");
}

static bool have(const struct text *t, enum fw89_sim_item item) {
	return t->i->have[item] != 0;
}

static bool missing(const struct text *t, enum fw89_sim_item item) {
	return (t->i->missing[item / 8] >> item % 8 & 1) != 0;
}

/* The line on top, and a second one if there is more to say. */
static void summary(struct text *t) {
	static const char *const states[] = {[SIM_NOT_STARTED] = "is_off",
	        [SIM_NO_SUPPLY] = "is_no_supply",
	        [SIM_NO_CARD] = "is_no_card",
	        [SIM_LINE_LOW] = "is_line_low",
	        [SIM_GARBLED] = "is_garbled",
	        [SIM_REFUSED_SPEED] = "is_refused_speed",
	        [SIM_DEAD] = "is_dead",
	        [SIM_BLOCKED] = "is_blocked",
	        [SIM_ASKS_PIN] = "is_asking"};
	const struct fw89_sim_info *i = t->i;
	enum sim_state state = sim_state(i);
	enum sim_line line = sim_line(i);

	if (i->gsm_off)
		add(t, "%s\n", tr(i->seen ? "is_gsm_off" : "is_gsm_off_unused"));
	else if (state == SIM_LOST) {
		add(t, "%s ", tr("is_lost"));
		moment(t, i->lost_s, false);
		add(t, "\n");
	} else if (state == SIM_NOT_STARTED && i->start == FW89_SIM_NOT_STARTED)
		add(t, "%s\n", tr("is_not_started"));
	else if (state != SIM_WORKS)
		add(t, "%s\n", tr(states[state]));
	if (i->down && !i->gsm_off)
		add(t, "%s\n", tr("is_down"));
	switch (line) {
		case SIM_LINE_UNUSED:
			break;
		case SIM_LINE_CLEAN:
			add(t, "%s\n", tr("line_clean"));
			break;
		case SIM_LINE_RESENT:
			add(t, "%s\n", tr("line_resent"));
			break;
		case SIM_LINE_FAULTS:
			add(t, "%s: %lu\n", tr("line_faults"), (unsigned long)i->troubles);
			break;
		case SIM_LINE_REPAIRED:
			add(t, "%s: %lu. %s\n", tr("line_errors"), (unsigned long)i->failed,
			        tr("line_repaired"));
			break;
		case SIM_LINE_BACK:
			add(t, "%s ", tr("is_lost"));
			moment(t, i->lost_s, false);
			add(t, ", %s ", tr("line_back"));
			moment(t, i->back_s, false);
			add(t, "\n");
			break;
		case SIM_LINE_FAILED:
			add(t, "%s: %lu, %s: %lu\n", tr("line_errors"), (unsigned long)i->failed,
			        tr("line_failed"), (unsigned long)(i->failed - i->repaired));
			break;
	}
	if (i->reading)
		add(t, "%s\n", tr("reading"));
}

static void digits(struct text *t, const char *id, const char *whole, unsigned start,
        enum sim_numbers numbers) {
	if (numbers == SIM_NUMBERS_NONE)
		add(t, "%s: %s\n", tr(id), tr("not_shown"));
	else if (numbers == SIM_NUMBERS_START)
		add(t, "%s: %.*s…\n", tr(id), (int)start, whole);
	else
		add(t, "%s: %s\n", tr(id), whole);
}

static void services(struct text *t) {
	static const struct {
		uint8_t n;
		const char *id;
	} names[] = {{2, "service_contacts"}, {3, "service_fdn"}, {4, "service_sms"},
	        {9, "service_number"}, {13, "service_last"}, {17, "service_name"},
	        {7, "service_networks"}, {43, "service_networks_act"}, {14, "service_cells"},
	        {5, "service_charge"}, {18, "service_numbers"}, {31, "service_bdn"},
	        {29, "service_toolkit"}, {28, "service_control"}, {26, "service_download"},
	        {38, "service_gprs"}, {35, "service_reports"}, {51, "service_pnn"},
	        {53, "service_mailbox"}};

	for (unsigned on = 1; on <= 3; on += 2) {
		unsigned found = 0;

		for (unsigned k = 0; k < sizeof(names) / sizeof(names[0]); k++) {
			unsigned state = sim_service(t->i, names[k].n);

			if (state == 0 || (state == 3) != (on == 1))
				continue;
			if (!found)
				label(t, on == 1 ? "services" : "services_off");
			add(t, "%s%s", found++ ? ", " : "", tr(names[k].id));
		}
		if (found)
			add(t, "\n");
	}
}

/* Why the card's lists can't be read, NULL if they can. */
static const char *closed(const struct fw89_sim_info *i) {
	if (i->gsm_off)
		return "why_gsm_off";
	switch (sim_state(i)) {
		case SIM_WORKS:
			return NULL;
		case SIM_ASKS_PIN:
			return "why_pin";
		case SIM_BLOCKED:
		case SIM_DEAD:
			return "why_blocked";
		default:
			return "why_no_answer";
	}
}

static void use(struct text *t, const struct fw89_sim_list_use *l, bool sms) {
	add(t, "%u %s %u", l->used, tr("of"), l->places);
	if (sms && l->unread)
		add(t, ", %s %u", tr("unread"), l->unread);
}

/* How full the card's lists are: contacts and messages always, the others if the card has them. */
static void lists(struct text *t) {
	static const struct {
		uint8_t list, service;
		const char *id;
	} rows[] = {{FW89_SIM_CONTACTS, 2, "contacts"}, {FW89_SIM_SMS, 4, "messages"},
	        {FW89_SIM_OWN, 9, "own"}, {FW89_SIM_SERVICE, 18, "service"},
	        {FW89_SIM_DIALLED, 13, "dialled"}, {FW89_SIM_FIXED, 3, "fixed"}};
	const struct fw89_sim_info *i = t->i;
	const char *why = closed(i);

	for (unsigned k = 0; k < sizeof(rows) / sizeof(rows[0]); k++) {
		const struct fw89_sim_list_use *l = &i->lists[rows[k].list];
		const bool all = l->places && l->read >= l->places, sms = rows[k].list == FW89_SIM_SMS;
		const bool none =
		        l->absent || (have(t, FW89_SIM_SERVICES) && sim_service(i, rows[k].service) != 3);

		if (k > 1 && (none || !l->places))
			continue;
		label(t, rows[k].id);
		if (none) {
			add(t, "%s", tr("absent"));
		} else if (why && !(i->gsm_off && all)) {
			add(t, "%s: %s", tr("unreadable"), tr(why));
			if (all) {
				add(t, " (%s ", tr("before"));
				use(t, l, sms);
				add(t, ")");
			}
		} else if (all) {
			use(t, l, sms);
		} else {
			add(t, "%s", tr(i->reading ? "being_read" : l->places ? "read_partly" : "not_read"));
			if (l->places)
				add(t, ", %u %s %u", l->read, tr("of"), l->places);
		}
		add(t, "\n");
	}
}

static void card(struct text *t, enum sim_numbers numbers) {
	const struct fw89_sim_info *i = t->i;
	char imsi[17], line[64], home[8];

	heading(t, "card");
	if (!i->seen && !have(t, FW89_SIM_ICCID)) {
		word(t, "present",
		        i->start == FW89_SIM_NOT_STARTED ? "present_unknown"
		        : i->atr_len                     ? "present_garbled"
		                                         : "present_no");
		lists(t);
		return;
	}
	word(t, "present",
	        !i->up && i->lost_s > i->back_s ? "present_gone"
	        : i->gsm_off                    ? "present_before"
	        : i->up                         ? "present_yes"
	                                        : "present_gone");
	lists(t);
	if (have(t, FW89_SIM_OPERATOR) && i->have[FW89_SIM_OPERATOR] > 1) {
		sim_name(i->operator_name+ 1, i->have[FW89_SIM_OPERATOR] - 1u, line, sizeof(line));
		if (line[0])
			add(t, "%s: %s\n", tr("operator"), line);
	}
	if (have(t, FW89_SIM_IMSI)) {
		sim_digits(i->imsi + 1, i->have[FW89_SIM_IMSI] - 1u, 1, imsi, sizeof(imsi));
		unsigned mnc = i->have[FW89_SIM_ADMIN] > 3 ? i->admin[3] & 15 : 0;
		if (sim_home(imsi, mnc, home)) {
			label(t, "home");
			network(t, home);
			if (mnc == 2 || mnc == 3)
				add(t, " (%s %u)", tr("mnc_digits"), mnc);
			else
				add(t, " (%s)", tr("mnc_unknown"));
			add(t, "\n");
		}
		digits(t, "imsi", imsi, mnc == 3 ? 6 : 5, numbers);
	}
	if (have(t, FW89_SIM_ICCID)) {
		sim_digits(i->iccid, i->have[FW89_SIM_ICCID], 0, line, sizeof(line));
		digits(t, "iccid", line, 7, numbers);
	}
	if (have(t, FW89_SIM_PHASE) || i->usim >= 0) {
		label(t, "type");
		add(t, "%s", i->usim > 0 ? "SIM + USIM" : "SIM");
		if (have(t, FW89_SIM_PHASE))
			add(t, ", %s %s", tr("phase"),
			        i->phase == 0   ? "1"
			        : i->phase == 2 ? "2"
			        : i->phase == 3 ? "2+"
			                        : "?");
		add(t, "\n");
	}
	if (have(t, FW89_SIM_LANGUAGES)) {
		static const char *const names[] = {"de", "en", "it", "fr", "es", "nl", "sv", "da", "pt",
		        "fi", "no", "el", "tr", "hu", "pl"};
		unsigned found = 0;

		for (unsigned k = 0; k < i->have[FW89_SIM_LANGUAGES]; k++) {
			if (i->languages[k] >= sizeof(names) / sizeof(names[0]))
				continue;
			if (!found)
				label(t, "languages");
			add(t, "%s%s", found++ ? ", " : "", names[i->languages[k]]);
		}
		if (found)
			add(t, "\n");
	}
	services(t);
}

/* lock: what it is that the code opens, for the PIN alone. */
static void code(struct text *t, const char *id, uint8_t status, const char *lock, bool puk) {
	add(t, "%s: ", tr(id));
	if (lock && (status & 0x80))
		add(t, "%s, ", tr(lock));
	if (!(status & 0x80))
		add(t, "%s\n", tr("code_unset"));
	else if (!(status & 15))
		add(t, "%s\n", tr(puk ? "code_dead" : "code_blocked"));
	else
		add(t, "%s %u\n", tr("tries"), status & 15);
}

static void on_off(struct text *t, const char *id, int on) {
	word(t, id, on < 0 ? "not_read" : on ? "on" : "off");
}

static void codes(struct text *t) {
	const struct fw89_sim_info *i = t->i;

	if (i->directory) {
		bool pin = !(i->characteristics & 0x80);

		heading(t, "codes");
		code(t, "pin", i->codes[0], pin ? "on" : "off", false);
		if (pin && i->up && (i->codes[0] & 15))
			word(t, "pin_given", i->pin_open ? "yes" : "no");
		code(t, "puk", i->codes[1], NULL, true);
		code(t, "pin2", i->codes[2], NULL, false);
		code(t, "puk2", i->codes[3], NULL, true);
		if (sim_service(i, 3) == 3)
			on_off(t, "fdn", i->contacts_valid < 0 ? -1 : !i->contacts_valid);
		if (sim_service(i, 31) == 3)
			on_off(t, "bdn", i->barred_valid);
	}
}

static void area(struct text *t, const char *id, const uint8_t *a, bool routing) {
	static const char *const states[] = {
	        "area_updated", "area_not_updated", "area_plmn", "area_la"};
	char n[8];
	unsigned lac = (unsigned)(a[3] << 8 | a[4]);
	uint8_t status = a[6];

	label(t, id);
	if (sim_network(a, n))
		network(t, n);
	else
		add(t, "–");
	if (lac != 0 && lac != 0xFFFE && lac != 0xFFFF)
		add(t, ", LAC %u", lac);
	if (routing && a[5] != 0xFF)
		add(t, ", RAC %u", a[5]);
	if ((status & 7) < 4)
		add(t, ", %s", tr(states[status & 7]));
	add(t, "\n");
}

static void networks_list(
        struct text *t, const char *id, const uint8_t *list, unsigned bytes, unsigned each) {
	unsigned found = 0;
	char n[8];

	label(t, id);
	for (unsigned at = 0; at + each <= bytes; at += each)
		if (sim_network(list + at, n)) {
			add(t, "%s", found++ ? ", " : "");
			network(t, n);
		}
	add(t, "%s\n", found ? "" : tr("none"));
}

static void networks(struct text *t) {
	const struct fw89_sim_info *i = t->i;
	const enum fw89_sim_item any[] = {FW89_SIM_LOCATION, FW89_SIM_ROUTING, FW89_SIM_PREFERRED,
	        FW89_SIM_PREFERRED_ACT, FW89_SIM_FORBIDDEN, FW89_SIM_SEARCH};
	bool some_read = false;

	for (unsigned k = 0; k < sizeof(any) / sizeof(any[0]); k++)
		some_read = some_read || have(t, any[k]);
	if (!some_read)
		return;
	heading(t, "networks");
	if (i->have[FW89_SIM_LOCATION] >= 7)
		area(t, "location", i->location, false);
	if (i->have[FW89_SIM_ROUTING] >= 7)
		area(t, "routing", i->routing, true);
	if (have(t, FW89_SIM_PREFERRED_ACT))
		networks_list(t, "preferred", i->preferred_act, i->have[FW89_SIM_PREFERRED_ACT], 5);
	else if (have(t, FW89_SIM_PREFERRED))
		networks_list(t, "preferred", i->preferred, i->have[FW89_SIM_PREFERRED], 3);
	else if (missing(t, FW89_SIM_PREFERRED))
		word(t, "preferred", "no_file");
	if (have(t, FW89_SIM_FORBIDDEN))
		networks_list(t, "forbidden", i->forbidden, i->have[FW89_SIM_FORBIDDEN], 3);
	if (have(t, FW89_SIM_SEARCH)) {
		label(t, "search");
		if (i->search)
			add(t, "%u %s\n", i->search * 6u, tr("min"));
		else
			add(t, "%s\n", tr("never"));
	}
}

static void line(struct text *t) {
	const struct fw89_sim_info *i = t->i;
	struct sim_atr_facts a;

	if (i->start == FW89_SIM_NOT_STARTED)
		return;
	heading(t, "electrical");
	if (i->atr_len) {
		label(t, "atr");
		for (unsigned k = 0; k < i->atr_len && k < sizeof(i->atr); k++)
			add(t, "%s%02X", k ? " " : "", i->atr[k]);
		add(t, "\n");
	} else {
		word(t, "atr", "none");
	}
	if (sim_atr_read(i->atr, i->atr_len, &a)) {
		word(t, "convention", a.inverse ? "inverse" : "direct");
		label(t, "protocol");
		for (unsigned k = 0, n = 0; k < 15; k++)
			if (a.protocols >> k & 1)
				add(t, "%sT=%u", n++ ? ", " : "", k);
		add(t, "\n");
		add(t, "%s: %u/%u\n", tr("speed_offered"), a.f, a.d);
		if (a.classes) {
			static const char *const volts[] = {"5 V", "3 V", "1.8 V"};

			label(t, "classes");
			for (unsigned k = 0, n = 0; k < 3; k++)
				if (a.classes >> k & 1)
					add(t, "%s%s", n++ ? ", " : "", volts[k]);
			add(t, "\n");
		}
		if (!a.whole)
			word(t, "atr_state", "atr_cut");
	} else if (i->atr_len) {
		word(t, "atr_state", "atr_unknown");
	}
	add(t, "%s: 2.9 V%s%s\n", tr("voltage"), i->supply_failed ? ", " : "",
	        i->supply_failed ? tr("supply_failed") : "");
	add(t, "%s: 3.25 MHz\n", tr("clock"));
	if (i->start == FW89_SIM_STARTED) {
		add(t, "%s: %u\n", tr("speed"), i->etu);
		word(t, "pps", i->pps ? "pps_done" : "pps_none");
	} else if (i->start == FW89_SIM_SPEED_REFUSED) {
		word(t, "pps", "pps_failed");
	}
	if (i->directory) {
		unsigned stop = i->characteristics;

		word(t, "clock_stop",
		        stop & 4   ? "stop_high"
		        : stop & 8 ? "stop_low"
		        : stop & 1 ? "yes"
		                   : "no");
	}
	some(t, "clock_stops", i->clock_stops);
	if (i->clock_stopped)
		word(t, "clock_now", "stopped");
	if (i->first_byte_us) {
		label(t, "first_byte");
		duration(t, i->first_byte_us);
		add(t, "\n");
	}
	if (i->attempts > 1)
		number(t, "attempts", i->attempts);
}

static void traffic(struct text *t) {
	const struct fw89_sim_info *i = t->i;

	heading(t, "traffic");
	number(t, "commands", i->commands);
	add(t, "%s: %lu / %lu\n", tr("bytes"), (unsigned long)i->sent, (unsigned long)i->received);
	if (i->answered) {
		label(t, "average");
		duration(t, (uint32_t)(i->answer_us / i->answered));
		add(t, "\n");
		label(t, "slowest");
		duration(t, i->slowest_us);
		add(t, ", ");
		command(t, i->slowest_ins, i->slowest_file);
		add(t, "\n");
	}
	some(t, "nulls", i->nulls);
	number(t, "failed", i->failed);
	if (i->failed)
		number(t, "repaired", i->repaired);
	some(t, "timeouts", i->timeouts);
	some(t, "line_broken", i->line_errors);
	number(t, "parity", i->parity);
	some(t, "overruns", i->overruns);
	some(t, "memory_retries", i->memory_retries);
	some(t, "resets_timeout", i->resets_timeout);
	some(t, "resets_line", i->resets_line);
	number(t, "starts", i->starts);
	some(t, "failed_starts", i->failed_starts);
	if (i->lost) {
		number(t, "lost", i->lost);
		label(t, "lost_last");
		moment(t, i->lost_s, false);
		add(t, "\n");
	}
	some(t, "toolkit_commands", i->toolkit_commands);
	some(t, "toolkit_messages", i->toolkit_messages);
	some(t, "refreshes", i->refreshes);
}

static void status_word(struct text *t, uint16_t sw) {
	const char *what = sim_word(sw);

	add(t, "%02X %02X%s%s", sw >> 8, sw & 0xFF, what ? " " : "", what ? fw89_tr(what) : "");
}

static void answers(struct text *t) {
	const struct fw89_sim_info *i = t->i;

	if (!i->answers[0].count)
		return;
	heading(t, "answers");
	for (unsigned k = 0; k < FW89_SIM_ANSWERS && i->answers[k].count; k++) {
		const struct fw89_sim_answer *a = &i->answers[k];

		add(t, "%u× ", a->count);
		status_word(t, a->sw);
		add(t, ": ");
		command(t, a->ins, a->file);
		add(t, "\n");
	}
	some(t, "other_answers", i->other_answers);
}

static void failures(struct text *t) {
	static const char *const starts[] = {[FW89_SIM_NO_ANSWER] = "start_none",
	        [FW89_SIM_ANSWER_CUT] = "start_cut",
	        [FW89_SIM_BAD_ANSWER] = "start_bad",
	        [FW89_SIM_ONLY_PARITY] = "start_parity",
	        [FW89_SIM_LINE_FAILED] = "start_line",
	        [FW89_SIM_SPEED_REFUSED] = "start_speed"};
	const struct fw89_sim_info *i = t->i;

	if (!i->failures)
		return;
	heading(t, "failures");
	for (unsigned k = 0; k < FW89_SIM_FAILURES && i->last[k].fault; k++) {
		const struct fw89_sim_failure *f = &i->last[k];

		moment(t, f->at_s, true);
		add(t, " ");
		switch (f->fault) {
			case FW89_SIM_FAULT_START:
				add(t, "%s\n",
				        f->state < sizeof(starts) / sizeof(starts[0]) && starts[f->state]
				                ? tr(starts[f->state])
				                : "?");
				continue;
			case FW89_SIM_FAULT_STATUS:
			case FW89_SIM_FAULT_CODE:
				status_word(t, f->sw);
				break;
			default:
				add(t, "%s",
				        tr(f->fault == FW89_SIM_FAULT_TIMEOUT ? "fault_timeout" : "fault_line"));
		}
		add(t, ": ");
		command(t, f->ins, f->file);
		if ((f->fault == FW89_SIM_FAULT_TIMEOUT || f->fault == FW89_SIM_FAULT_LINE) &&
		        f->repaired < 2)
			add(t, ", %s", tr(f->repaired ? "fault_repaired" : "fault_final"));
		add(t, "\n");
	}
	if (i->failures > FW89_SIM_FAILURES)
		number(t, "failures_before", i->failures - FW89_SIM_FAILURES);
}

size_t sim_text(const struct fw89_sim_info *i, enum sim_numbers numbers, enum sim_reader reader,
        char *out, size_t size) {
	struct text t = {.out = out,
	        .size = size,
	        .i = i,
	        .reader = reader,
	        .start = time(NULL) - (time_t)i->now_s};

	out[0] = '\0';
	summary(&t);
	card(&t, numbers);
	codes(&t);
	failures(&t);
	traffic(&t);
	answers(&t);
	networks(&t);
	line(&t);
	if (i->read_s) {
		add(&t, "\n%s ", tr("read_at"));
		moment(&t, i->read_s, false);
		add(&t, "\n");
	}
	return t.len;
}
