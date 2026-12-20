/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <text/text.h>

#include "ui/multitap.h"

/* doc/ui/README.md, "Letters": the EL71 stock's cycles, each key's digit in its cycle. */
static const char *const letters[MT_LANG_COUNT][10] = {
        [MT_EN] = {".,?!'\"0+-()@/:_", " 1", "abc2äàæåç", "def3éè", "ghi4ì", "jkl5", "mno6öøòñ",
                "pqrs7ß", "tuv8üù", "wxyz9"},
        [MT_RU] = {".,?!'\"0+-()@/:_", " 1", "абвг2abc", "деёжзє3def", "ийкл4ghiї", "мно5jkl",
                "прс6mno", "туфх7pqrs", "цчшщъ8tuv", "ыьэюя9wxyz"},
};

/* The stock's special characters (without its currencies and Greek letters; doc/ui/README.md,
   "Symbols") in FW89's order: what an address needs first, whole rows of seven. */
const char *const mt_symbols[] = {"/", ":", "?", "*", "=", "+", "&", "%", "#", "@", "~", "_", "-", ".",
        ",", "!", "'", "\"", "(", ")", ";", "<", ">", "|", "\\", "^", "[", "]", "{", "}", "$", "€",
        "№", "«", "»"};
const unsigned mt_symbol_count = sizeof(mt_symbols) / sizeof(mt_symbols[0]);

uint32_t mt_upper(uint32_t c) {
	if (c >= 'a' && c <= 'z')
		return c - 32;
	if (c >= 0xE0 && c <= 0xFE && c != 0xF7)
		return c - 32;
	if (c == 0xFF)
		return 0x178;
	if (c >= 0x430 && c <= 0x44F)
		return c - 32;
	if (c >= 0x450 && c <= 0x45F)
		return c - 80;
	return c;
}

static bool fat_forbidden(uint32_t c) {
	return c < 0x20 || (c < 0x80 && strchr("\\/:*?\"<>|", (int)c));
}

bool mt_symbol_allowed(const struct mt *m, const char *sym) {
	if (!m->fat)
		return true;
	for (const char *p = sym; *p;)
		if (fat_forbidden(tx_utf8_next(&p)))
			return false;
	return true;
}

size_t mt_offset(const struct mt *m, unsigned n) {
	const char *p = m->text;
	for (unsigned i = 0; i < n && *p; i++)
		tx_utf8_next(&p);
	return (size_t)(p - m->text);
}

/* The n-th character of a UTF-8 string. */
static uint32_t nth(const char *s, unsigned n) {
	uint32_t c = 0;
	for (unsigned i = 0; i <= n && *s; i++)
		c = tx_utf8_next(&s);
	return c;
}

/* A wider letter in a cycle may not fit. Replace the pending letter only on success. */
static bool put_cp(struct mt *m, uint32_t c, bool replace) {
	char enc[4];
	size_t n = tx_utf8_encode(c, enc);
	size_t at = mt_offset(m, m->cur), used = strlen(m->text);

	size_t start = replace ? mt_offset(m, m->cur - 1) : at;
	if ((!replace && m->len >= m->max) || used - (at - start) + n >= sizeof(m->text) ||
	        (m->fat && fat_forbidden(c)))
		return false;
	memmove(m->text + start + n, m->text + at, used - at + 1);
	memcpy(m->text + start, enc, n);
	if (!replace) {
		m->len++;
		m->cur++;
	}
	return true;
}

static void erase_before(struct mt *m) {
	size_t a = mt_offset(m, m->cur - 1), b = mt_offset(m, m->cur);
	memmove(m->text + a, m->text + b, strlen(m->text + b) + 1);
	m->len--;
	m->cur--;
}

void mt_init(struct mt *m, const char *text, enum mt_lang lang, unsigned max, bool fat) {
	memset(m, 0, sizeof(*m));
	tx_utf8_copy(m->text, sizeof(m->text), text);
	m->len = (unsigned)tx_utf8_length(m->text);
	m->cur = m->len;
	m->max = max;
	m->lang = (uint8_t)lang;
	m->fat = fat;
	m->pend = -1;
}

void mt_commit(struct mt *m) {
	m->pend = -1;
}

bool mt_tick(struct mt *m, uint32_t now_ms) {
	if (m->pend < 0 || (int32_t)(now_ms - m->until) < 0)
		return false;
	mt_commit(m);
	return true;
}

/* Sentence case: at the start, or after ". ", "! ", "? " (any run of spaces). */
static bool sentence_start(const struct mt *m) {
	unsigned i = m->cur;
	bool space = false;

	while (i > 0 && nth(m->text, i - 1) == ' ') {
		space = true;
		i--;
	}
	if (i == 0)
		return !space;
	uint32_t c = nth(m->text, i - 1);
	return space && (c == '.' || c == '!' || c == '?');
}

const char *mt_letters(const struct mt *m, int digit) {
	return letters[m->lang][digit];
}

