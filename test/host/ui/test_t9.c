/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ui/multitap.h"
#include "ui/t9.h"

static struct t9_choices c;

static void first(const char *digits, bool ru, const char *word) {
	t9_lookup(digits, ru, &c);
	assert(c.exact && !strcmp(c.word[0], word));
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
		assert(!fw89_t9_add("afresh") && !access("t9-test/t9-v1", F_OK));
		assert(!fw89_t9_delete(NULL));
		first("4663", false, "good");
		assert(c.exact >= 2 && !strcmp(c.word[1], "home"));
		first("664237", true, "привет");
		first("7343755254", true, "телефонами");
		first("26763824469", true, "встречались");
		first("462642954", true, "красивыми");
		t9_lookup("0", false, &c);
		assert(!c.count);
		t9_lookup("2222222222222222222222222", false, &c);
		assert(!c.count);
		assert(fw89_t9_add("mixedЯ") == -EINVAL);
		assert(fw89_t9_add("a") == -EINVAL);
		assert(fw89_t9_add("12345") == -EINVAL);
		assert(!fw89_t9_add("Ёжебрат"));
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
	t9_next("привет", &c);
	assert(c.count && !strcmp(c.word[0], "ёжебрат"));
	assert(!fw89_t9_delete("Ёжебрат"));
	t9_next("привет", &c);
	assert(c.count && !strcmp(c.word[0], "как"));
	t9_next("как", &c);
	assert(c.count && !strcmp(c.word[0], "дела"));
	t9_next("hello", &c);
	assert(c.count >= 2 && !strcmp(c.word[0], "there") && !strcmp(c.word[1], "friend"));
	assert(!fw89_t9_add("good") && !fw89_t9_add("home"));
	first("4663", false, "home");
	t9_learn("", "good");
	first("4663", false, "good");
	assert(!fw89_t9_delete(NULL));
	char word[T9_BYTES];
	assert(!fw89_t9_word(0, word, sizeof(word)));
	t9_next("hello", &c);
	assert(c.count && !strcmp(c.word[0], "how"));

	assert(!fw89_t9_add("goodbye"));
	first("4663", false, "good");
	for (int i = 0; i < 150; i++) {
		char generated[] = {'z', 'a' + i / 26, 'a' + i % 26, 0};
		t9_learn("", generated);
	}
	assert(fw89_t9_word(127, word, sizeof(word)) && !strcmp(word, "goodbye"));
	assert(!fw89_t9_word(128, word, sizeof(word)));
	assert(!fw89_t9_delete(NULL));

	struct mt m;
	mt_init(&m, "!", MT_RU, 7, false);
	mt_home(&m);
	assert(mt_replace_word(&m, 0, "при"));
	assert(mt_replace_word(&m, 3, "привет"));
	assert(!mt_replace_word(&m, 6, "приветы"));
	assert(!strcmp(m.text, "Привет!") && m.cur == 6 && m.len == 7);
	assert(mt_replace_word(&m, 6, ""));
	assert(!strcmp(m.text, "!") && !m.cur && m.len == 1);
	return 0;
}
