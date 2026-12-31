/* SPDX-License-Identifier: MIT */
#include <string.h>

#include <text/text.h>

#include "ui/multitap.h"

/* doc/ui/README.md, "Letters": the EL71 stock's cycles, each key's digit in its cycle. */
static const char *const letters[MT_LANG_COUNT][10] = {
        [MT_EN] = {".,?!'\"0+-()@/:_", " \n1", "abc2äàæåç", "def3éè", "ghi4ì", "jkl5", "mno6öøòñ",
                "pqrs7ß", "tuv8üù", "wxyz9"},
        [MT_RU] = {".,?!'\"0+-()@/:_", " \n1", "абвг2abc", "деёжзє3def", "ийкл4ghiї", "мно5jkl",
                "прс6mno", "туфх7pqrs", "цчшщъ8tuv", "ыьэюя9wxyz"},
};

/* The stocks' symbol tables in their order (EL71 v45, S75 v40), then what FW89 adds. */
static const char *const symbols_240[] = {"\n", "_", "!", "?", "@", ",", "'", "\"", "¤", /**/
        "(", ")", ";", ":", ".", "-", "+", "&", "%",                                     /**/
        "*", "=", "<", ">", "/", "€", "£", "$", "¥",                                     /**/
        "[", "]", "{", "}", "\\", "~", "^", "¿", "¡",                                    /**/
        "§", "#", "|", "Γ", "Δ", "Θ", "Λ", "Ξ", "Π",                                     /**/
        "Σ", "Φ", "Ψ", "Ω", "", "", "", "", "",                                          /**/
        "№", "«", "»"};
static const char *const symbols_132[] = {"\n", "¿", "¡", "_", ";", ".", ",", "?", /**/
        "!", "+", "-", "\"", "'", ":", "*", "/",                                   /**/
        "(", ")", "¤", "¥", "$", "£", "€", "@",                                    /**/
        "\\", "&", "#", "[", "]", "{", "}", "%",                                   /**/
        "~", "<", "=", ">", "|", "^", "§", "Γ",                                    /**/
        "Δ", "Θ", "Λ", "Ξ", "Π", "Σ", "Φ", "Ψ",                                    /**/
        "Ω", "", "", "", "", "", "", "",                                           /**/
        "№", "«", "»"};
const struct mt_symbol_table mt_symbols_240 = {
        symbols_240, sizeof(symbols_240) / sizeof(symbols_240[0]), 9, 13};
const struct mt_symbol_table mt_symbols_132 = {
        symbols_132, sizeof(symbols_132) / sizeof(symbols_132[0]), 8, 14};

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

bool mt_is_upper(uint32_t c) {
	return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || c == 0x178 ||
	       (c >= 0x400 && c <= 0x42F);
}

int mt_key(enum mt_lang lang, uint32_t c) {
	for (int d = 2; d <= 9; d++)
		for (const char *p = letters[lang][d]; *p && *p != '0' + d;) {
			uint32_t letter = tx_utf8_next(&p);
			if (letter == c || mt_upper(letter) == c)
				return d;
		}
	return -1;
}

static bool cased(uint32_t c) {
	return mt_is_upper(c) || mt_upper(c) != c;
}

static bool refused(const struct mt *m, uint32_t c) {
	if (c == '\n' && !m->multiline)
		return true;
	if (m->phone)
		return c >= 0x80 || !c || !strchr(m->tones ? "0123456789+*#pw" : "0123456789+*#", (int)c);
	return m->fat && (c < 0x20 || (c < 0x80 && strchr("\\/:*?\"<>|", (int)c)));
}

