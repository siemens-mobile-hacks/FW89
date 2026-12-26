/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>

#include <siegsm/sim.h>
#include <siegsm/stk.h>
#include <telephony/menu.h>

#include "toolkit.h"

struct telephony_menu {
	struct siegsm_menu *card;
	uint8_t pending[3];
	char text[STK_TEXT];
};

int telephony_menu_open(struct telephony_menu **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!sim_up())
		return -ENOTCONN;
	struct telephony_menu *m = calloc(1, sizeof(*m));
	if (!m)
		return -ENOMEM;
	m->card = telephony_toolkit_menu();
	if (!m->card) {
		free(m);
		return -ENOENT;
	}
	*out = m;
	return m->card->count;
}

const char *telephony_menu_label(struct telephony_menu *m, unsigned index) {
	if (!m || index > m->card->count)
		return NULL;
	return m->card->strings + (index ? m->card->labels[index - 1] : 0);
}

int telephony_menu_select(struct telephony_menu *m, unsigned index, const char **text) {
	if (!m || !text || !index || index > m->card->count)
		return -EINVAL;
	if (m->pending[1])
		return -EBUSY;
	if (!sim_up())
		return -ENOTCONN;
	int rc = siegsm_menu_select(telephony_toolkit_take(), m->card->ids[index - 1], m->text, m->pending);
	telephony_toolkit_give();
	if (!rc)
		*text = m->text;
	return rc;
}

void telephony_menu_done(struct telephony_menu *m) {
	if (m && m->pending[1]) {
		if (sim_up()) {
			siegsm_menu_done(telephony_toolkit_take(), m->pending);
			telephony_toolkit_give();
		}
		m->pending[1] = 0;
	}
}

void telephony_menu_close(struct telephony_menu *m) {
	telephony_menu_done(m);
	if (m)
		free(m->card);
	free(m);
}
