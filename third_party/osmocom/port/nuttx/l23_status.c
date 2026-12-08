/* SPDX-License-Identifier: MIT */
/*
 * The registration for the phone's status bar (api/osmo_l23_status.h): the first ms of the
 * app's list, its cell selection, the mobility management's idle substate and the names the
 * network sent. The home network is the one whose PLMN starts the SIM's IMSI. The modem app
 * has no circuit-switched mobility management (its substate stays 0): its registration is the
 * GPRS attach (libosmo-gprs's GMM entity, MS FSM) and its operator the network's name from
 * the attach accept, else the routing area's PLMN; its cell selection does not measure, so
 * the signal is whoever's asks (the layer's level of the serving cell, set by the port's user).
 */
#include <errno.h>
#include <string.h>

#include <osmocom/bb/common/ms.h>
#include <osmocom/bb/common/vty.h>
#include <osmocom/bb/mobile/gsm322.h>
#include <osmocom/bb/mobile/gsm48_mm.h>
#include <osmocom/core/linuxlist.h>
#include <osmocom/core/utils.h>
#include <osmocom/gprs/gmm/gmm_ms_fsm.h>
#include <osmocom/gprs/gmm/gmm_private.h>
#include <osmocom/gsm/gsm23003.h>
#include <osmocom/gsm/gsm48.h>

#include "osmo_l23_status.h"

/* Weak: the mobile app links no GMM. */
extern struct gprs_gmm_ctx *g_gmm_ctx __attribute__((weak));

static uint8_t (*serving_rxlev)(void);

void osmo_l23_set_serving_rxlev(uint8_t (*rxlev)(void)) {
	serving_rxlev = rxlev;
}

/* The modem app's story: the GMM entity and its state, if any. */
static const struct gprs_gmm_entity *gmme(void) {
	if (!&g_gmm_ctx || !g_gmm_ctx)
		return NULL;
	return llist_first_entry_or_null(&g_gmm_ctx->gmme_list, struct gprs_gmm_entity, list);
}

static bool home_plmn(uint16_t mcc, uint16_t mnc, bool mnc_3_digits, const char *imsi) {
	size_t mnc_len = mnc_3_digits ? 3u : 2u;

	return strlen(imsi) >= 3u + mnc_len &&
	       mcc == (uint16_t)(imsi[0] - '0') * 100 + (uint16_t)(imsi[1] - '0') * 10 +
	              (uint16_t)(imsi[2] - '0') &&
	       strncmp(osmo_mnc_name(mnc, mnc_3_digits), imsi + 3, mnc_len) == 0;
}

static void modem_status(struct osmocom_ms *ms, struct l23_status *out) {
	const struct gprs_gmm_entity *g = gmme();
	const char *name;

	if (g && g->ms_fsm.fi->state == GPRS_GMM_MS_ST_REGISTERED) {
		const struct osmo_plmn_id plmn = {.mcc = g->ra.mcc, .mnc = g->ra.mnc,
		                                  .mnc_3_digits = g->ra.mnc_3_digits};

		out->registration = home_plmn(g->ra.mcc, g->ra.mnc, g->ra.mnc_3_digits, ms->subscr.imsi) ?
		                    L23_REGISTERED : L23_ROAMING;
		name = g->name_short[0] ? g->name_short : g->name_long[0] ? g->name_long :
		       osmo_plmn_name(&plmn);
	} else {
		out->registration = serving_rxlev && serving_rxlev() ? L23_SEARCHING : L23_UNREGISTERED;
		name = "";
	}
	if (serving_rxlev && serving_rxlev()) {
		int dbm = (int)serving_rxlev() - 110;

		out->signal = dbm >= -75 ? 4 : dbm >= -85 ? 3 : dbm >= -95 ? 2 : dbm >= -105 ? 1 : 0;
	}
	OSMO_STRLCPY_ARRAY(out->operator, name);
}

#include "osmo_l23_status.h"

int osmo_l23_status(struct l23_status *out) {
	struct osmocom_ms *ms;
	const struct gsm322_cellsel *cs;
	const struct gsm48_mmlayer *mm;
	const char *name;

	/* Before the app's main() the list is all zero, not yet its own head. */
	if (!ms_list.next || llist_empty(&ms_list))
		return -ENOTCONN;
	ms = llist_first_entry(&ms_list, struct osmocom_ms, entity);
	if (!ms->started)
		return -ENOTCONN;
	cs = &ms->cellsel;
	mm = &ms->mmlayer;
	memset(out, 0, sizeof(*out));
	OSMO_STRLCPY_ARRAY(out->msisdn, ms->subscr.msisdn);
	if (ms->subscr.sim_pin_required) {
		out->registration = L23_PIN_REQUIRED;
	} else if (!ms->subscr.sim_valid) {
		out->registration = L23_OFF;
	} else if (mm->substate == 0) {
		modem_status(ms, out);
		return 0;
	} else {
		switch (mm->substate) {
		case GSM48_MM_SST_NO_CELL_AVAIL:
		case GSM48_MM_SST_PLMN_SEARCH:
		case GSM48_MM_SST_PLMN_SEARCH_NORMAL:
			out->registration = L23_SEARCHING;
			break;
		case GSM48_MM_SST_NORMAL_SERVICE: {
			const struct osmo_plmn_id *plmn = &cs->sel_cgi.lai.plmn;
			const char *imsi = ms->subscr.imsi;
			size_t mnc = strlen(imsi) >= 6 && plmn->mnc_3_digits ? 3u : 2u;

			out->registration = strlen(imsi) >= 3u + mnc &&
			                    plmn->mcc == (uint16_t)(imsi[0] - '0') * 100 +
			                    (uint16_t)(imsi[1] - '0') * 10 + (uint16_t)(imsi[2] - '0') &&
			                    strncmp(osmo_mnc_name(plmn->mnc, plmn->mnc_3_digits), imsi + 3, mnc) == 0 ?
			                    L23_REGISTERED : L23_ROAMING;
			break;
		}
		case GSM48_MM_SST_NO_IMSI:
			out->registration = L23_OFF;
			break;
		default:
			out->registration = L23_UNREGISTERED;
			break;
		}
	}
	if (cs->selected) {
		int dbm = cs->rla_c_dbm;

		out->signal = dbm >= -75 ? 4 : dbm >= -85 ? 3 : dbm >= -95 ? 2 : dbm >= -105 ? 1 : 0;
	}
	name = mm->name_short[0] ? mm->name_short : mm->name_long[0] ? mm->name_long :
	       cs->selected ? osmo_plmn_name(&cs->sel_cgi.lai.plmn) : "";
	OSMO_STRLCPY_ARRAY(out->operator, name);
	return 0;
}
