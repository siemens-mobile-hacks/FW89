/* SPDX-License-Identifier: MIT */
#include <fw89/system/t9.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fw89/settings.h>

#include "ui/multitap.h"
#include "ui/t9word.h"

static int32_t learning = 1;

int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	assert(id == FW89_SYSTEM_SETTING_T9_LEARNING);
	*value = learning;
	return 0;
}

static struct t9_choices c;

static void first(const char *digits, bool ru, const char *word) {
	t9_lookup(digits, ru, &c);
	assert(c.exact && !strcmp(c.word[0], word));
}

/* Key sequences measured on the stock (doc/ui/stock-t9.md). "n": the left softkey, "c": Clear,
 * "<" ">": Left and Right, "#": the mode key, "h5": 5 held, " ": a pause, others: digits. */
static struct mt e;
static struct t9_word w;

static void type(const char *keys) {
	static uint32_t now;
	for (const char *k = keys; *k; k++) {
		now += 200;
		if (*k == ' ') {
			now += 1000;
			mt_tick(&e, now);
		} else if (*k == 'n')
			t9w_next(&w, &e);
		else if (*k == 'c') {
			if (!t9w_clear(&w, &e))
				mt_erase(&e);
		} else if (*k == '<')
			t9w_left(&w, &e);
		else if (*k == '>')
			t9w_right(&w, &e);
		else if (*k == '#')
			mt_next_mode(&e, true);
		else if (*k == 'h') {
			k++;
			t9w_digit(&w, &e, *k - '0', now, 1000);
			t9w_hold_digit(&w, &e, *k - '0');
		} else if (*k == '1') {
			t9w_close(&w, &e, true);
			mt_digit(&e, 1, now, 1000);
		} else
			t9w_digit(&w, &e, *k - '0', now, 1000);
		if (*k != '#')
			e.cycling = false;
	}
}

static void begin(const char *text) {
	mt_init(&e, text, MT_EN, 100, false);
	e.t9 = true;
	e.multiline = true;
	t9w_forget(&w);
}

