/* SPDX-License-Identifier: MIT */
/*
 * The cell monitor's lines (sdk/src/cell.c, fw89_cell_line): a cell with every value set gives
 * the expected text per line, a cell without the stack gives "--" where the stack has nothing,
 * the neighbour lines follow the count (at most FW89_CELL_NEIGH_MAX), and a short buffer
 * truncates without overflowing.
 */
#include <fw89/system/cell.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <fw89/cell.h>

#include "check.h"

/* A registered phone on a ciphered traffic channel: every line has a value. */
static const struct fw89_cell_details full = {
	.selected = 1, .cs_state = 10, .mm_state = 1,
	.arfcn = 512, .band = FW89_BAND_DCS1800, .bsic = 0x61,
	.mcc = 262, .mnc = 1, .lac = 0x1a2b, .cell_id = 7,
	.si = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 13),
	.level_dbm = -63, .c12_valid = 1, .c1 = 31, .c2 = 28,
	.txpwr_max_cch = 5, .rxlev_acc_min_db = -102, .resel_hyst_db = 6, .t3212 = 3240,
	.ccch_conf = 0, .ncc_permitted = 0x0f, .neci = 1, .acs = 1, .gprs = 1,
	.dm = 1, .chan_nr = 0x08 | 2, .tsc = 3, .hopping = 1, .cipher = 1, .cipher_alg = 1,
	.tx_power_lvl = 9,
	.rxlev = 47, .freq_err_valid = 1, .freq_err = 3000, .afc = 0x4800,
	.tx_power = 9, .ta = 12,
	.meas_frames = 100, .meas_snr = 3500, .meas_berr = 3, .meas_rxlev = 4700,
	.neigh_n = 3,
	.neigh = {
		{.arfcn = 25, .band = FW89_BAND_GSM900, .bsic = 0x3f, .sync = 1, .level_dbm = -70,
		 .c12_valid = 1, .c1 = 20, .c2 = 18},
		{.arfcn = 600, .band = FW89_BAND_DCS1800, .bsic = 0xFF, .sync = 0, .level_dbm = -95},
		{.arfcn = 512, .band = FW89_BAND_DCS1800, .bsic = 0x61, .sync = 1, .level_dbm = -128},
	},
};

static const char *const full_lines[] = {
	"connected, MM normal service",
	"ARFCN 512 DCS1800",
	"61  NCC 4  BCC 1",
	"262-01  GPRS",
	"1a2b (6699)",
	"0007 (7)",
	"47 (-63 dBm)",
	"31 / 28 dB",
	"1 2 3 4 5 6 13",
	"MIN -102 dBm  HYST +6 dB",
	"not comb.  T3212 3240s",
	"PCL 9  max 5  TA 12",
	"4800  +3000 Hz",
	"TCH/F 2  TSC 3  HOP",
	"A5/1 on  lvl 9",
	"100 blk  3 err  SNR 35",
	"25 GSM900 -70 dBm  BSIC 3f  C1 20",
	"600 DCS1800 -95 dBm",
	"512 DCS1800  BSIC 61",
};

static const char *const labels[] = {
	"State", "Cell", "BSIC", "PLMN", "LAC", "CI", "RXLEV", "C1/C2", "SI", "Resel", "CCCH", "Power",
	"AFC", "Chan", "Cipher", "L1 meas", "NB 1", "NB 2", "NB 3",
};

static void expect(unsigned i, const char *label, const char *value) {
	const char *l = NULL;
	char v[FW89_CELL_VALUE_MAX];
	bool ok = fw89_cell_line(&full, i, &l, v, sizeof(v));

	if (!ok) {
		fprintf(stderr, "line %u: out of range\n", i);
		failures++;
		return;
	}
	CHECK_STR(l, label);
	CHECK_STR(v, value);
}

static void test_full(void) {
	CHECK_INT(fw89_cell_rows(&full), 19);
	for (unsigned i = 0; i < 19; i++)
		expect(i, labels[i], full_lines[i]);
	const char *l;
	char v[FW89_CELL_VALUE_MAX];
	CHECK(!fw89_cell_line(&full, 19, &l, v, sizeof(v)));
	CHECK(!fw89_cell_line(&full, 1000000, &l, v, sizeof(v)));
}

