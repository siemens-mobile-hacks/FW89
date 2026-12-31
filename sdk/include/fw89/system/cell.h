/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/cell.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The cell monitor's data (SDK 0.43): what services/telephony's telephony_cell() reads from
   the GSM stack (third_party/siegsm: layer23's cell selection and radio resource, layer 1) for
   display. Bands are in the order of the RF scan table. "No value" is 0xFF, -128 or -1 as the
   field's comment says. */
enum fw89_band {
	FW89_BAND_GSM900 = 0,
	FW89_BAND_DCS1800 = 1,
	FW89_BAND_PCS1900 = 2,
	FW89_BAND_GSM850 = 3,
	FW89_BAND_NONE = 0xFF,
};

#define FW89_CELL_NEIGH_MAX 8u

struct fw89_neigh {
	uint16_t arfcn;   /* the channel's number, without the PCS bit */
	uint8_t band;     /* enum fw89_band */
	uint8_t bsic;     /* 0xFF when the cell's SCH was not decoded */
	uint8_t sync;     /* the cell's system information was read */
	int8_t level_dbm; /* -128 when there is no average yet */
	uint8_t c12_valid;
	int16_t c1, c2;
};

struct fw89_cell_details {
	uint8_t selected;  /* a serving cell is selected */
	uint8_t cs_state;  /* GSM322_Cx_*: the cell selection's state */
	uint8_t mm_state;  /* GSM48_MM_SST_*: the mobility management's substate */
	uint16_t arfcn;
	uint8_t band;      /* enum fw89_band */
	uint8_t bsic;      /* 0xFF until the SCH was decoded */
	uint16_t mcc, mnc;
	uint8_t mnc_3_digits;
	uint16_t lac, cell_id;
	uint16_t si;       /* bit n (1..6, 13): system information type n was received */
	int8_t level_dbm;  /* the stack's averaged level of the serving cell; -128 when none */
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
	uint8_t rxlev;          /* 0..63: the last level reported for the serving cell */
	uint8_t freq_err_valid; /* freq_err is the cell search's */
	int16_t freq_err;       /* of the last FCCH search, in Hz */
	uint16_t afc;           /* the AFC value as written */
	uint8_t tx_power;       /* the power control level the bursts take */
	uint8_t ta;             /* the timing advance the bursts take */
	/* The stack's receive statistics since the last SACCH period: sums over meas_frames blocks. */
	uint32_t meas_frames, meas_snr, meas_berr, meas_rxlev;
	uint8_t neigh_n;
	struct fw89_neigh neigh[FW89_CELL_NEIGH_MAX];
};

/* The cell now. 0, -ENOTCONN while the radio is off or the stack does not run (then *out says
   that there is no cell), -ENOSYS without a telephony build. */
int fw89_cell_get_details(struct fw89_cell_details *out);

/*
 * The monitor's lines (sdk/src/cell.c), for a screen and a console alike. fw89_cell_rows() is
 * the number of lines; fw89_cell_line() writes line i's label and value ("--" for a value the
 * stack does not have) and returns false when i is out of range. The values are technical
 * (an ARFCN, a BSIC, an MCC-MNC), so the texts are English whatever the language. A line is at
 * at most FW89_CELL_VALUE_MAX - 1 characters.
 */
#define FW89_CELL_VALUE_MAX 64

bool fw89_cell_line(const struct fw89_cell_details *c, unsigned i, const char **label, char *value, size_t len);

unsigned fw89_cell_rows(const struct fw89_cell_details *c);

#ifdef __cplusplus
}
#endif
