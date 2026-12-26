/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TELEPHONY_CELL_NEIGH_MAX 8u

/* Bands in the order of the RF scan table (hal/rf.h, enum gsm_l1_band). */
enum telephony_band {
	TELEPHONY_BAND_GSM900 = 0,
	TELEPHONY_BAND_DCS1800 = 1,
	TELEPHONY_BAND_PCS1900 = 2,
	TELEPHONY_BAND_GSM850 = 3,
	TELEPHONY_BAND_NONE = 0xFF,
};

/* A neighbour cell as the stack knows it (layer23's averages, RLA_C). */
struct telephony_neigh {
	uint16_t arfcn;   /* the channel's number, without the PCS bit */
	uint8_t band;     /* enum telephony_band */
	uint8_t bsic;     /* 0xFF when the cell's SCH was not decoded */
	uint8_t sync;     /* the cell's system information was read */
	int8_t level_dbm; /* -128 when there is no average yet */
	uint8_t c12_valid;
	int16_t c1, c2;
};

/*
 * The cell monitor's data (apps/cellmon): the serving cell, its system information and the
 * neighbours from layer23 (third_party/siegsm, osmo_l23_cell), and layer 1's own values from
 * platform/gsm_l1: the level it reported last, the AFC, the frequency error of the cell search,
 * and the power level and timing advance the bursts take. Read at once for display; values from
 * different layers may be a block apart.
 */
struct telephony_cell {
	uint8_t selected;  /* a serving cell is selected */
	uint8_t cs_state;  /* GSM322_Cx_*: the cell selection's state */
	uint8_t mm_state;  /* GSM48_MM_SST_*: the mobility management's substate */

	/* The serving cell. */
	uint16_t arfcn;
	uint8_t band;      /* enum telephony_band */
	uint8_t bsic;      /* 0xFF until the SCH was decoded */
	uint16_t mcc, mnc;
	uint8_t mnc_3_digits;
	uint16_t lac, cell_id;
	uint16_t si;       /* bit n (1..6, 13): system information type n was received */
	int8_t level_dbm;  /* layer23's averaged level (RLA_C); -128 when there is none */
	uint8_t c12_valid;
	int16_t c1, c2;

	/* The cell selection parameters of the system information; -128 when not received. */
	int8_t txpwr_max_cch;   /* SI3's MS-TXPWR-MAX-CCH, a GSM 05.05 power level */
	int8_t rxlev_acc_min_db;
	int8_t resel_hyst_db;
	int32_t t3212;          /* seconds; -1 when not received */
	uint8_t ccch_conf;      /* 0xFF when not received */
	uint8_t ncc_permitted;  /* 0xFF when not received */
	uint8_t neci, acs, gprs, cell_barred;

	/* The dedicated channel. */
	uint8_t dm;        /* established */
	uint8_t chan_nr;   /* L1CTL's channel number */
	uint8_t tsc;
	uint8_t hopping;
	uint8_t cipher;    /* ciphering on */
	uint8_t cipher_alg; /* the A5 algorithm number */
	int8_t tx_power_lvl; /* the power level the network ordered; -128 when none */

	/* Layer 1. */
	uint8_t rxlev;        /* 0..63: the last level reported for the serving cell */
	uint8_t freq_err_valid; /* freq_err is the cell search's */
	int16_t freq_err;     /* of the last FCCH search, in Hz */
	uint16_t afc;         /* the AFC value as written */
	uint8_t tx_power;     /* the power control level the bursts take */
	uint8_t ta;           /* the timing advance the bursts take */

	/* Layer23's receive statistics since the last SACCH period: sums over meas_frames blocks. */
	uint32_t meas_frames, meas_snr, meas_berr, meas_rxlev;

	uint8_t neigh_n;
	struct telephony_neigh neigh[TELEPHONY_CELL_NEIGH_MAX];
};

/* The cell now. Returns 0, -ENOTCONN when the stack is not running or the radio is off (then
 * *out is zeroed: no cell, no values). */
int telephony_cell(struct telephony_cell *out);
/* A dedicated channel is open: a call, an SMS, a location update, a USSD request. */
bool telephony_dedicated(void);
/* With one open, the serving cell's band (enum telephony_band) and the power control level its bursts
   take now. */
bool telephony_transmit_level(uint8_t *band, uint8_t *pcl);
