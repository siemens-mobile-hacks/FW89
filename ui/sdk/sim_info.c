/* SPDX-License-Identifier: MIT */
/* fw89/system/sim.h from the telephony service's record; on the CX70, which has no telephony, from
 * the platform's reading of its card. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/sim.h>

#if defined(FW89_TELEPHONY)
#define CARD 1
#include <telephony/sim_info.h>
#include <telephony/telephony.h>
#elif defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
#define CARD 1
#include <platform/sgold_sim.h>
#include <siegsm/sim_info.h>
#endif

#ifdef CARD

_Static_assert(
        (int)FW89_SIM_ITEMS == SIM_ITEMS && (int)FW89_SIM_SEARCH == SIM_ITEM_SEARCH &&
                (int)FW89_SIM_LOCATION == SIM_ITEM_LOCATION && (int)FW89_SIM_LISTS == SIM_LISTS &&
                (int)FW89_SIM_DIALLED == SIM_LIST_DIALLED &&
                (int)FW89_SIM_FAULT_START == SIM_FAULT_START && (int)FW89_SIM_STARTED == SIM_UP &&
                (int)FW89_SIM_SPEED_REFUSED == SIM_PPS_FAILED && FW89_SIM_ATR_MAX == SIM_ATR_MAX,
        "fw89/system/sim.h mirrors siegsm/sim_info.h");

#define COPY(to, from)                                                                             \
	do {                                                                                           \
		_Static_assert(sizeof(to) == sizeof(from), "fw89/system/sim.h mirrors siegsm/sim_info.h"); \
		memcpy(&(to), &(from), sizeof(to));                                                        \
	} while (0)
#define SAME(field) COPY(out->field, card->field)

static void copy(struct fw89_sim_info *out, const struct sim_info *card) {
	const struct sim_status *s = &card->status;

	out->now_s = card->now_s;
	out->start = s->state;
	out->attempts = s->attempts;
	COPY(out->atr, s->bytes);
	out->atr_len = s->len;
	out->pps = s->pps;
	out->etu = s->etu;
	out->supply_failed = s->supply != 0;
	out->line_low = s->reset_bytes || s->reset_errors;
	out->first_byte_us = s->first_byte_us;
	out->starts = s->starts;

	SAME(up);
	SAME(seen);
	SAME(pin_open);
	SAME(clock_stopped);
	SAME(have);
	SAME(missing);
	SAME(iccid);
	SAME(imsi);
	SAME(phase);
	SAME(services);
	SAME(operator);
	SAME(languages);
	SAME(admin);
	SAME(location);
	SAME(routing);
	SAME(preferred);
	SAME(preferred_act);
	SAME(forbidden);
	SAME(search);
	SAME(contacts_valid);
	SAME(barred_valid);
	SAME(usim);
	SAME(directory);
	SAME(characteristics);
	SAME(codes);
	SAME(read_s);
	for (unsigned i = 0; i < SIM_LISTS; i++)
		out->lists[i] = (struct fw89_sim_list_use){.places = card->lists[i].places,
		        .read = card->lists[i].read,
		        .used = card->lists[i].used,
		        .unread = card->lists[i].unread,
		        .absent = card->lists[i].absent};

	SAME(commands);
	SAME(sent);
	SAME(received);
	SAME(answered);
	SAME(slowest_us);
	SAME(nulls);
	SAME(answer_us);
	SAME(slowest_ins);
	SAME(slowest_file);
	SAME(timeouts);
	SAME(line_errors);
	SAME(failed);
	SAME(repaired);
	SAME(troubles);
	SAME(memory_retries);
	SAME(resets_timeout);
	SAME(resets_line);
	SAME(failed_starts);
	SAME(parity);
	SAME(overruns);
	SAME(clock_stops);
	SAME(lost);
	SAME(lost_s);
	SAME(back_s);
	SAME(toolkit_commands);
	SAME(toolkit_messages);
	SAME(refreshes);
	SAME(other_answers);
	SAME(failures);
	_Static_assert(FW89_SIM_ANSWERS == SIM_ANSWERS && FW89_SIM_FAILURES == SIM_FAILURES, "lengths");
	for (unsigned i = 0; i < SIM_ANSWERS; i++)
		out->answers[i] = (struct fw89_sim_answer){.sw = card->answers[i].sw,
		        .file = card->answers[i].file,
		        .count = card->answers[i].count,
		        .ins = card->answers[i].ins};
	for (unsigned i = 0; i < SIM_FAILURES; i++) {
		const struct sim_failure *f = &card->last[i];

		out->last[i] = (struct fw89_sim_failure){.at_s = f->at_s,
		        .file = f->file,
		        .sw = f->sw,
		        .fault = f->fault,
		        .ins = f->ins,
		        .state = f->state,
		        .repaired = f->repaired};
	}
}
#endif

int fw89_sim_info(struct fw89_sim_info *out) {
	memset(out, 0, sizeof(*out));
#ifdef CARD
	struct sim_info *card;
#ifndef FW89_TELEPHONY
	if (!sgold_sim_used())
		return -ENODEV;
#endif
	card = malloc(sizeof(*card));
	if (!card)
		return -ENOMEM;
#ifdef FW89_TELEPHONY
	struct telephony_sim_use use;

	telephony_sim_info(card, &use);
	out->gsm_off = use.gsm_off;
	out->down = use.down;
	out->reading = use.reading;
	out->registered =
	        use.registration == TELEPHONY_REGISTERED || use.registration == TELEPHONY_ROAMING;
	out->pin_asked = use.registration == TELEPHONY_PIN_REQUIRED;
#else
	sim_info(card);
	out->reading = sgold_sim_reading();
#endif
	copy(out, card);
	free(card);
	return 0;
#else
	return -ENODEV;
#endif
}

int fw89_sim_read(bool all) {
#if defined(FW89_TELEPHONY)
	return telephony_sim_look(all);
#elif defined(CARD)
	return sgold_sim_look(all);
#else
	(void)all;
	return -ENODEV;
#endif
}
