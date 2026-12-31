/* SPDX-License-Identifier: MIT */
/*
 * The cell monitor's data and lines (fw89/cell.h). fw89_cell_get_details() asks services/telephony for
 * the stack's cell and layer 1's values; without FW89_SDK_MESSAGING nothing answers: -ENOSYS.
 * fw89_cell_line() turns the structure into the lines a screen or a console shows: the same
 * text everywhere, so that a test of the console reads what the screen says.
 */
#include <fw89/system/cell.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <fw89/cell.h>

#ifdef FW89_SDK_MESSAGING
#include <telephony/cell.h>
#endif

int fw89_cell_get_details(struct fw89_cell_details *out) {
#ifdef FW89_SDK_MESSAGING
	struct telephony_cell c;
	int ret = telephony_cell(&c);
	unsigned n;

	if (ret != 0) {
		memset(out, 0, sizeof(*out));
		out->band = FW89_BAND_NONE;
		out->bsic = 0xFF;
		out->level_dbm = -128;
		out->txpwr_max_cch = out->rxlev_acc_min_db = out->tx_power_lvl = -128;
		out->t3212 = -1;
		out->ccch_conf = out->ncc_permitted = 0xFF;
		memset(out->neigh, 0xFF, sizeof(out->neigh));
		return ret;
	}
	/* Field by field: the two structures are each layer's own and may grow apart. */
	*out = (struct fw89_cell_details){
		.selected = c.selected, .cs_state = c.cs_state, .mm_state = c.mm_state,
		.arfcn = c.arfcn, .band = c.band, .bsic = c.bsic, .mcc = c.mcc, .mnc = c.mnc,
		.mnc_3_digits = c.mnc_3_digits, .lac = c.lac, .cell_id = c.cell_id, .si = c.si,
		.level_dbm = c.level_dbm, .c12_valid = c.c12_valid, .c1 = c.c1, .c2 = c.c2,
		.txpwr_max_cch = c.txpwr_max_cch, .rxlev_acc_min_db = c.rxlev_acc_min_db,
		.resel_hyst_db = c.resel_hyst_db, .t3212 = c.t3212, .ccch_conf = c.ccch_conf,
		.ncc_permitted = c.ncc_permitted, .neci = c.neci, .acs = c.acs, .gprs = c.gprs,
		.cell_barred = c.cell_barred, .dm = c.dm, .chan_nr = c.chan_nr, .tsc = c.tsc,
		.hopping = c.hopping, .cipher = c.cipher, .cipher_alg = c.cipher_alg,
		.tx_power_lvl = c.tx_power_lvl, .rxlev = c.rxlev,
		.freq_err_valid = c.freq_err_valid, .freq_err = c.freq_err, .afc = c.afc,
		.tx_power = c.tx_power, .ta = c.ta, .meas_frames = c.meas_frames,
		.meas_snr = c.meas_snr, .meas_berr = c.meas_berr, .meas_rxlev = c.meas_rxlev,
		.neigh_n = c.neigh_n > FW89_CELL_NEIGH_MAX ? FW89_CELL_NEIGH_MAX : c.neigh_n,
	};
	n = out->neigh_n;
	for (unsigned i = 0; i < n; i++)
		out->neigh[i] = (struct fw89_neigh){
			.arfcn = c.neigh[i].arfcn, .band = c.neigh[i].band, .bsic = c.neigh[i].bsic,
			.sync = c.neigh[i].sync, .level_dbm = c.neigh[i].level_dbm,
			.c12_valid = c.neigh[i].c12_valid, .c1 = c.neigh[i].c1, .c2 = c.neigh[i].c2,
		};
	return 0;
#else
	(void)out;
	return -ENOSYS;
#endif
}

/* --- Lines ---------------------------------------------------------------------------------- */

static const char *band_name(uint8_t band) {
	switch (band) {
	case FW89_BAND_GSM900:
		return "GSM900";
	case FW89_BAND_DCS1800:
		return "DCS1800";
	case FW89_BAND_PCS1900:
		return "PCS1900";
	case FW89_BAND_GSM850:
		return "GSM850";
	default:
		return "?";
	}
}

/* The cell selection's state (GSM322_Cx_*). */
static const char *cs_state_name(uint8_t state) {
	static const char *const names[] = {
		[0] = "idle",          [1] = "selecting",    [2] = "sel. stored", [3] = "camped",
		[4] = "reselecting",   [5] = "choosing",     [6] = "any cell sel", [7] = "camped any",
		[8] = "any resel.",    [9] = "choose any",   [10] = "connected",   [11] = "connected",
	};
	return state < 12u ? names[state] : "?";
}