static void words(void) {
	begin("");
	type("4663");
	assert(!strcmp(e.text, "Good") && w.open && e.mode == MT_LOWER);
	type("n");
	assert(!strcmp(e.text, "Home"));
	type("c3");
	assert(!strcmp(e.text, "Good"));
	/* After the last word one blank, then the first again. */
	for (unsigned i = 0; i < w.c.count; i++)
		type("n");
	assert(t9w_blank(&w) && !strcmp(e.text, "____"));
	type("n");
	assert(!strcmp(e.text, "Good"));
	/* Leaving the blank removes it. */
	type("1 4663");
	for (unsigned i = 0; i < w.c.count; i++)
		type("n");
	type("1");
	assert(!strcmp(e.text, "Good  "));
	/* A quick second 1 is a newline. */
	begin("");
	type("466311");
	assert(!strcmp(e.text, "Good\n"));

	/* A key without a word is kept as a blank; more of them are ignored. */
	begin("a ");
	type("99997");
	assert(t9w_blank(&w) && !w.c.count);
	unsigned len = e.len;
	type("99");
	assert(e.len == len);
	t9w_unblank(&w, &e);
	assert(!t9w_blank(&w) && e.len == len - 1);

	/* # inside a word: a capital for its next letter. */
	begin("a ");
	type("46#63");
	assert(!strcmp(e.text, "a goOd") && w.open);

	/* A held digit drops its letter and ends the word. */
	begin("a ");
	type("43");
	char before[16];
	snprintf(before, sizeof(before), "%.8s5", e.text);
	type("h5");
	assert(!strcmp(e.text, before) && !w.open);

	/* 0 inside a word. */
	begin("");
	type("46630");
	assert(!strcmp(e.text, "Good.") && w.open);
	type("55");
	assert(!strcmp(e.text, "Good'll"));
	type("ccc");
	assert(!strcmp(e.text, "Good") && w.open);
	type("0 843");
	assert(!strcmp(e.text, "Good.the"));
	begin("a ");
	type("4807");
	assert(!strcmp(e.text, "a it's"));
	/* A quick second 0 goes on through the punctuation. */
	begin("");
	type("466300");
	assert(!strcmp(e.text, "Good,") && !w.open && e.pend == 0);
	type("0");
	assert(!strcmp(e.text, "Good?"));

	/* Left and Right step out of a word and back into a known one. */
	begin("");
	type("46631 4663");
	type("<");
	assert(!w.open && e.cur == 5);
	type("<");
	assert(w.open && e.cur == 4);
	type("n");
	assert(!strcmp(e.text, "Home good"));
	type(">>");
	assert(!w.open && e.cur == 5);
	type(">");
	assert(w.open && e.cur == 9);
	begin("eGood");
	type("<");
	assert(!w.open && e.cur == 4);

	/* What is before the cursor, from the text alone. */
	static const struct {
		const char *text, *before;
	} parted[] = {{"", "."}, {"  \n", "."}, {"good ", "good"}, {"good  \n ", "good"},
	        {"GOOD ", "good"}, {"goodgood ", "goodgood"}, {"\"good ", "good"}, {"-good ", "good"},
	        {"good. ", "."}, {"good? ", "."}, {"good… ", "."}, {"so: ", "."}, {"good, ", ","},
	        {"good; ", ","}, {"good5 ", "*"}, {"5good ", "*"}, {"5 ", "*"}, {"good) ", "*"},
	        {"I'm ", "i'm"}, {"DON’T ", "don't"}, {"'tis ", "tis"}, {"' ", "*"}, {"é ", "*"},
	        {"Привет ", "привет"}, {"Ёж ", "ёж"}, {"приветgood ", "*"}, {"good", "*"},
	        {"abcdefghijklmnopqrstuvwxyz ", "*"}};
	for (unsigned i = 0; i < sizeof(parted) / sizeof(parted[0]); i++) {
		char before[T9_BYTES];
		begin(parted[i].text);
		t9w_before(&e, e.cur, before);
		if (strcmp(before, parted[i].before))
			printf("\"%s\": %s\n", parted[i].text, before);
		assert(!strcmp(before, parted[i].before));
	}

	/* Without a pair of its own: the dictionary's, or the commonest words. English "I" is one. */
	assert(!fw89_t9_delete(NULL));
	t9_next("qzx", false, &c);
	assert(c.count >= 3);
	struct t9_choices any = c;
	t9_next("*", false, &c);
	assert(c.count == any.count && !strcmp(c.word[0], any.word[0]));
	t9_next("привет", false, &c);
	assert(c.count == any.count && !strcmp(c.word[0], any.word[0]));
	t9_next("i'm", false, &c);
	assert(c.count && strcmp(c.word[0], any.word[0]));
	/* Learned after an apostrophe, apart from the same letters without one. */
	t9_learn("we're", "zebra");
	t9_learn("qzx", "i");
	t9_next("we're", false, &c);
	assert(!strcmp(c.word[0], "zebra"));
	t9_next("were", false, &c);
	assert(strcmp(c.word[0], "zebra"));
	t9_next("qzx", false, &c);
	assert(!strcmp(c.word[0], "I"));
	t9_learn(".", "zebra");
	t9_next(".", false, &c);
	assert(c.count && strcmp(c.word[0], "zebra"));

	/* The mark that ends a word isn't learned with it. */
	char learned[T9_BYTES];
	assert(!fw89_t9_delete(NULL));
	begin("");
	w.learn = true;
	type("4663014663");
	assert(fw89_t9_dictionary_get_word(0, learned, sizeof(learned)) && !strcmp(learned, "good"));
	w.learn = false;
	assert(!fw89_t9_delete(NULL));

	/* No room: the key does nothing. */
	begin("");
	e.max = 2;
	type("466");
	assert(e.len == 2 && w.open);
}

