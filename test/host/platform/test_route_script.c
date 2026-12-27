/* SPDX-License-Identifier: MIT */
/*
 * platform/audio/route_script.c on synthetic scripts: a bad script fails the request and never
 * reads outside the script, the vote on bit 2, errors from the callbacks, Exit, and
 * rs_simulate() leaving the state alone. The opcodes' effects are compared with
 * tools/audio_scripts.py in test/host/tools/test_route_script.py.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <platform/audio_route.h>

#include "../lib/check.h"
#include "route_script.h"

#define CMD(op, argc)  ((uint16_t)((op) << 9 | (argc)))
#define BRANCH(n, len) ((uint16_t)((n) << 10 | (len)))

static uint16_t w[256];
static size_t n;
static int pmic_writes, pmic_fail, votes[2];
static unsigned int waited;
static size_t dsp_words;
static uint8_t last_reg, last_value;

static int pmic(void *ctx, uint8_t reg, uint8_t value) {
	(void)ctx;
	pmic_writes++;
	last_reg = reg;
	last_value = value;
	return pmic_fail;
}

static int dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t count) {
	(void)ctx;
	(void)pipe;
	(void)id;
	(void)words;
	dsp_words = count;
	return 0;
}

static bool suspend;

static int wait_ms(void *ctx, unsigned int ms) {
	(void)ctx;
	waited += ms;
	return suspend ? RS_SUSPEND : 0;
}

static int ext(void *ctx, unsigned int op, unsigned int value) {
	(void)ctx;
	(void)op;
	(void)value;
	return 0;
}

static void vote(void *ctx, bool hold) {
	(void)ctx;
	votes[hold]++;
}

static const struct rs_ops ops = {pmic, dsp, wait_ms, ext, vote, NULL, NULL};

/* A header whose five entries all point at the node at RS_HEADER_WORDS. */
static void header(void) {
	memset(w, 0, sizeof(w));
	w[0x15] = 2;
	w[0x16] = 22;
	w[0x17] = 1;
	w[0x18] = 4;
	for (unsigned int e = RS_ON; e <= RS_CHANGE; e++)
		w[e] = RS_HEADER_WORDS;
	n = RS_HEADER_WORDS;
}

static void put(const uint16_t *words, size_t count) {
	memcpy(&w[n], words, count * sizeof(words[0]));
	n += count;
}

static int run(unsigned int entry, struct rs_state *st) {
	static const uint8_t shadow[RS_PMIC_COUNT];
	uint8_t sel[RS_SELECTORS] = {0};

	rs_init(st, w, n, &ops, NULL, shadow);
	pmic_writes = 0;
	return rs_request(st, entry, sel, RS_ASP_GIVEN);
}

static void test_check(void) {
	header();
	const uint16_t empty[] = {CMD(0, 1), BRANCH(0, 1)};

	put(empty, 2);
	CHECK_INT(rs_script_check(w, n), 0);
	w[0x16] = 21;
	CHECK_INT(rs_script_check(w, n), -EBADMSG);
	header();
	put(empty, 2);
	w[RS_OFF] = (uint16_t)n;
	CHECK_INT(rs_script_check(w, n), -EBADMSG);
	CHECK_INT(rs_script_check(w, 0x10), -EBADMSG);
}

static void test_bounds(void) {
	struct rs_state st;

	/* E71v45 uses a DConfJTab with 25 data words plus the count. */
	header();
	uint16_t jtab[29] = {CMD(0, 1), BRANCH(1, 27), CMD(0x2B, 25)};

	put(jtab, 29);
	CHECK_INT(run(RS_ON, &st), 0);
	CHECK_INT(dsp_words, 26);
	w[RS_HEADER_WORDS + 1] = BRANCH(1, 28);
	w[RS_HEADER_WORDS + 2] = CMD(0x2B, 26);
	CHECK_INT(run(RS_ON, &st), -EBADMSG);

	/* A command whose args run past the end. */
	header();
	const uint16_t past[] = {CMD(0, 1), BRANCH(1, 3), CMD(0x28, 4), 0x4000};

	put(past, 4);
	CHECK_INT(run(RS_ON, &st), -EBADMSG);
	CHECK_INT(pmic_writes, 0);

	/* A node calling itself: the stack's 32 levels, then an error. */
	header();
	const uint16_t self[] = {CMD(0, 1), BRANCH(1, 3), CMD(0x3F, 1), RS_HEADER_WORDS};

	put(self, 4);
	CHECK_INT(run(RS_ON, &st), -EBADMSG);

	/* A call outside the script. */
	header();
	const uint16_t away[] = {CMD(0, 1), BRANCH(1, 3), CMD(0x3F, 1), 0xFFF0};

	put(away, 4);
	CHECK_INT(run(RS_ON, &st), -EBADMSG);

	/* A selector value past the node's branches. */
	header();
	const uint16_t node[] = {CMD(RS_SEL_VOLUME, 1), BRANCH(0, 1)};
	uint8_t sel[RS_SELECTORS] = {0};
	static const uint8_t shadow[RS_PMIC_COUNT];

	put(node, 2);
	rs_init(&st, w, n, &ops, NULL, shadow);
	sel[RS_SEL_VOLUME - 1] = 1;
	CHECK_INT(rs_request(&st, RS_CHANGE, sel, RS_ASP_GIVEN), -EBADMSG);
	sel[RS_SEL_VOLUME - 1] = 0;
	CHECK_INT(rs_request(&st, RS_CHANGE, sel, RS_ASP_GIVEN), 0);

	/* A template whose args run past the end. */
	header();
	const uint16_t tpl[] = {
	        CMD(0, 1), BRANCH(1, 4), CMD(0x3E, 1), (uint16_t)(n + 4), 0x0F, 0xFFFF, 0xFFFF};

	put(tpl, sizeof(tpl) / sizeof(tpl[0]));
	CHECK_INT(run(RS_ON, &st), -EBADMSG);
}

