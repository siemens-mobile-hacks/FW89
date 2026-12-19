/* SPDX-License-Identifier: MIT */
/*
 * platform/gsm/rf_detect.c (D130, doc/hw/gsm-l1-rf-bright6pla.md fact 23) on the phones' own
 * calibration, read only: FW89_FULLFLASH_<BOARD> must give the HD155153NP, and on the EL71's
 * build FW89_FULLFLASH_E71 (the same regions) the Bright 6PLA with a start sub-range inside its
 * block's range. Without the variables the dumps are skipped. No phone's values are kept here.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>

#include "check.h"
#include "rf_detect.h"

static uint8_t *read_region(const char *path, const char *name, uint32_t *size) {
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];

		if (strcmp(r->name, name) != 0)
			continue;
		uint8_t *p = malloc(r->size);
		FILE *f = fopen(path, "rb");

		CHECK(p && f);
		if (!p || !f) {
			free(p);
			if (f)
				fclose(f);
			return NULL;
		}
		fseek(f, (long)(r->start - 0xA0000000u), SEEK_SET);
		CHECK_INT(fread(p, 1, r->size, f), r->size);
		fclose(f);
		*size = r->size;
		return p;
	}
	CHECK(0);
	return NULL;
}

static void check_dump(const char *var, enum hal_rf_chip want) {
	const char *path = getenv(var);
	uint32_t lite_size = 0, full_size = 0;
	struct rf_detect d;

	if (!path || !*path) {
		printf("test_rf_detect: %s not set, skipped\n", var);
		return;
	}
	uint8_t *lite = read_region(path, "EELITE", &lite_size);
	uint8_t *full = read_region(path, "EEFULL", &full_size);

	rf_detect(lite, lite_size, full, full_size, &d);
	CHECK_INT(d.chip, want);
	/* The HD155153NP phones have no EELITE 307 (the stocks' scan, fact 23). */
	CHECK_INT(d.why, want == HAL_RF_BRIGHT6PLA ? RF_DETECT_BRIGHT : RF_DETECT_NO_STEP);
	if (want == HAL_RF_BRIGHT6PLA) {
		CHECK(d.low < d.high && d.high <= 63);
		CHECK(d.start >= d.low && d.start <= d.high);
		CHECK(d.calibrated >= d.low && d.calibrated <= d.high);
	}
	/* Without either region nothing is the Bright. */
	rf_detect(NULL, 0, full, full_size, &d);
	CHECK_INT(d.chip, HAL_RF_HD155153NP);
	CHECK_INT(d.why, RF_DETECT_NO_STEP);
	rf_detect(lite, lite_size, NULL, 0, &d);
	CHECK_INT(d.chip, HAL_RF_HD155153NP);
	CHECK_INT(d.why, want == HAL_RF_BRIGHT6PLA ? RF_DETECT_NO_RANGE : RF_DETECT_NO_STEP);
	free(lite);
	free(full);
}

int main(void) {
	struct rf_detect d;

	rf_detect(NULL, 0, NULL, 0, &d);
	CHECK_INT(d.chip, HAL_RF_HD155153NP);
	CHECK_INT(d.start, 0);
	CHECK(strcmp(rf_detect_why_name(RF_DETECT_NO_RANGE), "no eefull 5436") == 0);
	check_dump(FULLFLASH_VAR, HAL_RF_HD155153NP);
#ifdef FULLFLASH_BRIGHT_VAR
	check_dump(FULLFLASH_BRIGHT_VAR, HAL_RF_BRIGHT6PLA);
#endif
	return check_result("test_rf_detect");
}
