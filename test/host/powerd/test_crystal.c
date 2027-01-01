/* SPDX-License-Identifier: MIT */
/* services/powerd's crystal tuning with the radio off: a calibration block the flash was too busy
 * to look for is looked for again at the next sample, a missing one isn't. */
#include <assert.h>
#include <errno.h>

#include "crystal.c"

static int answer;
static unsigned looks, inits, tuned;
static bool radio_on;

int l1hw_cal_eefull(uint32_t id, uint8_t *buf, uint32_t max, uint32_t *len, uint8_t *version) {
	(void)buf;
	assert(id == L1_AFC_MODEL_ID || id == L1_AFC_STATE_ID);
	looks++;
	*len = max;
	*version = 1;
	return answer;
}

int l1hw_cal_eelite(uint32_t id, struct l1hw_cal_block *block) {
	static const uint8_t curve[L1_AFC_CURVE_SIZE];

	assert(id == L1_AFC_CURVE_ID);
	looks++;
	*block = (struct l1hw_cal_block){.data = curve, .size = sizeof(curve), .version = 1};
	return answer;
}

enum l1_afc_status l1_afc_parse(const struct l1_afc_src *model, const struct l1_afc_src *state,
        const struct l1_afc_src *curve, struct l1_afc_cal *out) {
	(void)out;
	return model->found && state->found && curve->found ? L1_AFC_OK : L1_AFC_NO_MODEL;
}

int32_t l1_afc_model(const struct l1_afc_cal *c, int16_t dc) {
	(void)c;
	return dc;
}

uint16_t l1_afc_value(const struct l1_afc_cal *c, int32_t f) {
	(void)c;
	(void)f;
	return 0x1234;
}

void l1hw_afc_init(void) {
	inits++;
}

void l1hw_afc_set(uint16_t value, bool drive) {
	assert(drive);
	tuned = value;
}

bool telephony_radio_on(void) {
	return radio_on;
}

int main(void) {
	radio_on = true;
	crystal_tune(2980);
	assert(!looks && !inits);
	radio_on = false;

	answer = -EAGAIN;
	for (unsigned i = 1; i <= 3; i++) {
		crystal_tune(2980);
		assert(looks == 3 * i && inits == 1 && tuned == L1_AFC_DEFAULT);
	}
	answer = 0;
	for (unsigned i = 0; i < 2; i++) {
		crystal_tune(2980);
		assert(looks == 12 && inits == 1 && tuned == 0x1234);
	}

	loaded = false;
	answer = -ENOENT;
	for (unsigned i = 0; i < 2; i++) {
		crystal_tune(2980);
		assert(looks == 15 && tuned == L1_AFC_DEFAULT);
	}
	return 0;
}