bool mt_symbol_allowed(const struct mt *m, const char *sym) {
	for (const char *p = sym; *p;)
		if (refused(m, tx_utf8_next(&p)))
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

uint32_t mt_char(const struct mt *m, unsigned n) {
	return n < m->len ? nth(m->text, n) : 0;
}

/* A wider letter in a cycle may not fit. Replace the pending letter only on success. */
static bool put_cp(struct mt *m, uint32_t c, bool replace) {
	char enc[4];
	size_t n = tx_utf8_encode(c, enc);
	size_t at = mt_offset(m, m->cur), used = strlen(m->text);

	size_t start = replace ? mt_offset(m, m->cur - 1) : at;
	if ((!replace && m->len >= m->max) || used - (at - start) + n >= sizeof(m->text) ||
	        refused(m, c))
		return false;
	memmove(m->text + start + n, m->text + at, used - at + 1);
	memcpy(m->text + start, enc, n);
	if (!replace) {
		m->len++;
		m->cur++;
	}
	return true;
}

static bool erase_to(struct mt *m, unsigned first) {
	if (first >= m->cur)
		return false;
	size_t a = mt_offset(m, first), b = mt_offset(m, m->cur);
	memmove(m->text + a, m->text + b, strlen(m->text + b) + 1);
	m->len -= m->cur - first;
	m->cur = first;
	mt_recase(m, false);
	return true;
}

void mt_init(struct mt *m, const char *text, enum mt_lang lang, unsigned max, bool fat) {
	memset(m, 0, sizeof(*m));
	tx_utf8_copy(m->text, sizeof(m->text), text);
	m->len = (unsigned)tx_utf8_length(m->text);
	m->cur = m->len;
	m->max = max;
	m->lang = (uint8_t)lang;
	m->fat = fat;
	m->autocase = true;
	m->pend = -1;
	mt_recase(m, false);
}

void mt_commit(struct mt *m) {
	if (m->pend < 0)
		return;
	m->pend = -1;
	mt_recase(m, !cased(mt_char(m, m->cur - 1)));
}

bool mt_tick(struct mt *m, uint32_t now_ms) {
	if (m->pend < 0 || (int32_t)(now_ms - m->until) < 0)
		return false;
	mt_commit(m);
	return true;
}

bool mt_wordy(uint32_t c) {
	return cased(c) || (c >= '0' && c <= '9');
}

bool mt_blank(uint32_t c) {
	return c == ' ' || c == '\n' || c == '\r';
}

/* At the start, after blanks alone, after a stop (. ! ? :) and a blank, or after an inverted mark.
 */
static bool sentence_start(const struct mt *m) {
	unsigned i = m->cur;
	while (i > 0 && mt_blank(mt_char(m, i - 1)))
		i--;
	if (i == 0)
		return true;
	uint32_t c = mt_char(m, i - 1);
	if (i == m->cur)
		return c == 0xBF || c == 0xA1;
	return c == '.' || c == '!' || c == '?' || c == ':';
}

/* At the start and after the stock's word separators (doc/ui/stock-t9.md, "Case"). */
static bool word_begins(const struct mt *m) {
	uint32_t c = m->cur ? mt_char(m, m->cur - 1) : ' ';
	return mt_blank(c) || (c > ' ' && c <= '/' && c != '\'') || (c >= ':' && c <= '?');
}

void mt_recase(struct mt *m, bool keep) {
	if ((m->mode != MT_LOWER && m->mode != MT_ONCE) || (keep && m->mode == MT_ONCE && m->manual))
		return;
	m->mode = m->autocase && (m->names ? word_begins(m) : sentence_start(m)) ? MT_ONCE : MT_LOWER;
	m->manual = false;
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
	bool up = m->mode == MT_UPPER || m->mode == MT_ONCE;
	uint32_t c = nth(set, 0);
	if (!put_cp(m, up ? mt_upper(c) : c, false))
		return false;
	m->pend = (int8_t)digit;
	m->idx = 0;
	m->up = up;
	m->until = now_ms + commit_ms;
	return true;
}

void mt_hold_digit(struct mt *m, int digit) {
	if (m->pend != digit || !put_cp(m, (uint32_t)('0' + digit), true))
		return;
	mt_commit(m);
}

void mt_hold_zero(struct mt *m) {
	if (!m->phone || !m->cur || mt_char(m, m->cur - 1) != '0')
		return;
	if (m->cur == 1)
		put_cp(m, '+', true);
	else if (m->tones)
		put_cp(m, 'p', true);
}

void mt_set_mode(struct mt *m, enum mt_mode mode) {
	mt_commit(m);
	m->mode = (uint8_t)mode;
	m->manual = mode == MT_ONCE;
}

void mt_next_mode(struct mt *m, bool t9_available) {
	mt_commit(m);
	if (!m->cycling)
		m->other = false;
	m->cycling = true;
	switch (m->mode) {
		case MT_LOWER:
			mt_set_mode(m, m->cur && mt_is_upper(mt_char(m, m->cur - 1)) ? MT_UPPER : MT_ONCE);
			break;
		case MT_ONCE:
			if (t9_available && !m->other) {
				m->t9 = !m->t9;
				m->other = true;
				mt_set_mode(m, MT_LOWER);
			} else {
				mt_set_mode(m, MT_DIGITS);
			}
			break;
		default: /* ABC and 123 */
			m->other = m->mode == MT_UPPER && m->t9;
			m->t9 = false;
			mt_set_mode(m, MT_LOWER);
			break;
	}
}

void mt_set_lang(struct mt *m, enum mt_lang lang) {
	mt_commit(m);
	m->lang = (uint8_t)lang;
}

bool mt_replace_word(struct mt *m, unsigned previous, const char *word, uint32_t capitals) {
	if (previous > m->cur)
		return false;
	unsigned len = tx_utf8_length(word);
	size_t at = mt_offset(m, m->cur - previous), end = mt_offset(m, m->cur);
	size_t suffix = strlen(m->text + end);
	if (m->len - previous + len > m->max || at + strlen(word) + suffix >= sizeof(m->text))
		return false;
	mt_commit(m);
	m->cur -= previous;
	memmove(m->text + at + strlen(word), m->text + end, suffix + 1);
	/* RU/EN uppercase code points have the same encoded length. */
	while (*word) {
		uint32_t cp = tx_utf8_next(&word);
		if (capitals & 1)
			cp = mt_upper(cp);
		capitals >>= 1;
		at += tx_utf8_encode(cp, m->text + at);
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
		if (++len > m->max || used >= sizeof(m->text) || refused(m, c))
			return false;
	}
	for (const char *p = s; *p;)
		put_cp(m, tx_utf8_next(&p), false);
	if (*s)
		mt_recase(m, !cased(mt_char(m, m->cur - 1)));
	return true;
}

bool mt_erase(struct mt *m) {
	mt_commit(m);
	return m->cur && erase_to(m, m->cur - 1);
}

/* Before the blank that starts the word, as the stock's previous-word search. */
static unsigned word_start(const struct mt *m) {
	unsigned i = m->cur;
	if (i)
		i--;
	while (i > 0 && !mt_blank(mt_char(m, i)))
		i--;
	return i;
}

void mt_word_left(struct mt *m) {
	mt_commit(m);
	m->cur = word_start(m);
}

void mt_word_right(struct mt *m) {
	mt_commit(m);
	while (m->cur < m->len && !mt_blank(mt_char(m, m->cur)))
		m->cur++;
	if (m->cur < m->len)
		m->cur++;
}

bool mt_erase_word(struct mt *m) {
	mt_commit(m);
	return erase_to(m, word_start(m));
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
	mt_recase(m, false);
	return true;
}

bool mt_space_at(struct mt *m, unsigned at, bool on) {
	unsigned cur = m->cur;
	uint8_t mode = m->mode;
	int8_t pend = m->pend;
	bool manual = m->manual;
	if (at >= cur || !mt_replace_range(m, at, at + !on, on ? " " : ""))
		return false;
	m->cur = on ? cur + 1 : cur - 1;
	m->mode = mode;
	m->pend = pend;
	m->manual = manual;
	return true;
}
