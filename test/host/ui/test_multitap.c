/* SPDX-License-Identifier: MIT */
/* ui/textinput/multitap.c: cycling, commit timing, sentence case, modes, alphabets, FAT names. */
#include <stdio.h>
#include <string.h>

#include <text/text.h>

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

static void press(struct mt *m, int digit, unsigned times, uint32_t *t) {
	for (unsigned i = 0; i < times; i++) {
		mt_digit(m, digit, *t, COMMIT);
		*t += 100;
	}
}

/* A whole cycle of key d, one letter per press: the text after each press. */
static void cycle(int lang, int d, const char *expect) {
	struct mt m;
	uint32_t t = 0;
	unsigned n = (unsigned)tx_utf8_length(mt_letters(&(struct mt){.lang = lang}, d));
	char got[MT_TEXT_MAX] = "", first[16] = "";

	mt_init(&m, "", lang, 255, false);
	mt_next_mode(&m); /* abc: the letters as in the table */
	for (unsigned i = 0; i < n; i++) {
		press(&m, d, 1, &t);
		strcat(got, m.text);
		if (!i)
			strcpy(first, m.text);
	}
	CHECK(!strcmp(got, expect));
	press(&m, d, 1, &t); /* one more: the first again */
	CHECK(!strcmp(m.text, first));
}

static bool has_symbol(const char *sym) {
	for (unsigned i = 0; i < mt_symbol_count; i++)
		if (!strcmp(mt_symbols[i], sym))
			return true;
	return false;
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
}

/* The stock's cycles (doc/ui/README.md, "Letters"), in the stock's order. */
static void test_stock_cycles(void) {
	/* The digit ends the Latin cycles; the accented letters follow it. */
	cycle(MT_EN, 2, "abc2äàæåç");
	cycle(MT_EN, 3, "def3éè");
	cycle(MT_EN, 4, "ghi4ì");
	cycle(MT_EN, 5, "jkl5");
	cycle(MT_EN, 6, "mno6öøòñ");
	cycle(MT_EN, 7, "pqrs7ß");
	cycle(MT_EN, 8, "tuv8üù");
	cycle(MT_EN, 9, "wxyz9");
	/* 0 is the punctuation key, 1 is space (the stock has a newline between). */
	cycle(MT_EN, 0, ".,?!'\"0+-()@/:_");
	cycle(MT_EN, 1, " 1");
	cycle(MT_RU, 0, ".,?!'\"0+-()@/:_");
	cycle(MT_RU, 1, " 1");
	cycle(MT_RU, 2, "абвг2abc");
	cycle(MT_RU, 3, "деёжзє3def");
	cycle(MT_RU, 4, "ийкл4ghiї");
	cycle(MT_RU, 5, "мно5jkl");
	cycle(MT_RU, 6, "прс6mno");
	cycle(MT_RU, 7, "туфх7pqrs");
	cycle(MT_RU, 8, "цчшщъ8tuv");
	cycle(MT_RU, 9, "ыьэюя9wxyz");
	/* Upper case comes from the lower-case table (the stock's own upper tables
	   differ in the accents they list). */
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "", MT_EN, 255, false);
	mt_next_mode(&m);
	mt_next_mode(&m);
	press(&m, 2, 5, &t);
	CHECK(!strcmp(m.text, "Ä"));
	mt_init(&m, "", MT_RU, 255, false);
	mt_next_mode(&m);
	mt_next_mode(&m);
	press(&m, 7, 2, &t);
	CHECK(!strcmp(m.text, "У"));
	press(&m, 7, 4, &t);
	CHECK(!strcmp(m.text, "P")); /* the Latin letters after the digit */
}

static void test_sentence_case(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "", MT_EN, 255, false);
	keys(&m, "2 2 0 1 2", &t);
	CHECK(!strcmp(m.text, "Aa. A"));
	mt_init(&m, "x", MT_EN, 255, false);
	keys(&m, "1 2", &t);
	CHECK(!strcmp(m.text, "x a"));
}

