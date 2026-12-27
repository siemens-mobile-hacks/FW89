/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>

#include <siegsm/l23/osmo_l23_sim.h>
#include <siegsm/sim.h>
#include <telephony/sim_info.h>
#include <telephony/telephony.h>

#include "network.h"

void telephony_sim_info(struct sim_info *card, struct telephony_sim_use *use) {
	struct telephony_status now = {0};

	sim_info(card);
	(void)telephony_status(&now);
	memset(use, 0, sizeof(*use));
	use->registration = now.registration;
	use->gsm_off = now.registration == TELEPHONY_RADIO_OFF;
	use->down = !telephony_status_up() && !use->gsm_off;
	use->reading = osmo_l23_sim_looking();
}

int telephony_sim_look(bool all) {
	if (!telephony_status_up())
		return -ENETDOWN;
	if (!sim_up())
		return -ENXIO;
	if (telephony_call_live())
		return -EBUSY;
	return osmo_l23_sim_look(all);
}
