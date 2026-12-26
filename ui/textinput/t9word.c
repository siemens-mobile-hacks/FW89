/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <text/text.h>

#include "ui/t9word.h"

bool t9w_blank(const struct t9_word *w) {
	return w->open && w->choice >= w->c.count;
}

static bool show(struct t9_word *w, struct mt *m) {
	char blank[T9_LENGTH + 1];
	unsigned n = (unsigned)strlen(w->keys);
	memset(blank, '_', n);
	blank[n] = 0;
	const char *text = t9w_blank(w) ? blank : w->c.word[w->choice];
	if (!mt_replace_word(m, w->shown, text, w->capitals))
		return false;
	w->shown = n;
	return true;
}

static void offer(struct t9_choices *c, const char *base, const char *mark, const char *end) {
	char word[T9_BYTES];
	if (c->count == T9_CHOICES || strlen(base) + strlen(mark) + strlen(end) >= sizeof(word))
		return;
	strcpy(word, base);
	strcat(word, mark);
	strcat(word, end);
	strcpy(c->word[c->count++], word);
	c->exact = c->count;
}

/* The word with a mark: "good." first, then what follows an apostrophe, a stop or a hyphen. */
static void lookup_marked(struct t9_word *w, bool ru, const char *rest) {
	static const char *const endings[][2] = {{"7", "s"}, {"8", "t"}, {"6", "m"}, {"3", "d"},
	        {"55", "ll"}, {"73", "re"}, {"83", "ve"}};
	w->c.count = w->c.exact = 0;
	if (!*rest) {
		offer(&w->c, w->base, ".", "");
		if (!ru)
			offer(&w->c, w->base, "'", "");
		offer(&w->c, w->base, "-", "");
		return;
	}
	if (!ru && *w->base)
		for (unsigned i = 0; i < sizeof(endings) / sizeof(endings[0]); i++)
			if (!strcmp(rest, endings[i][0]))
				offer(&w->c, w->base, "'", endings[i][1]);
	struct t9_choices found;
	t9_lookup(rest, ru, &found);
	for (unsigned i = 0; i < found.count && i < T9_CHOICES / 2; i++)
		offer(&w->c, w->base, ".", found.word[i]);
	for (unsigned i = 0; i < found.count && *w->base; i++)
		offer(&w->c, w->base, "-", found.word[i]);
}

static void lookup(struct t9_word *w, const struct mt *m) {
	const char *mark = strchr(w->keys, '0');
	if (mark)
		lookup_marked(w, m->lang == MT_RU, mark + 1);
	else
		t9_lookup(w->keys, m->lang == MT_RU, &w->c);
	w->choice = 0;
}

void t9w_forget(struct t9_word *w) {
	w->open = w->added = false;
	w->keys[0] = 0;
	w->capitals = 0;
	w->shown = w->choice = 0;
}

static bool apostrophe(uint32_t c) {
	return c == '\'' || c == 0x2019;
}

static bool letter(uint32_t c) {
	return mt_wordy(c) && !(c >= '0' && c <= '9');
}

/* The letters and apostrophes before last in small letters; "" if they are no word. */
static void word_before(const struct mt *m, unsigned last, char out[T9_BYTES]) {
	unsigned first = last, letters = 0;
	while (first && (letter(mt_char(m, first - 1)) || apostrophe(mt_char(m, first - 1))))
		first--;
	while (first < last && apostrophe(mt_char(m, first)))
		first++;
	out[0] = 0;
	if (first == last || last - first > T9_LENGTH || (first && mt_wordy(mt_char(m, first - 1))))
		return;
	char plain[T9_BYTES], lower[T9_BYTES];
	size_t bytes = 0;
	for (unsigned i = first; i < last; i++) {
		if (apostrophe(mt_char(m, i)))
			continue;
		letters++;
		bytes += tx_utf8_encode(mt_char(m, i), plain + bytes);
	}
	plain[bytes] = 0;
	if (!t9_normalize(plain, lower) || strlen(lower) + (last - first - letters) >= T9_BYTES)
		return;
	const char *next = lower;
	bytes = 0;
	for (unsigned i = first; i < last; i++) {
		uint32_t c = apostrophe(mt_char(m, i)) ? '\'' : tx_utf8_next(&next);
		bytes += tx_utf8_encode(c, out + bytes);
	}
	out[bytes] = 0;
}

