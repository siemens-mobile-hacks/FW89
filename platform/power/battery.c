/* SPDX-License-Identifier: MIT */
/* Battery voltage from the ADC's two conversions (doc/hw/battery.md, "Converting"). Pure. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <platform/power.h>

#define BLOCK_HEADER   0x1Cu
#define ENTRY_HEADER   4u
#define TYPE_BATTERY   0u
#define ADC_FULL_SCALE 4095
#define ADC_REF_MV     1000
/* The pre-amplifier's nominal gain on M_1, in percent. */
#define PREAMP_GAIN 44

/* EEFULL block 0x13E5 (fact 51): an idle and a loaded cut-off for each band, and the last band. */
#define CUTOFFS_LEN   0x4Cu
#define CUTOFFS_AT    0x38u
#define CUTOFFS_BAND  0x4Au
#define CUTOFFS_BANDS 4u

#define LIGHT_FIRST_MV 3500
#define LIGHT_STEP_MV  400

#define ADC_MID          0x800
#define ADC_OFFSET_LIMIT 30

/*
 * The two conversions are mirror images around the middle code; their mean less the middle is
 * the ADC's offset, which the stock clamps to +-30 before subtracting it from every channel's
 * code, the battery's included (doc/hw/battery.md facts 11, 30).
 */
static int effective(uint16_t normal, uint16_t inverted) {
	int offset = (normal + inverted) / 2 - ADC_MID;
	if (offset > ADC_OFFSET_LIMIT)
		offset = ADC_OFFSET_LIMIT;
	if (offset < -ADC_OFFSET_LIMIT)
		offset = -ADC_OFFSET_LIMIT;
	return normal - offset;
}

int power_battery_mv(uint16_t normal, uint16_t inverted, const struct power_calibration *cal) {
	if (cal == NULL || !cal->found)
		return power_battery_mv_nominal(normal, inverted);
	return (int)((int32_t)effective(normal, inverted) * cal->gain / 1000) - cal->offset;
}

int power_battery_mv_nominal(uint16_t normal, uint16_t inverted) {
	const struct fw89_board_adc *in = NULL;
	for (size_t i = 0; i < fw89_board()->adc_count; i++)
		if (fw89_board()->adc[i].channel == fw89_board()->adc_battery)
			in = &fw89_board()->adc[i];
	int64_t diff = (int64_t)normal - inverted;
	int64_t uv = diff * ADC_REF_MV * 1000 / ADC_FULL_SCALE * 100 / PREAMP_GAIN;

	if (in != NULL && in->type == FW89_ADC_DIVIDER && in->r2 != 0)
		uv = uv * (in->r1 + in->r2) / in->r2;
	return (int)(uv / 1000);
}

static uint16_t u16(const uint8_t *p) {
	return (uint16_t)(p[0] | (p[1] << 8));
}

void power_calibration_parse(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_calibration *cal) {
	*cal = (struct power_calibration){.version = version};
	if (version != 1 || size < BLOCK_HEADER)
		return;

	/* The last valid record of the type counts; the stock takes the last (EL71 A01AE568). */
	unsigned int count = data[6];
	uint32_t at = BLOCK_HEADER + data[9] * 4u;
	for (unsigned int i = 0; i < count; i++) {
		if (at + ENTRY_HEADER > size)
			return;
		uint8_t type = data[at];
		uint16_t len = u16(data + at + 2);
		if (len > size - at - ENTRY_HEADER)
			return;
		if (type == TYPE_BATTERY && len >= 4) {
			uint16_t gain = u16(data + at + ENTRY_HEADER);
			if (gain != 0 && gain != 0xFFFF) {
				cal->gain = gain;
				cal->offset = u16(data + at + ENTRY_HEADER + 2);
				cal->found = true;
			}
		}
		at += ENTRY_HEADER + len;
	}
}

static_assert(sizeof(struct power_battery_point) == sizeof(struct fw89_board_battery_point),
        "battery point layout");

void power_battery_profile(struct power_battery_profile *out) {
	out->curve = (const struct power_battery_point *)fw89_board()->battery_curve;
	out->points = fw89_board()->battery_points;
	out->cutoff_mv = fw89_board()->battery_cutoff_mv;
	out->cutoff_floor_mv = fw89_board()->battery_cutoff_floor_mv;
	out->start_min_mv = fw89_board()->battery_start_min_mv;
	static_assert(sizeof(out->adapt) == sizeof(fw89_board()->battery_adapt), "battery adapt layout");
	memcpy(&out->adapt, &fw89_board()->battery_adapt, sizeof(out->adapt));
}

void power_battery_cutoffs_parse(
        const uint8_t *data, uint32_t len, struct power_battery_cutoffs *out) {
	*out = (struct power_battery_cutoffs){0};
	if (len < CUTOFFS_LEN)
		return;
	unsigned int band = u16(data + CUTOFFS_BAND);
	if (band >= CUTOFFS_BANDS)
		return;
	out->idle = u16(data + CUTOFFS_AT + 4u * band);
	out->loaded = u16(data + CUTOFFS_AT + 4u * band + 2u);
}

bool power_light_scale_parse(const uint8_t *data, uint32_t size, struct power_light_scale *scale) {
	memset(scale, 100, sizeof(*scale));
	if (size < sizeof(*scale))
		return false;
	for (size_t i = 0; i < sizeof(*scale); i++)
		if (data[i] > 100)
			return false;
	memcpy(scale->display, data, POWER_LIGHT_STEPS);
	memcpy(scale->keypad, data + POWER_LIGHT_STEPS, POWER_LIGHT_STEPS);
	return true;
}

unsigned int power_light_percent(const uint8_t steps[POWER_LIGHT_STEPS], int mv) {
	int over = mv - LIGHT_FIRST_MV;
	if (over <= 0)
		return steps[0];
	int i = over / LIGHT_STEP_MV;
	if (i >= (int)POWER_LIGHT_STEPS - 1)
		return steps[POWER_LIGHT_STEPS - 1];
	return (unsigned int)(steps[i] + (steps[i + 1] - steps[i]) * (over % LIGHT_STEP_MV) / LIGHT_STEP_MV);
}
