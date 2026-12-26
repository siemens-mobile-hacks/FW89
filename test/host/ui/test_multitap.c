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
	m.autocase = false;
	m.multiline = true;
	mt_set_mode(&m, MT_LOWER);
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

static bool has_symbol(const struct mt_symbol_table *t, const char *sym) {
	for (unsigned i = 0; i < t->count; i++)
		if (!strcmp(t->sym[i], sym))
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
	/* 0 is the punctuation key, 1 is space and newline. */
	cycle(MT_EN, 0, ".,?!'\"0+-()@/:_");
	cycle(MT_EN, 1, " \n1");
	cycle(MT_RU, 0, ".,?!'\"0+-()@/:_");
	cycle(MT_RU, 1, " \n1");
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
	mt_set_mode(&m, MT_UPPER);
	press(&m, 2, 5, &t);
	CHECK(!strcmp(m.text, "Ä"));
	mt_init(&m, "", MT_RU, 255, false);
	mt_set_mode(&m, MT_UPPER);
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
	static const struct {
		const char *text;
		bool capital;
	} starts[] = {{"", true}, {"  ", true}, {"a", false}, {"a.", false}, {"a. ", true},
	        {"a! ", true}, {"a?  ", true}, {"a: ", true}, {"a, ", false}, {"a ¿", true},
	        {"a.\n", true}};
	for (unsigned i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
		mt_init(&m, starts[i].text, MT_EN, 255, false);
		CHECK((m.mode == MT_ONCE) == starts[i].capital);
	}
}

/* The mode after each of n presses of #. */
/* A person's name: every word, after the stock's separators, but not after an apostrophe. */
static void test_name_case(void) {
	static const struct {
		const char *text;
		int mode;
	} at[] = {{"", MT_ONCE}, {"Anna", MT_LOWER}, {"Anna ", MT_ONCE}, {"Anna Maria-", MT_ONCE},
	        {"Dr.", MT_ONCE}, {"(", MT_ONCE}, {"O'", MT_LOWER}, {"Анна ", MT_ONCE}, {"A4", MT_LOWER}};
	struct mt m;
	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		mt_init(&m, at[i].text, MT_EN, 40, false);
		m.names = true;
		mt_recase(&m, false);
		CHECK(m.mode == at[i].mode);
	}
	mt_init(&m, "", MT_EN, 40, false);
	m.names = true;
	mt_recase(&m, false);
	static const char keys[] = "2126"; /* a, space, a, m */
	for (unsigned i = 0; keys[i]; i++) {
		mt_digit(&m, keys[i] - '0', 0, 1000);
		mt_commit(&m);
	}
	CHECK(!strcmp(m.text, "A Am"));
}

static void hashes(struct mt *m, bool t9, unsigned n, char *out) {
	out[0] = 0;
	for (unsigned i = 0; i < n; i++) {
		mt_next_mode(m, t9);
		sprintf(out + strlen(out), "%s%s ", m->t9 && m->mode != MT_DIGITS ? "T" : "",
		        mt_mode_label(m));
	}
	m->cycling = false;
}

/* The runs measured on the EL71 (doc/ui/stock-t9.md, "The # key"). */
static void test_hash_cycle(void) {
	struct mt m;
	char got[128];
	mt_init(&m, "x", MT_EN, 255, false);
	hashes(&m, false, 5, got);
	CHECK(!strcmp(got, "Abc 123 abc Abc 123 "));
	mt_set_mode(&m, MT_LOWER);
	hashes(&m, true, 9, got);
	CHECK(!strcmp(got, "Abc Tabc TAbc 123 abc Abc Tabc TAbc 123 "));
	hashes(&m, true, 5, got);
	CHECK(!strcmp(got, "abc Abc Tabc TAbc 123 "));
	m.t9 = true;
	mt_set_mode(&m, MT_LOWER);
	hashes(&m, true, 8, got);
	CHECK(!strcmp(got, "TAbc abc Abc 123 abc Abc Tabc TAbc "));
	hashes(&m, true, 3, got);
	CHECK(!strcmp(got, "abc Abc 123 "));
	/* Straight after a capital: the lock, and from it abc. */
	mt_init(&m, "xG", MT_RU, 255, false);
	hashes(&m, true, 2, got);
	CHECK(!strcmp(got, "АБВ абв "));
}