/* A held #: the appmgr sends the long event alone (the short press comes on release). */
static void hold_hash(struct mt *m) {
	mt_toggle_digits(m);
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
	/* # never reaches 123: Abc → abc → ABC → Abc. */
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "Abc"));
	mt_next_mode(&m);
	mt_next_mode(&m);
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "Abc"));
	/* Hold #: 123, and back to the case that was set. */
	mt_next_mode(&m);
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "ABC"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "123"));
	keys(&m, "77", &t);
	CHECK(!strcmp(m.text, "ED77"));
	keys(&m, "222", &t);
	CHECK(!strcmp(m.text, "ED77222")); /* letters are digits here */
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "ABC"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "123"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "ABC"));
	/* # alone goes Abc → abc; a hold from abc is 123 and back to abc. */
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "Abc"));
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "abc"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "123"));
	/* # alone in 123 goes back to the letters too, to the case that was set. */
	mt_next_mode(&m);
	CHECK(!strcmp(mt_mode_label(&m), "abc"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "123"));
	hold_hash(&m);
	CHECK(!strcmp(mt_mode_label(&m), "abc"));
	/* Hold *: the other alphabet, in sentence case whatever the mode was. */
	mt_next_mode(&m);
	mt_next_mode(&m);
	hold_hash(&m);
	mt_next_lang(&m);
	CHECK(m.lang == MT_RU && m.mode == MT_SENTENCE && !strcmp(mt_mode_label(&m), "Абв"));
	CHECK(!strcmp(mt_lang_label(m.lang), "RU"));
	keys(&m, " 22", &t);
	CHECK(!strcmp(m.text, "ED77222б")); /* not a sentence start */
	mt_next_lang(&m);
	CHECK(m.lang == MT_EN && m.mode == MT_SENTENCE && !strcmp(mt_lang_label(m.lang), "EN"));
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
	keys(&m, "1", &t);
	CHECK(!strcmp(m.text, "eardrop €"));
	CHECK(mt_insert(&m, "/"));
	CHECK(!strcmp(m.text, "eardrop /€"));
}

static void test_byte_limit(void) {
	struct mt m;
	char text[MT_TEXT_MAX];
	memset(text, 'x', sizeof(text));
	text[sizeof(text) - 2] = 0;
	mt_init(&m, text, MT_EN, MT_TEXT_MAX, false);
	/* The one free byte fits a, b, c and 2, but none of the accents. */
	mt_home(&m);
	uint32_t t = 0;
	press(&m, 2, 5, &t);
	CHECK(m.cur == 1 && m.len == MT_TEXT_MAX - 1 && m.idx == 0);
	CHECK(m.text[0] == 'A' && !strcmp(m.text + 1, text));

	/* Refuse the entire insertion if a later character won't fit. */
	mt_init(&m, text, MT_EN, MT_TEXT_MAX, false);
	CHECK(!mt_insert(&m, "a€"));
	CHECK(!strcmp(m.text, text));
	CHECK(!mt_insert(&m, "я"));
	CHECK(!strcmp(m.text, text));
}

static void test_limits_and_fat(void) {
	struct mt m;
	uint32_t t = 0;
	mt_init(&m, "abc", MT_EN, 4, true);
	keys(&m, "2 2", &t);
	CHECK(!strcmp(m.text, "abca"));
	CHECK(m.len == 4);
	/* A FAT name's cycle of 0 skips ? " / : (the stock's 15 less those four). */
	mt_init(&m, "", MT_EN, 255, true);
	press(&m, 0, 11, &t);
	CHECK(!strcmp(m.text, "_"));
	press(&m, 0, 1, &t);
	CHECK(!strcmp(m.text, "."));
	/* The symbol sheet has what an address needs, and a FAT name refuses part of it. */
	CHECK(has_symbol("/") && has_symbol(":") && has_symbol("?") && has_symbol("*"));
	CHECK(has_symbol("=") && has_symbol("+") && has_symbol("&") && has_symbol("%"));
	CHECK(has_symbol("#") && has_symbol("@") && has_symbol("~") && has_symbol("_"));
	CHECK(mt_symbol_count == 35 && mt_symbol_count % 7 == 0); /* whole rows in the sheet */
	CHECK(mt_symbol_allowed(&m, ".") && !mt_symbol_allowed(&m, "/") && !mt_symbol_allowed(&m, ":"));
	CHECK(!mt_insert(&m, "a:b"));
	CHECK(m.len == 1);
	CHECK(mt_insert(&m, "#"));
	CHECK(!strcmp(m.text, ".#"));
	mt_init(&m, "", MT_EN, 255, false);
	CHECK(mt_symbol_allowed(&m, "/") && mt_symbol_allowed(&m, ":") && mt_symbol_allowed(&m, "\""));
	CHECK(mt_insert(&m, "http://a.b/"));
	CHECK(!strcmp(m.text, "http://a.b/"));
}

static void test_selection(void) {
	struct mt m;
	mt_init(&m, "Я#abc", MT_RU, 6, false);
	CHECK(mt_replace_range(&m,1,3,"ёж\n"));
	CHECK(!strcmp(m.text,"Яёж\nbc") && m.cur==4 && m.len==6);
	CHECK(!mt_replace_range(&m,0,0,"x"));
	CHECK(!mt_replace_range(&m,2,8,""));
	CHECK(!strcmp(m.text,"Яёж\nbc"));
	CHECK(mt_replace_range(&m,0,6,"") && !m.len && !m.cur);
}

int main(void) {
	test_selection();
	test_cycle_and_commit();
	test_stock_cycles();
	test_sentence_case();
	test_modes_and_alphabets();
	test_edit();
	test_limits_and_fat();
	test_byte_limit();
	printf("%s test_multitap\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
