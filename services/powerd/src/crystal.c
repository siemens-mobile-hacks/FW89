/* SPDX-License-Identifier: MIT */
/*
 * The tuning of the phone's 26 MHz crystal while the GSM radio is off (doc/hw/bluetooth.md, "Radio
 * clock"). The crystal also clocks the Bluetooth controller, whose radio must be within 20 ppm.
 * With the tuning output off it is about 50 ppm slow by the phones' own calibration. The stock
 * drives the output from its start on; layer 1 does while it runs.
 */
#include "crystal.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <l1_afc.h>
#include <siegsm/port/l1hw.h>
#include <telephony/telephony.h>

enum { TOLD_STEPS = 256 }; /* about 1.3 ppm */

static struct l1_afc_cal cal;
static enum l1_afc_status status = L1_AFC_NOT_READ;
static bool loaded;

static void load(void) {
	static uint8_t model_bytes[L1_AFC_MODEL_SIZE], state_bytes[L1_AFC_STATE_SIZE];
	static struct l1hw_cal_block curve_block;
	struct l1_afc_src model = {.data = model_bytes}, state = {.data = state_bytes}, curve = {0};
	int model_ret = l1hw_cal_eefull(L1_AFC_MODEL_ID, model_bytes, sizeof(model_bytes), &model.size,
	        &model.version);
	int state_ret = l1hw_cal_eefull(L1_AFC_STATE_ID, state_bytes, sizeof(state_bytes), &state.size,
	        &state.version);
	int curve_ret = l1hw_cal_eelite(L1_AFC_CURVE_ID, &curve_block);
	model.found = !model_ret;
	state.found = !state_ret;
	if (!curve_ret)
		curve = (struct l1_afc_src){curve_block.data, curve_block.size, curve_block.version, true};
	if (status == L1_AFC_NOT_READ)
		l1hw_afc_init();
	status = l1_afc_parse(&model, &state, &curve, &cal);
	loaded = model_ret != -EAGAIN && state_ret != -EAGAIN && curve_ret != -EAGAIN;
}

void crystal_tune(int dk) {
	static int told = -TOLD_STEPS;
	if (telephony_radio_on())
		return;
	if (!loaded)
		load();
	int value = L1_AFC_DEFAULT;
	if (status == L1_AFC_OK && dk)
		value = l1_afc_value(&cal, l1_afc_model(&cal, (int16_t)(dk - 2730)));
	l1hw_afc_set((uint16_t)value, true);
	if (abs(value - told) < TOLD_STEPS)
		return;
	told = value;
	printf("powerd: crystal afc=%04x temperature=%d.%dC calibration=%d\n", value, (dk - 2730) / 10,
	       abs(dk - 2730) % 10, status);
}