static void test_capitals(void) {
	struct mt m;
	uint32_t t = 0;
	/* One capital in the middle of a sentence. */
	mt_init(&m, "g", MT_EN, 255, false);
	mt_next_mode(&m, false);
	m.cycling = false;
	keys(&m, "5 5 ", &t);
	CHECK(!strcmp(m.text, "gJj") && m.mode == MT_LOWER);
	/* It waits over a space and a cursor move. */
	mt_next_mode(&m, false);
	m.cycling = false;
	keys(&m, "1 ", &t);
	CHECK(m.mode == MT_ONCE);
	mt_left(&m);
	mt_right(&m);
	keys(&m, "5 5 ", &t);
	CHECK(!strcmp(m.text, "gJj Jj"));
	/* A capital, then # : all capitals until the next #. */
	mt_set_mode(&m, MT_ONCE);
	keys(&m, "2", &t);
	mt_next_mode(&m, false);
	keys(&m, "2 1 2 ", &t);
	CHECK(!strcmp(m.text, "gJj JjAA A") && m.mode == MT_UPPER);
	/* A held digit in place of its letter. */
	keys(&m, "3", &t);
	mt_hold_digit(&m, 3);
	CHECK(!strcmp(m.text, "gJj JjAA A3") && m.pend < 0);
	/* A phone number: only its characters, and a held leading 0 is a "+". */
	struct mt p;
	mt_init(&p, "", MT_EN, 20, false);
	p.phone = true;
	mt_set_mode(&p, MT_DIGITS);
	keys(&p, "0", &t);
	mt_hold_zero(&p);
	keys(&p, "70", &t);
	mt_hold_zero(&p);
	CHECK(!strcmp(p.text, "+70"));
	CHECK(mt_symbol_allowed(&p, "+") && mt_symbol_allowed(&p, "*") && mt_symbol_allowed(&p, "#"));
	CHECK(!mt_symbol_allowed(&p, "@") && !mt_symbol_allowed(&p, "€") && !mt_insert(&p, "a"));
	/* One that takes tones: a held 0 further on is a pause. */
	mt_init(&p, "", MT_EN, 32, false);
	p.phone = p.tones = true;
	mt_set_mode(&p, MT_DIGITS);
	keys(&p, "0", &t);
	mt_hold_zero(&p);
	keys(&p, "120", &t);
	mt_hold_zero(&p);
	keys(&p, "0", &t);
	mt_hold_zero(&p);
	keys(&p, "3", &t);
	CHECK(!strcmp(p.text, "+12pp3"));
	/* 123 by # and back. */
	mt_set_mode(&m, MT_DIGITS);
	keys(&m, "77", &t);
	CHECK(!strcmp(m.text, "gJj JjAA A377"));
	mt_set_lang(&m, MT_RU);
	CHECK(!strcmp(mt_lang_label(m.lang), "RU") && m.mode == MT_DIGITS);
}

static void test_words(void) {
	struct mt m;
	mt_init(&m, "one two ", MT_EN, 255, false);
	mt_word_left(&m);
	CHECK(m.cur == 7);
	mt_word_left(&m);
	CHECK(m.cur == 3);
	mt_word_right(&m);
	CHECK(m.cur == 4);
	mt_word_right(&m);
	CHECK(m.cur == 8);
	CHECK(mt_erase_word(&m) && !strcmp(m.text, "one two"));
	CHECK(mt_erase_word(&m) && !strcmp(m.text, "one"));
	CHECK(mt_erase_word(&m) && !m.len && m.mode == MT_ONCE && !mt_erase_word(&m));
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
	CHECK(m.text[0] == 'a' && !strcmp(m.text + 1, text));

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
	static const char *const address[] = {
	        "/", ":", "?", "*", "=", "+", "&", "%", "#", "@", "~", "_"};
	for (unsigned i = 0; i < sizeof(address) / sizeof(address[0]); i++)
		CHECK(has_symbol(&mt_symbols_240, address[i]) && has_symbol(&mt_symbols_132, address[i]));
	CHECK(!strcmp(mt_symbols_240.sym[mt_symbols_240.first], "."));
	CHECK(!strcmp(mt_symbols_132.sym[mt_symbols_132.first], "*"));
	CHECK(!mt_symbol_allowed(&m, "\n"));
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
	test_name_case();
	test_hash_cycle();
	test_capitals();
	test_words();
	test_edit();
	test_limits_and_fat();
	test_byte_limit();
	printf("%s test_multitap\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