void t9w_before(const struct mt *m, unsigned at, char before[T9_BYTES]) {
	unsigned last = at;
	while (last && mt_blank(mt_char(m, last - 1)))
		last--;
	uint32_t c = last ? mt_char(m, last - 1) : '.';
	if (last && last == at) { /* no blank: nothing starts here */
		strcpy(before, "*");
		return;
	}
	if (c == '.' || c == '!' || c == '?' || c == ':' || c == 0x2026) {
		strcpy(before, ".");
		return;
	}
	word_before(m, last, before);
	if (!*before)
		strcpy(before, c == ',' || c == ';' ? "," : "*");
}

void t9w_close(struct t9_word *w, struct mt *m, bool learn) {
	if (!w->open)
		return;
	char word[T9_BYTES] = "", before[T9_BYTES];
	t9w_before(m, m->cur - w->shown, before);
	/* The mark that ends a word isn't part of it. */
	bool mark = w->keys[strlen(w->keys) - 1] == '0';
	if (t9w_blank(w)) {
		mt_replace_word(m, w->shown, "", 0);
		mt_recase(m, false);
	} else if (!t9_normalize(mark ? w->base : w->c.word[w->choice], word)) {
		word[0] = 0;
	}
	t9w_forget(w);
	if (*word && learn && w->learn)
		t9_learn(before, word);
}

static void take_back(struct t9_word *w, struct mt *m) {
	size_t n = strlen(w->keys) - 1;
	bool mark = w->keys[n] == '0';
	w->keys[n] = 0;
	w->capitals &= (1u << n) - 1;
	w->added = false;
	if (!n) {
		mt_replace_word(m, w->shown, "", 0);
		t9w_forget(w);
		mt_recase(m, false);
		return;
	}
	lookup(w, m);
	for (unsigned i = 0; mark && i < w->c.count; i++)
		if (!strcmp(w->c.word[i], w->base))
			w->choice = i;
	show(w, m);
}

bool t9w_clear(struct t9_word *w, struct mt *m) {
	if (!w->open)
		return false;
	take_back(w, m);
	return true;
}

void t9w_digit(struct t9_word *w, struct mt *m, int digit, uint32_t now_ms, uint32_t commit_ms) {
	if (!w->open && digit == 0 && m->pend == 0) {
		mt_digit(m, 0, now_ms, commit_ms);
		return;
	}
	mt_commit(m);
	size_t n = strlen(w->keys);
	if (digit == 0 && w->open) {
		if (w->keys[n - 1] == '0' && (int32_t)(now_ms - w->mark_until) < 0) {
			take_back(w, m);
			t9w_close(w, m, true);
			mt_digit(m, 0, now_ms, commit_ms);
			mt_digit(m, 0, now_ms, commit_ms);
			return;
		}
		if (t9w_blank(w) || strchr(w->keys, '0'))
			t9w_close(w, m, true);
	}
	w->added = false;
	if (w->open && (n == T9_LENGTH || (digit && !w->c.count)))
		return;
	if (!w->open) {
		t9w_forget(w);
		w->base[0] = 0;
		w->c.count = 0;
		n = 0;
	}
	if (digit == 0) {
		if (w->open)
			strcpy(w->base, w->c.word[w->choice]);
		w->mark_until = now_ms + commit_ms;
	}
	w->before = w->choice;
	w->open = w->added = true;
	w->keys[n] = (char)('0' + digit);
	w->keys[n + 1] = 0;
	if (digit && (m->mode == MT_UPPER || m->mode == MT_ONCE))
		w->capitals |= 1u << n;
	lookup(w, m);
	if (!show(w, m)) { /* no room for it */
		w->keys[n] = 0;
		w->capitals &= (1u << n) - 1;
		w->added = false;
		if (n) {
			lookup(w, m);
			w->choice = w->before;
		} else {
			t9w_forget(w);
		}
		return;
	}
	mt_recase(m, digit == 0);
}