bool mt_digit(struct mt *m, int digit, uint32_t now_ms, uint32_t commit_ms) {
	if (digit < 0 || digit > 9)
		return false;
	if (m->mode == MT_DIGITS) {
		mt_commit(m);
		return put_cp(m, (uint32_t)('0' + digit), false);
	}
	const char *set = letters[m->lang][digit];
	unsigned n = (unsigned)tx_utf8_length(set);
	if (m->pend == digit) {
		for (unsigned tries = 0; tries < n; tries++) {
			m->idx = (uint8_t)((m->idx + 1) % n);
			uint32_t c = nth(set, m->idx);
			if (m->up)
				c = mt_upper(c);
			if (put_cp(m, c, true))
				break;
		}
		m->until = now_ms + commit_ms;
		return true;
	}
	mt_commit(m);
	bool up = m->mode == MT_UPPER || (m->mode == MT_SENTENCE && sentence_start(m));
	uint32_t c = nth(set, 0);
	if (!put_cp(m, up ? mt_upper(c) : c, false))
		return false;
	m->pend = (int8_t)digit;
	m->idx = 0;
	m->up = up;
	m->until = now_ms + commit_ms;
	return true;
}

void mt_next_mode(struct mt *m) {
	mt_commit(m);
	if (m->mode == MT_DIGITS)
		m->mode = m->before_digits;
	else
		m->mode = (uint8_t)(m->mode == MT_UPPER ? MT_SENTENCE : m->mode + 1);
}

void mt_toggle_digits(struct mt *m) {
	mt_commit(m);
	if (m->mode == MT_DIGITS) {
		m->mode = m->before_digits;
	} else {
		m->before_digits = m->mode;
		m->mode = MT_DIGITS;
	}
}

void mt_next_lang(struct mt *m) {
	mt_commit(m);
	m->lang = (uint8_t)((m->lang + 1) % MT_LANG_COUNT);
	m->mode = MT_SENTENCE;
	m->before_digits = MT_SENTENCE;
}

bool mt_replace_word(struct mt *m, unsigned previous, const char *word) {
	if (previous > m->cur)
		return false;
	unsigned len = tx_utf8_length(word);
	size_t at = mt_offset(m, m->cur - previous), end = mt_offset(m, m->cur);
	size_t suffix = strlen(m->text + end);
	if (m->len - previous + len > m->max || at + strlen(word) + suffix >= sizeof(m->text))
		return false;
	mt_commit(m);
	m->cur -= previous;
	bool first = m->mode == MT_SENTENCE && sentence_start(m);
	memmove(m->text + at + strlen(word), m->text + end, suffix + 1);
	/* RU/EN uppercase code points have the same encoded length. */
	while (*word) {
		uint32_t cp = tx_utf8_next(&word);
		if (first || m->mode == MT_UPPER)
			cp = mt_upper(cp);
		at += tx_utf8_encode(cp, m->text + at);
		first = false;
	}
	m->cur += len;
	m->len = m->len - previous + len;
	return true;
}

bool mt_insert(struct mt *m, const char *s) {
	mt_commit(m);
	unsigned len = m->len;
	size_t used = strlen(m->text);
	for (const char *p = s; *p;) {
		char enc[4];
		uint32_t c = tx_utf8_next(&p);
		used += tx_utf8_encode(c, enc);
		if (++len > m->max || used >= sizeof(m->text) || (m->fat && fat_forbidden(c)))
			return false;
	}
	for (const char *p = s; *p;)
		put_cp(m, tx_utf8_next(&p), false);
	return true;
}

bool mt_erase(struct mt *m) {
	mt_commit(m);
	if (m->cur == 0)
		return false;
	erase_before(m);
	return true;
}

void mt_left(struct mt *m) {
	mt_commit(m);
	if (m->cur > 0)
		m->cur--;
}

void mt_right(struct mt *m) {
	mt_commit(m);
	if (m->cur < m->len)
		m->cur++;
}

void mt_home(struct mt *m) {
	mt_commit(m);
	m->cur = 0;
}

void mt_end(struct mt *m) {
	mt_commit(m);
	m->cur = m->len;
}

const char *mt_mode_label(const struct mt *m) {
	static const char *const labels[MT_LANG_COUNT][MT_MODE_COUNT] = {
	        [MT_EN] = {"Abc", "abc", "ABC", "123"},
	        [MT_RU] = {"Абв", "абв", "АБВ", "123"},
	};
	return labels[m->lang][m->mode];
}

const char *mt_lang_label(enum mt_lang lang) {
	static const char *const labels[MT_LANG_COUNT] = {[MT_EN] = "EN", [MT_RU] = "RU"};
	return labels[lang];
}

bool mt_replace_range(struct mt *m, unsigned first, unsigned last, const char *text) {
	if (first > last || last > m->len || m->fat)
		return false;
	size_t start = mt_offset(m, first), end = mt_offset(m, last);
	size_t bytes = strlen(text), chars = tx_utf8_length(text);
	if (strlen(m->text) - (end - start) + bytes >= sizeof(m->text) ||
	        m->len - (last - first) + chars > m->max)
		return false;
	mt_commit(m);
	memmove(m->text + start + bytes, m->text + end, strlen(m->text + end) + 1);
	memcpy(m->text + start, text, bytes);
	m->len = m->len - (last - first) + chars;
	m->cur = first + chars;
	return true;
}