static void test_vote_and_effects(void) {
	struct rs_state st;

	header();
	/* AMonoCtrl 4, AStCtrl 4, AMonoCtrl 0, WaitMS 25, AStCtrl 0 (packed byte args). */
	const uint16_t cmds[] = {CMD(0, 1), BRANCH(5, 11), CMD(0x19, 1) | 0x80, 0x0400,
	        CMD(0x1A, 1) | 0x80, 0x0400, CMD(0x19, 1) | 0x80, 0x0000, CMD(0x30, 1), 25,
	        CMD(0x1A, 1) | 0x80, 0x0000};

	put(cmds, sizeof(cmds) / sizeof(cmds[0]));
	memset(votes, 0, sizeof(votes));
	waited = 0;
	CHECK_INT(run(RS_ON, &st), 0);
	CHECK_INT(votes[1], 1);
	CHECK_INT(votes[0], 1);
	CHECK_INT(waited, 25);
	CHECK_INT(pmic_writes, 4);
	CHECK_INT(last_reg, 0x43);
	CHECK_INT(st.shadow[0x42 - RS_PMIC_FIRST], 0);

	/* A wait that suspends: the request ends at the wait, refuses another one meanwhile, and
	 * rs_resume() makes the last write. */
	uint8_t none[RS_SELECTORS] = {0};

	suspend = true;
	CHECK_INT(run(RS_ON, &st), RS_SUSPEND);
	CHECK_INT(pmic_writes, 3);
	CHECK(rs_suspended(&st));
	CHECK_INT(rs_request(&st, RS_CHANGE, none, RS_ASP_GIVEN), -EBUSY);
	CHECK_INT(rs_resume(&st), 0);
	CHECK_INT(pmic_writes, 4);
	CHECK(!rs_suspended(&st));
	CHECK_INT(rs_resume(&st), 0);
	suspend = false;

	/* A failing write stops the request. */
	pmic_fail = -EIO;
	CHECK_INT(run(RS_ON, &st), -EIO);
	CHECK_INT(pmic_writes, 1);
	pmic_fail = 0;

	/* rs_simulate() leaves the state as it was. */
	uint8_t sel[RS_SELECTORS] = {0};

	CHECK_INT(run(RS_OFF, &st), 0);
	st.shadow[0x42 - RS_PMIC_FIRST] = 0x55;
	CHECK_INT(rs_simulate(&st, RS_ON, sel, RS_ASP_GIVEN, &ops, NULL), 0);
	CHECK_INT(st.shadow[0x42 - RS_PMIC_FIRST], 0x55);
}

static void test_exit_and_volt(void) {
	struct rs_state st;

	header();
	/* ASetVolt 12 on, then Exit: the write is made and the request ends cancelled. */
	const uint16_t cmds[] = {
	        CMD(0, 1), BRANCH(3, 8), CMD(0x1D, 2), 0x12, 1, CMD(0x32, 1), 7, CMD(0x19, 1), 1};

	put(cmds, sizeof(cmds) / sizeof(cmds[0]));
	CHECK_INT(run(RS_ON, &st), -ECANCELED);
	CHECK_INT(pmic_writes, 1);
	CHECK_INT(last_reg, 0x4D);
	CHECK_INT(last_value, 0x40);

	/* Any other supply is refused (only 12 occurs, fact 19). */
	w[RS_HEADER_WORDS + 3] = 6;
	CHECK_INT(run(RS_ON, &st), -EBADMSG);
	CHECK_INT(pmic_writes, 0);
}

static void test_call_steps(void) {
	/* The script's Volume (step - 1) for the stock's levels, doc/hw/audio-scripts.md fact 64. */
	static const unsigned volumes[] = {1, 4, 8, 12, 15};

	for (unsigned i = 0; i < AUDIO_CALL_LEVELS; i++)
		CHECK_INT(audio_call_step(i + 1) - 1, volumes[i]);
	CHECK_INT(audio_call_step(AUDIO_CALL_LEVELS + 1), AUDIO_VOLUME_STEPS);
}

int main(void) {
	CHECK(audio_wireless_gain(0) == 0);
	for (unsigned i = 1; i <= 20; i++)
		CHECK(audio_wireless_gain(i) > audio_wireless_gain(i - 1));
	CHECK(audio_wireless_gain(20) == 32768);
	CHECK(audio_wireless_gain(21) == 0);
	test_call_steps();
	test_check();
	test_bounds();
	test_vote_and_effects();
	test_exit_and_volt();
	return check_result("test_route_script");
}