int main(void) {
	if (mkdir("t9-test", 0700))
		assert(errno == EEXIST);
	unlink("t9-test/t9-v1");
	unlink("t9-test/t9-v1.tmp");
	unlink("t9-test/t9-v1.damaged");
	pid_t pid = fork();
	assert(pid >= 0);
	if (!pid) {
		/* A truncated write cannot disable the ROM vocabulary. */
		FILE *bad = fopen("t9-test/t9-v1", "w");
		assert(bad && fputs("short", bad) >= 0 && !fclose(bad));
		first("4663", false, "good");
		/* It is set aside once, and words are learned again. */
		assert(!access("t9-test/t9-v1.damaged", F_OK) && access("t9-test/t9-v1", F_OK));
		assert(!fw89_t9_dictionary_add_word("afresh") && !access("t9-test/t9-v1", F_OK));
		assert(!fw89_t9_delete(NULL));
		first("4663", false, "good");
		assert(c.exact >= 2 && !strcmp(c.word[1], "home"));
		first("664237", true, "привет");
		first("7343755254", true, "телефонами");
		first("24335683542", true, "видеосъемка"); /* six-bit suffix with ъ */
		first("26763824469", true, "встречались");
		first("462642954", true, "красивыми");
		t9_lookup("0", false, &c);
		assert(!c.count);
		t9_lookup("2222222222222222222222222", false, &c);
		assert(!c.count);
		assert(fw89_t9_dictionary_add_word("mixedЯ") == -EINVAL);
		assert(fw89_t9_dictionary_add_word("a") == -EINVAL);
		assert(fw89_t9_dictionary_add_word("12345") == -EINVAL);
		assert(!fw89_t9_dictionary_add_word("Ёжебрат"));
		t9_learn("привет", "ёжебрат");
		t9_learn("hello", "there");
		t9_learn("hello", "friend");
		t9_learn("hello", "there");
		assert(!t9_flush());
		assert(!rename("t9-test/t9-v1", "t9-test/t9-v1.tmp"));
		_exit(0);
	}
	int status;
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
	first("3332627", true, "ёжебрат");
	t9_next("привет", true, &c);
	assert(c.count && !strcmp(c.word[0], "ёжебрат"));
	assert(!fw89_t9_delete("Ёжебрат"));
	t9_next("привет", true, &c);
	assert(c.count && !strcmp(c.word[0], "как"));
	t9_next("как", true, &c);
	assert(c.count && !strcmp(c.word[0], "дела"));
	t9_next("hello", false, &c);
	assert(c.count >= 2 && !strcmp(c.word[0], "there") && !strcmp(c.word[1], "friend"));
	assert(!fw89_t9_dictionary_add_word("good") && !fw89_t9_dictionary_add_word("home"));
	first("4663", false, "home");
	t9_learn("", "good");
	first("4663", false, "good");
	assert(!fw89_t9_delete(NULL));
	char word[T9_BYTES];
	assert(!fw89_t9_dictionary_get_word(0, word, sizeof(word)));
	t9_next("hello", false, &c);
	assert(c.count && !strcmp(c.word[0], "how"));

	/* A saved contact's name. */
	learning = 0;
	fw89_t9_dictionary_learn_name("Zoltan");
	assert(!fw89_t9_dictionary_get_word(0, word, sizeof(word)));
	learning = 1;
	fw89_t9_dictionary_learn_name("Dr. Xavier O'Brien-Müller Кузьма 7up ");
	static const char *const learned[] = {"кузьма", "brien", "xavier", "dr"};
	for (unsigned i = 0; i < 4; i++)
		assert(fw89_t9_dictionary_get_word(i, word, sizeof(word)) && !strcmp(word, learned[i]));
	assert(!fw89_t9_dictionary_get_word(4, word, sizeof(word)));
	first("928437", false, "xavier");
	assert(!fw89_t9_delete(NULL));

	assert(!fw89_t9_dictionary_add_word("goodbye"));
	first("4663", false, "good");
	for (int i = 0; i < 150; i++) {
		char generated[] = {'z', 'a' + i / 26, 'a' + i % 26, 0};
		t9_learn("", generated);
	}
	assert(fw89_t9_dictionary_get_word(127, word, sizeof(word)) && !strcmp(word, "goodbye"));
	assert(!fw89_t9_dictionary_get_word(128, word, sizeof(word)));
	assert(!fw89_t9_delete(NULL));

	words();
	struct mt m;
	mt_init(&m, "!", MT_RU, 7, false);
	mt_home(&m);
	assert(mt_replace_word(&m, 0, "при", 1));
	assert(mt_replace_word(&m, 3, "привет", 1));
	assert(!mt_replace_word(&m, 6, "приветы", 1));
	assert(!strcmp(m.text, "Привет!") && m.cur == 6 && m.len == 7);
	assert(mt_replace_word(&m, 6, "", 1));
	assert(!strcmp(m.text, "!") && !m.cur && m.len == 1);
	return 0;
}
