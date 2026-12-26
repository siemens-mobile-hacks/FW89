/* SPDX-License-Identifier: MIT */
/*
 * The cell monitor's data (telephony/cell.h): layer23's view of the cell (osmo_l23_cell: the
 * selected cell, its system information, the dedicated channel, the neighbours) and layer 1's
 * own values (platform/gsm_l1: the last level, the AFC, the frequency error of the cell search,
 * the power level and timing advance of the bursts). Read only, from any context.
 */
#include <errno.h>
#include <string.h>

#include <siegsm/l23/osmo_l23_cell.h>
#include <siegsm/gsm_l1.h>
#include <telephony/cell.h>
#include <telephony/telephony.h>

bool telephony_dedicated(void) {
	struct l23_cell l23;

	return telephony_radio_on() && osmo_l23_cell(&l23) == 0 && l23.dm;
}

bool telephony_transmit_level(uint8_t *band, uint8_t *pcl) {
	struct l23_cell l23;
	struct gsm_l1_rx_info rx;

	if (!telephony_radio_on() || osmo_l23_cell(&l23) != 0 || !l23.dm)
		return false;
	gsm_l1_rx_info(&rx);
	*band = l23.band;
	*pcl = rx.tx_power;
	return true;
}

int telephony_cell(struct telephony_cell *out) {
	struct l23_cell l23;
	struct gsm_l1_channel cell;
	struct gsm_l1_rx_info rx;
	int ret;

	memset(out, 0, sizeof(*out));
	out->band = TELEPHONY_BAND_NONE;
	out->bsic = 0xFF;
	out->level_dbm = -128;
	out->txpwr_max_cch = -128;
	out->rxlev_acc_min_db = -128;
	out->t3212 = -1;
	out->ccch_conf = 0xFF;
	out->ncc_permitted = 0xFF;
	out->tx_power_lvl = -128;
	for (unsigned i = 0; i < TELEPHONY_CELL_NEIGH_MAX; i++)
		out->neigh[i].bsic = 0xFF;

	if (!telephony_radio_on())
		return -ENOTCONN;
	ret = osmo_l23_cell(&l23);
	if (ret != 0)
		return ret;

	out->selected = l23.selected;
	out->cs_state = l23.cs_state;
	out->mm_state = l23.mm_state;
	out->arfcn = l23.arfcn;
	out->band = l23.band;
	out->bsic = l23.bsic;
	out->mcc = l23.mcc;
	out->mnc = l23.mnc;
	out->mnc_3_digits = l23.mnc_3_digits;
	out->lac = l23.lac;
	out->cell_id = l23.cell_id;
	out->si = l23.si;
	out->level_dbm = l23.level_dbm;
	out->c12_valid = l23.c12_valid;
	out->c1 = l23.c1;
	out->c2 = l23.c2;
	out->txpwr_max_cch = l23.ms_txpwr_max_cch;
	out->rxlev_acc_min_db = l23.rxlev_acc_min_db;
	out->resel_hyst_db = l23.cell_resel_hyst_db;
	out->t3212 = l23.t3212;
	out->ccch_conf = l23.ccch_conf;
	out->ncc_permitted = l23.ncc_permitted;
	out->neci = l23.neci;
	out->acs = l23.acs;
	out->gprs = l23.gprs;
	out->cell_barred = l23.cell_barred;
	out->dm = l23.dm;
	out->chan_nr = l23.chan_nr;
	out->tsc = l23.tsc;
	out->hopping = l23.hopping;
	out->cipher = l23.cipher;
	out->cipher_alg = l23.cipher_alg;
	out->tx_power_lvl = l23.tx_power;
	out->meas_frames = l23.meas_frames;
	out->meas_snr = l23.meas_snr;
	out->meas_berr = l23.meas_berr;
	out->meas_rxlev = l23.meas_rxlev;
	out->neigh_n = l23.neigh_n;
	for (unsigned i = 0; i < l23.neigh_n && i < TELEPHONY_CELL_NEIGH_MAX; i++) {
		out->neigh[i].arfcn = l23.neigh[i].arfcn;
		out->neigh[i].band = l23.neigh[i].band;
		out->neigh[i].bsic = l23.neigh[i].bsic;
		out->neigh[i].sync = l23.neigh[i].sync;
		out->neigh[i].level_dbm = l23.neigh[i].level_dbm;
		out->neigh[i].c12_valid = l23.neigh[i].c12_valid;
		out->neigh[i].c1 = l23.neigh[i].c1;
		out->neigh[i].c2 = l23.neigh[i].c2;
	}

	gsm_l1_rx_info(&rx);
	out->rxlev = rx.rxlev;
	out->afc = rx.afc;
	out->tx_power = rx.tx_power;
	out->ta = rx.tx_ta;
	if (gsm_l1_camped(&cell, NULL, NULL, &out->freq_err))
		out->freq_err_valid = 1;
	return 0;
}