/* The mobility management's substate (GSM48_MM_SST_*). */
static const char *mm_state_name(uint8_t state) {
	switch (state) {
	case 1:
		return "normal service";
	case 2:
		return "location update";
	case 3:
		return "limited service";
	case 4:
		return "no IMSI";
	case 5:
		return "no cell";
	case 6:
		return "update needed";
	case 7:
	case 8:
		return "PLMN search";
	default:
		return "?";
	}
}

static const char *ccch_conf_name(uint8_t conf) {
	static const char *const names[] = {
		[0] = "not comb.",    [1] = "comb. SDCCH/4", [2] = "comb. SDCCH/4 +CBCH",
		[3] = "not comb. +CBCH", [4] = "SDCCH/4 +CBCH", [5] = "comb. SDCCH/8",
		[6] = "SDCCH/8 +CBCH",
	};
	return conf < 7u ? names[conf] : "--";
}

/* L1CTL's channel number, decoded as layer23's rsl_dec_chan_nr() does (TS 48.058): bits 3..7
 * the type, then the sub-channel and the timeslot. The type as a short name, and the
 * sub-channel or, for a TCH/F, its timeslot. */
static const char *chan_name(uint8_t chan_nr, unsigned *sub) {
	if ((chan_nr & 0xF8u) == 0x08u) {
		*sub = chan_nr & 7u;
		return "TCH/F";
	}
	if ((chan_nr & 0xE0u) == 0x20u) {
		*sub = (chan_nr >> 3u) & 3u;
		return "SDCCH/4";
	}
	if ((chan_nr & 0xC0u) == 0x40u) {
		*sub = (chan_nr >> 3u) & 7u;
		return "SDCCH/8";
	}
	*sub = 0;
	if (chan_nr == 0x80u)
		return "BCCH";
	if (chan_nr == 0x90u)
		return "CCCH";
	*sub = chan_nr & 7u;
	return "?";
}

unsigned fw89_cell_rows(const struct fw89_cell_details *c) {
	return 16u + (c->neigh_n > FW89_CELL_NEIGH_MAX ? FW89_CELL_NEIGH_MAX : c->neigh_n);
}

