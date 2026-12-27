/* SPDX-License-Identifier: MIT */
/*
 * The calibration of every SGOLD fullflash under the directories of FW89_SGOLD_DUMPS (os.pathsep
 * separated, read only), for the transceivers it is calibrated for: every block accepted, a ramp
 * for every power level a band has, an empty channel at the highest gain within the scan's
 * readings, and the crystal's values inside the DAC. What it prints names no value of a phone.
 */
#define _GNU_SOURCE
#include <ftw.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <siegsm/port/l1hw.h>

#include "check.h"
#include "eelite.h"
#include "eeprom_region.h"
#include "l1_afc.h"
#include "l1_agc.h"
#include "l1_modu_cal.h"
#include "l1_txpwr.h"

#define BLOCK 0x20000u

static enum l1hw_rf_chip chip;
static unsigned int seen;

enum l1hw_rf_chip l1hw_rf_chip(void) {
	return chip;
}
const struct fw89_board *fw89_board(void) {
	return NULL;
}

static uint8_t inl[16][L1HW_CAL_INLINE_MAX];

static void load(const uint8_t *lite, const uint16_t *ids, unsigned int n, struct l1_agc_src *src) {
	for (unsigned int i = 0; i < n; i++) {
		struct eelite_block e;

		src[i] = (struct l1_agc_src){0};
		if (eelite_find(lite, SGOLD_EELITE_BYTES, ids[i], &e) != 0)
			continue;
		const uint8_t *d = e.data;
		if (d == e.inline_data) {
			memcpy(inl[i], e.inline_data, sizeof(inl[i]));
			d = inl[i];
		}
		src[i] = (struct l1_agc_src){d, e.size, e.version, true};
	}
}

static void check_receive(const uint8_t *lite) {
	static struct l1_agc_cal cal;
	struct l1_agc_src src[L1_AGC_BLOCKS];

	load(lite, l1_agc_block_id, L1_AGC_BLOCKS, src);
	CHECK_INT(l1_agc_parse(src, &cal), 0);
	if (!cal.ok) {
		printf("  receive block %u\n", l1_agc_block_id[cal.bad_block]);
		return;
	}
	bool pmb = chip == L1HW_RF_PMB6270;
	uint16_t s = 0x80 | (pmb ? 6 : 20);
	unsigned int index = l1_agc_position_index(L1HW_RF_DCS1800, 100);

	/* A very weak level at the gain it had: the amplifier stays on. */
	for (int n = 0; n < 6; n++)
		s = l1_agc_next_for(
		        &cal, L1HW_RF_DCS1800, index, s, pmb ? -400 : 0, L1_AGC_SCAN_EARLY, NULL);
	CHECK(s & 0x80);
	CHECK(pmb ? s & 0x40 : L1HW_RF_GAIN_STEP(s) >= 38);
}

static void check_transmit(const uint8_t *lite, char *bands) {
	struct l1_agc_src src[L1_TX_BLOCKS];
	struct l1_txpwr_cal cal;
	unsigned int bad;

	load(lite, l1_tx_block_id, L1_TX_BLOCKS, src);
	CHECK_INT(l1_txpwr_parse(src, &cal, &bad), 0);
	if (!cal.ok) {
		printf("  transmit block %u\n", l1_tx_block_id[bad]);
		return;
	}
	for (uint8_t band = 0; band < L1_TXPWR_BANDS; band++) {
		if (!cal.apc[band])
			continue;
		*bands++ = (char)('0' + band);
		for (uint8_t pcl = 0; pcl < L1_TXPWR_PCLS; pcl++)
			for (unsigned int k = 0; k < cal.temp_states * 3u; k++) {
				struct l1_txpwr_cond c = {0, (uint8_t)(k / 3u), (uint8_t)(k % 3u), false,
				        l1_txpwr_channel(band, band == L1HW_RF_GSM850 ? 190
				                               : band                 ? 600
				                                                      : 50)};
				struct l1_txpwr_ramp ramp;

				CHECK_INT(l1_txpwr_ramp(&cal, band, l1_txpwr_pcl(band, pcl), &c, &ramp), 0);
			}
	}
	*bands = '\0';
}

static void check_crystal(const uint8_t *full) {
	uint8_t block[64], version;
	uint32_t n;
	struct l1_afc_cal cal;

	CHECK_INT(eefull_read(full, SGOLD_EEFULL_BYTES, L1_AFC_MODEL_ID, block, sizeof(block), &n,
	                  &version),
	        0);
	CHECK_INT(l1_afc_parse(block, n, version, &cal), L1_AFC_OK);
	for (int dk = 2430; dk <= 3330; dk += 10) {
		uint16_t v = l1_afc_value(&cal, l1_afc_model(&cal, dk));

		CHECK(v > 0x1000 && v < 0x7000);
	}
}

/* The PMB6270's blocks of its own, and its part in the one both chips have (EELITE 285). */
static bool calibrated(const uint8_t *lite, bool pmb) {
	struct eelite_block e;

	return eelite_find(lite, SGOLD_EELITE_BYTES, pmb ? 302 : 300, &e) == 0 &&
	       eelite_find(lite, SGOLD_EELITE_BYTES, pmb ? 303 : 301, &e) == 0 &&
	       eelite_find(lite, SGOLD_EELITE_BYTES, 285, &e) == 0 && e.data[0] > (pmb ? 1 : 0);
}

static int dump(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	(void)ftw;
	if (type != FTW_F || (st->st_size != 32 << 20 && st->st_size != 64 << 20))
		return 0;
	uint8_t *d = malloc((size_t)st->st_size);
	FILE *f = fopen(path, "rb");
	size_t got = f && d ? fread(d, 1, (size_t)st->st_size, f) : 0, lite = 0, full = 0;

	if (f)
		fclose(f);
	if (got == (size_t)st->st_size && !memcmp(d + 0x870, "BC65", 4)) {
		for (size_t at = BLOCK; at < got; at += BLOCK) {
			lite = !lite && !memcmp(d + at, "EELITE", 6) ? at : lite;
			full = !full && !memcmp(d + at, "EEFULL", 6) ? at : full;
		}
		const char *model = (const char *)d + 0x210;
		bool bp = !strcmp(model, "C75") || !strcmp(model, "ME75") || !strcmp(model, "CF75");
		char bands[5] = "";

		if (lite && full && full + SGOLD_EEFULL_BYTES <= got) {
			unsigned int chips = 0;

			seen++;
			for (int pmb = 0; pmb < 2; pmb++) {
				if (!calibrated(d + lite, pmb))
					continue;
				chips |= 1u << pmb;
				chip = pmb ? L1HW_RF_PMB6270 : bp ? L1HW_RF_HD155165 : L1HW_RF_HD155155;
				check_receive(d + lite);
				check_transmit(d + lite, bands);
			}
			CHECK(chips);
			check_crystal(d + full);
			printf("%.8s: calibrated for%s%s, transmits in bands %s\n", model,
			        chips & 1u ? bp ? " HD155165BP" : " HD155155" : "",
			        chips & 2u ? " PMB6270" : "", bands);
		}
	}
	free(d);
	return 0;
}

int main(void) {
	const char *dirs = getenv("FW89_SGOLD_DUMPS");
	char *copy = strdup(dirs ? dirs : ""), *save = NULL;

	for (char *dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save))
		CHECK_INT(nftw(dir, dump, 8, FTW_PHYS), 0);
	free(copy);
	if (!seen)
		printf("test_l1_sgold_dumps: no SGOLD fullflash in FW89_SGOLD_DUMPS, skipped\n");
	return check_result("test_l1_sgold_dumps");
}