/* No stack: the structure fw89_cell_get_details() zeroes says so on every line. */
static void test_empty(void) {
	struct fw89_cell_details c;
	char v[FW89_CELL_VALUE_MAX];
	const char *l = NULL;

	memset(&c, 0, sizeof(c));
	c.band = FW89_BAND_NONE;
	c.bsic = 0xFF;
	c.level_dbm = -128;
	c.txpwr_max_cch = c.rxlev_acc_min_db = c.tx_power_lvl = -128;
	c.t3212 = -1;
	c.ccch_conf = c.ncc_permitted = 0xFF;
	memset(c.neigh, 0xFF, sizeof(c.neigh));
	CHECK_INT(fw89_cell_rows(&c), 16);
	CHECK(fw89_cell_line(&c, 0, &l, v, sizeof(v)));
	CHECK_STR(v, "no cell, MM ?");
	fw89_cell_line(&c, 1, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 2, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 3, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 6, &l, v, sizeof(v));
	CHECK_STR(v, "0 (-110 dBm)");
	fw89_cell_line(&c, 7, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 8, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 9, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 10, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 11, &l, v, sizeof(v));
	CHECK_STR(v, "PCL 0  TA 0");
	fw89_cell_line(&c, 12, &l, v, sizeof(v));
	CHECK_STR(v, "0000");
	fw89_cell_line(&c, 13, &l, v, sizeof(v));
	CHECK_STR(v, "idle");
	fw89_cell_line(&c, 14, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 15, &l, v, sizeof(v));
	CHECK_STR(v, "0 blk  0 err  SNR 0");
}

/* The pieces that vary: a three-digit MNC, no GPRS, the other channels and CCCH
 * configurations, a negative frequency error, a ciphered channel without a power level, more
 * neighbours than the monitor shows, and a buffer too short for the line. */
static void test_variants(void) {
	struct fw89_cell_details c = full;
	const char *l;
	char v[FW89_CELL_VALUE_MAX];

	c.mnc = 720;
	c.mnc_3_digits = 1;
	c.gprs = 0;
	fw89_cell_line(&c, 3, &l, v, sizeof(v));
	CHECK_STR(v, "262-720");

	c = full;
	c.chan_nr = 0x20u | (3u << 3u) | 0u;
	c.hopping = 0;
	fw89_cell_line(&c, 13, &l, v, sizeof(v));
	CHECK_STR(v, "SDCCH/4 3  TSC 3");
	c.chan_nr = 0x90u;
	fw89_cell_line(&c, 13, &l, v, sizeof(v));
	CHECK_STR(v, "CCCH 0  TSC 3");
	c.chan_nr = 0x40u | (5u << 3u) | 2u;
	fw89_cell_line(&c, 13, &l, v, sizeof(v));
	CHECK_STR(v, "SDCCH/8 5  TSC 3");
	c.chan_nr = 0x80u;
	fw89_cell_line(&c, 13, &l, v, sizeof(v));
	CHECK_STR(v, "BCCH 0  TSC 3");
	c.cipher = 0;
	fw89_cell_line(&c, 14, &l, v, sizeof(v));
	CHECK_STR(v, "off  lvl 9");
	c.tx_power_lvl = -128;
	fw89_cell_line(&c, 14, &l, v, sizeof(v));
	CHECK_STR(v, "off");
	c.cipher = 1;
	c.cipher_alg = 3;
	fw89_cell_line(&c, 14, &l, v, sizeof(v));
	CHECK_STR(v, "A5/3 on");

	c = full;
	c.freq_err = -12345;
	fw89_cell_line(&c, 12, &l, v, sizeof(v));
	CHECK_STR(v, "4800  -12345 Hz");
	c.freq_err_valid = 0;
	fw89_cell_line(&c, 12, &l, v, sizeof(v));
	CHECK_STR(v, "4800");

	c = full;
	c.ccch_conf = 1;
	c.t3212 = -1;
	fw89_cell_line(&c, 10, &l, v, sizeof(v));
	CHECK_STR(v, "comb. SDCCH/4");
	c.ccch_conf = 9;
	fw89_cell_line(&c, 10, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	c.txpwr_max_cch = -128;
	c.rxlev_acc_min_db = -128;
	fw89_cell_line(&c, 9, &l, v, sizeof(v));
	CHECK_STR(v, "--");
	fw89_cell_line(&c, 11, &l, v, sizeof(v));
	CHECK_STR(v, "PCL 9  TA 12");

	c = full;
	c.neigh_n = 200;
	CHECK_INT(fw89_cell_rows(&c), 16 + (long long)FW89_CELL_NEIGH_MAX);
	CHECK(fw89_cell_line(&c, 16 + FW89_CELL_NEIGH_MAX - 1, &l, v, sizeof(v)));
	CHECK_STR(l, "NB 8");
	CHECK(!fw89_cell_line(&c, 16 + FW89_CELL_NEIGH_MAX, &l, v, sizeof(v)));
	CHECK_STR(l, "NB 8");

	/* A buffer of 5: truncated and terminated, whatever the line. */
	for (unsigned i = 0; i < fw89_cell_rows(&full); i++) {
		char tiny[5];
		memset(tiny, 'x', sizeof(tiny));
		CHECK(fw89_cell_line(&full, i, &l, tiny, sizeof(tiny)));
		CHECK_INT(tiny[4], 0);
		CHECK_INT(strlen(tiny), 4);
	}
}

int main(void) {
	test_full();
	test_empty();
	test_variants();
	if (!failures)
		printf("cell lines: OK\n");
	return failures ? 1 : 0;
}