void t9w_hold_digit(struct t9_word *w, struct mt *m, int digit) {
	if (m->pend == digit) {
		mt_hold_digit(m, digit);
		return;
	}
	if (w->open && w->added && w->keys[strlen(w->keys) - 1] == '0' + digit) {
		unsigned before = w->before;
		take_back(w, m);
		if (w->open && before <= w->c.count) {
			w->choice = before;
			show(w, m);
		}
	}
	t9w_close(w, m, true);
	mt_insert(m, (char[]){(char)('0' + digit), 0});
}

void t9w_next(struct t9_word *w, struct mt *m) {
	if (!w->open)
		return;
	w->added = false;
	w->choice = (w->choice + 1) % (w->c.count + 1);
	show(w, m);
}

void t9w_unblank(struct t9_word *w, struct mt *m) {
	if (!t9w_blank(w))
		return;
	if (!w->c.count) {
		take_back(w, m);
	} else {
		w->choice = 0;
		show(w, m);
	}
}

static bool edge(uint32_t c) {
	return !c || (c < 0x80 && strchr(" \n\r\t.,?!:;()", (int)c));
}

/* Opens the word [first, last) again if the dictionary has it. */
static bool reopen(struct t9_word *w, struct mt *m, unsigned first, unsigned last) {
	if (first >= last || last - first > T9_LENGTH)
		return false;
	char word[T9_BYTES], keys[T9_LENGTH + 1];
	size_t bytes = 0;
	uint32_t capitals = 0;
	unsigned n = 0;
	for (unsigned i = first; i < last; i++, n++) {
		uint32_t c = mt_char(m, i);
		int key = mt_key(m->lang, c);
		if (key < 0 || bytes + 2 >= sizeof(word))
			return false;
		capitals |= (uint32_t)mt_is_upper(c) << n;
		keys[n] = (char)('0' + key);
		bytes += tx_utf8_encode(c, word + bytes);
	}
	word[bytes] = keys[n] = 0;
	char lower[T9_BYTES];
	struct t9_choices found;
	if (!t9_normalize(word, lower))
		return false;
	t9_lookup(keys, m->lang == MT_RU, &found);
	for (unsigned i = 0; i < found.exact; i++) {
		if (strcmp(found.word[i], lower))
			continue;
		t9w_forget(w);
		w->c = found;
		strcpy(w->keys, keys);
		w->base[0] = 0;
		w->capitals = capitals;
		w->choice = i;
		w->shown = n;
		w->open = true;
		m->cur = last;
		return true;
	}
	return false;
}

void t9w_left(struct t9_word *w, struct mt *m) {
	if (w->open) {
		bool blank = t9w_blank(w);
		unsigned start = m->cur - w->shown;
		t9w_close(w, m, false);
		m->cur = start;
		if (blank)
			mt_left(m);
		return;
	}
	mt_left(m);
	t9w_forget(w);
	unsigned first = m->cur;
	if (!edge(mt_char(m, m->cur)))
		return;
	while (first && !edge(mt_char(m, first - 1)))
		first--;
	reopen(w, m, first, m->cur);
}

void t9w_right(struct t9_word *w, struct mt *m) {
	if (w->open) {
		t9w_close(w, m, false);
		return;
	}
	mt_commit(m);
	t9w_forget(w);
	unsigned last = m->cur;
	if (!m->cur || edge(mt_char(m, m->cur - 1)))
		while (last < m->len && !edge(mt_char(m, last)))
			last++;
	if (!reopen(w, m, m->cur, last))
		mt_right(m);
}