bool fw89_cell_line(const struct fw89_cell_details *c, unsigned i, const char **label, char *value,
                    size_t len) {
	static char lab[8];
	const struct fw89_neigh *nb;

	if (i >= fw89_cell_rows(c))
		return false;
	switch (i) {
	case 0:
		*label = "State";
		snprintf(value, len, "%s, MM %s", c->selected ? cs_state_name(c->cs_state) : "no cell",
		         mm_state_name(c->mm_state));
		break;
	case 1:
		*label = "Cell";
		if (c->selected)
			snprintf(value, len, "ARFCN %u %s", c->arfcn, band_name(c->band));
		else
			snprintf(value, len, "--");
		break;
	case 2:
		*label = "BSIC";
		if (c->bsic != 0xFF)
			snprintf(value, len, "%02x  NCC %u  BCC %u", c->bsic, (c->bsic >> 3u) & 7u, c->bsic & 7u);
		else
			snprintf(value, len, "--");
		break;
	case 3:
		*label = "PLMN";
		if (c->selected) {
			if (c->mnc_3_digits)
				snprintf(value, len, "%03u-%03u%s", c->mcc, c->mnc, c->gprs ? "  GPRS" : "");
			else
				snprintf(value, len, "%03u-%02u%s", c->mcc, c->mnc, c->gprs ? "  GPRS" : "");
		} else
			snprintf(value, len, "--");
		break;
	case 4:
		*label = "LAC";
		if (c->selected)
			snprintf(value, len, "%04x (%u)", c->lac & 0xFFFFu, c->lac & 0xFFFFu);
		else
			snprintf(value, len, "--");
		break;
	case 5:
		*label = "CI";
		if (c->selected)
			snprintf(value, len, "%04x (%u)", c->cell_id & 0xFFFFu, c->cell_id & 0xFFFFu);
		else
			snprintf(value, len, "--");
		break;
	case 6:
		/* RXLEV 0..63 is the level above -110 dBm in dB. */
		*label = "RXLEV";
		snprintf(value, len, "%u (%+d dBm)", c->rxlev, (int)c->rxlev - 110);
		break;
	case 7:
		*label = "C1/C2";
		if (c->c12_valid)
			snprintf(value, len, "%d / %d dB", c->c1, c->c2);
		else
			snprintf(value, len, "--");
		break;
	case 8: {
		/* The system information types received, as a list. */
		size_t at = 0;
		static const uint8_t types[] = {1, 2, 3, 4, 5, 6, 13};

		*label = "SI";
		value[0] = 0;
		for (unsigned t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
			if (!(c->si & (1u << types[t])))
				continue;
			int n = snprintf(value + at, len - at, "%s%u", at ? " " : "", types[t]);
			if (n < 0 || (size_t)n >= len - at)
				break;
			at += (size_t)n;
		}
		if (!at)
			snprintf(value, len, "--");
		break;
	}
	case 9:
		*label = "Resel";
		if (c->rxlev_acc_min_db != -128)
			snprintf(value, len, "MIN %d dBm  HYST %+d dB", c->rxlev_acc_min_db,
			         c->resel_hyst_db);
		else
			snprintf(value, len, "--");
		break;
	case 10:
		*label = "CCCH";
		if (c->t3212 >= 0)
			snprintf(value, len, "%s  T3212 %ds", ccch_conf_name(c->ccch_conf), (unsigned)c->t3212);
		else
			snprintf(value, len, "%s", ccch_conf_name(c->ccch_conf));
		break;
	case 11:
		*label = "Power";
		if (c->txpwr_max_cch != -128)
			snprintf(value, len, "PCL %u  max %d  TA %u", c->tx_power, c->txpwr_max_cch, c->ta);
		else
			snprintf(value, len, "PCL %u  TA %u", c->tx_power, c->ta);
		break;
	case 12:
		*label = "AFC";
		if (c->freq_err_valid) {
			snprintf(value, len, "%04x  %+d Hz", c->afc, c->freq_err);
		} else
			snprintf(value, len, "%04x", c->afc);
		break;
	case 13:
		*label = "Chan";
		if (c->dm) {
			unsigned sub;

			const char *name = chan_name(c->chan_nr, &sub);

			snprintf(value, len, "%s %u  TSC %u%s", name, sub, c->tsc, c->hopping ? "  HOP" : "");
		}
		else
			snprintf(value, len, "idle");
		break;
	case 14:
		*label = "Cipher";
		/* The A5 number and the power level the network ordered (MS-TXPWR-AT-*, else
		 * MS-TXPWR-MAX-CCH). */
		if (!c->dm)
			snprintf(value, len, "--");
		else {
			if (c->cipher && c->tx_power_lvl != -128)
				snprintf(value, len, "A5/%u on  lvl %d", c->cipher_alg, c->tx_power_lvl);
			else if (c->cipher)
				snprintf(value, len, "A5/%u on", c->cipher_alg);
			else if (c->tx_power_lvl != -128)
				snprintf(value, len, "off  lvl %d", c->tx_power_lvl);
			else
				snprintf(value, len, "off");
		}
		break;
	case 15:
		*label = "L1 meas";
		snprintf(value, len, "%u blk  %u err  SNR %u", (unsigned)c->meas_frames,
		         (unsigned)c->meas_berr, (unsigned)(c->meas_frames ? c->meas_snr / c->meas_frames : 0));
		break;
	default:
		nb = &c->neigh[i - 16u];
		snprintf(lab, sizeof(lab), "NB %u", (i - 16u + 1u) & 0xFu);
		*label = lab;
		size_t at = (size_t)snprintf(value, len, "%u %s", nb->arfcn, band_name(nb->band));
		if (nb->level_dbm != -128 && at < len)
			at += (size_t)snprintf(value + at, len - at, " %+d dBm", nb->level_dbm);
		if (nb->bsic != 0xFF && at < len)
			at += (size_t)snprintf(value + at, len - at, "  BSIC %02x", nb->bsic);
		if (nb->c12_valid && at < len)
			snprintf(value + at, len - at, "  C1 %d", nb->c1);
		break;
	}
	return true;
}

int fw89_cell_get(struct fw89_cell *out) {
	if (!out)
		return -EINVAL;
	*out = (struct fw89_cell){0};
	struct fw89_cell_details c;
	int err = fw89_cell_get_details(&c);
	if (err)
		return err;
	if (!c.selected)
		return -ENOTCONN;
	*out = (struct fw89_cell){.found = true, .mnc_has_3_digits = c.mnc_3_digits,
	        .mcc = c.mcc, .mnc = c.mnc, .lac = c.lac, .cell_id = c.cell_id,
	        .arfcn = c.arfcn, .band = c.band, .bsic = c.bsic, .level_dbm = c.level_dbm,
	        .timing_advance = c.ta, .neighbor_count = c.neigh_n};
	for (unsigned i = 0; i < c.neigh_n; i++) {
		const struct fw89_neigh *n = &c.neigh[i];
		out->neighbors[i] = (struct fw89_cell_neighbor){.arfcn = n->arfcn,
		        .band = n->band, .bsic = n->bsic, .level_dbm = n->level_dbm};
	}
	return 0;
}
