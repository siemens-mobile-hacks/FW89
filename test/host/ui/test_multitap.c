/* SPDX-License-Identifier: MIT */
/* ui/textinput/multitap.c: cycling, commit timing, sentence case, modes, alphabets, FAT names. */
#include <stdio.h>
#include <string.h>

#include "ui/multitap.h"

static int failures;

#define CHECK(cond)                                                                    \
	do {                                                                               \
		if (!(cond)) {                                                                 \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                     \
			failures++;                                                                \
		}                                                                              \
	} while (0)

#define COMMIT 1000

static void keys(struct mt *m, const char *digits, uint32_t *t) {
	for (const char *p = digits; *p; p++) {
		if (*p == ' ') {
			*t += COMMIT;
			mt_tick(m, *t);
			continue;
		}
		mt_digit(m, *p - '0', *t, COMMIT);
		*t += 100;
	}
}

static void test_cycle_and_commit(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "", MT_EN, 255, false);
	keys(&m, "44", &t);
	CHECK(!strcmp(m.text, "H"));
	CHECK(m.pend == 4 && m.idx == 1);
	CHECK(!mt_tick(&m, t));
	CHECK(mt_tick(&m, t + COMMIT));
	CHECK(m.pend < 0);
	keys(&m, "444", &t);
	CHECK(!strcmp(m.text, "Hi"));
	/* A different key commits at once. */
	keys(&m, "2", &t);
	CHECK(!strcmp(m.text, "Hia"));
	CHECK(m.len == 3 && m.cur == 3);
	/* Cycling wraps around, through the digit and the accented letters. */
	mt_init(&m, "", MT_EN, 255, false);
	mt_next_mode(&m); /* abc */
	t = 0;
	keys(&m, "22222", &t);
	CHECK(!strcmp(m.text, "ä"));
	keys(&m, "2222222", &t);
	CHECK(!strcmp(m.text, "a"));
}

static void test_sentence_case(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "", MT_EN, 255, false);
	keys(&m, "2 2 1 0 2", &t);
	CHECK(!strcmp(m.text, "Aa. A"));
	mt_init(&m, "x", MT_EN, 255, false);
	keys(&m, "0 2", &t);
	CHECK(!strcmp(m.text, "x a"));
}

static void test_modes_and_alphabets(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "", MT_EN, 255, false);
	CHECK(!strcmp(mt_mode_label(&m), "Abc"));
	mt_next_mode(&m);
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "ABC"));
	keys(&m, "33 3", &t);
	CHECK(!strcmp(m.text, "ED"));
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "123"));
	keys(&m, "77", &t);
	CHECK(!strcmp(m.text, "ED77"));
	mt_next_lang(&m);
	CHECK(m.lang == MT_RU && !strcmp(mt_mode_label(&m), "Абв"));
	keys(&m, " 22", &t);
	CHECK(!strcmp(m.text, "ED77б")); /* not a sentence start */
	mt_next_mode(&m);
	mt_next_mode(&m);
	keys(&m, "9999", &t);
	CHECK(!strcmp(m.text, "ED77бЯ"));
	CHECK(m.len == 6);
}

static void test_edit(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "Teardrop", MT_EN, 255, false);
	mt_home(&m);
	mt_right(&m);
	CHECK(mt_erase(&m));
	CHECK(!strcmp(m.text, "eardrop") && m.cur == 0);
	CHECK(!mt_erase(&m));
	mt_end(&m);
	CHECK(mt_insert(&m, "€"));
	CHECK(!strcmp(m.text, "eardrop€") && m.len == 8);
	mt_left(&m);
	keys(&m, "0", &t);
	CHECK(!strcmp(m.text, "eardrop €"));
}

static void test_limits_and_fat(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "abc", MT_EN, 4, true);
	keys(&m, "2 2", &t);
	CHECK(!strcmp(m.text, "abca"));
	CHECK(m.len == 4);
	/* The cycle of 1 skips what FAT names can't hold: none of .,-_!'()&@1 is refused. */
	mt_init(&m, "", MT_EN, 255, true);
	CHECK(!mt_insert(&m, "a:b"));
	CHECK(m.len == 0);
	CHECK(mt_insert(&m, "#"));
	CHECK(!strcmp(m.text, "#"));
}

int main(void) {
	test_cycle_and_commit();
	test_sentence_case();
	test_modes_and_alphabets();
	test_edit();
	test_limits_and_fat();
	printf("%s test_multitap\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
