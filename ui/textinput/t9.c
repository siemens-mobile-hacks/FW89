/* SPDX-License-Identifier: MIT */
/* 7cmOS sdk/src/sms_input.c, adapted for FW89's Siemens keypad and flash storage. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <platform/paths.h>
#include <safefile/safefile.h>
#include <text/text.h>

#include "ui/t9.h"

#include "t9_index.inc"

#ifndef T9_DIR
#define T9_DIR FW89_VAR_SETTINGS
#endif
#define HISTORY  T9_DIR "/t9-v1"
#define CAPACITY 128

/* Most recent first. Empty prev denotes a single word. */
struct entry {
	char word[T9_BYTES], prev[T9_BYTES];
	uint16_t hits;
	uint8_t manual;
};
struct history {
	struct entry words[CAPACITY], pairs[CAPACITY];
};
/* File header followed by the occupied words, then the occupied pairs. */
struct counts {
	uint16_t words, pairs;
};
static struct history *book;
static bool dirty;

bool t9_normalize(const char *text, char out[T9_BYTES]) {
	unsigned n = 0, bytes = 0;
	bool ru = false;
	while (text && *text) {
		uint32_t cp = tx_utf8_next(&text);
		if (cp == 0x401)
			cp = 0x451;
		if ((cp >= 'A' && cp <= 'Z') || (cp >= 0x410 && cp <= 0x42f))
			cp += 32;
		bool cyr = (cp >= 0x430 && cp <= 0x44f) || cp == 0x451;
		if (n == T9_LENGTH || (!cyr && (cp < 'a' || cp > 'z')) || (n && ru != cyr))
			return false;
		ru = cyr;
		bytes += tx_utf8_encode(cp, out + bytes);
		n++;
	}
	out[bytes] = 0;
	return n > 0;
}

static void offer(struct t9_choices *out, const char *word, size_t bytes, bool exact) {
	unsigned i;
	for (i = 0; i < out->count; i++)
		if (!strncmp(out->word[i], word, bytes) && !out->word[i][bytes])
			break;
	if (i < out->exact || (!exact && (i < out->count || i == T9_CHOICES)) ||
	        out->exact == T9_CHOICES)
		return;
	if (i == out->count && out->count < T9_CHOICES)
		out->count++;
	if (exact) {
		if (i == T9_CHOICES)
			i--;
		if (i > out->exact)
			memmove(out->word[out->exact + 1], out->word[out->exact], (i - out->exact) * T9_BYTES);
		i = out->exact++;
	}
	memcpy(out->word[i], word, bytes);
	out->word[i][bytes] = 0;
}

static bool header(int fd, struct counts *n) {
	struct stat st;
	return read(fd, n, sizeof(*n)) == sizeof(*n) && n->words <= CAPACITY && n->pairs <= CAPACITY &&
	       !fstat(fd, &st) &&
	       st.st_size == (off_t)(sizeof(*n) + (n->words + n->pairs) * sizeof(struct entry));
}

static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct counts n;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool ok = header(fd, &n);
	close(fd);
	return ok;
}

static bool valid(const char *s) {
	char lower[T9_BYTES];
	return memchr(s, 0, T9_BYTES) && t9_normalize(s, lower) && !strcmp(s, lower);
}

static bool russian(const char *s) {
	return (unsigned char)*s >= 128;
}

static bool load(void) {
	if (book)
		return true;
	book = calloc(1, sizeof(*book));
	if (!book)
		return false;
	int fd = safefile_open(HISTORY, complete, NULL);
	if (fd == -ENOENT)
		return true;
	if (fd < 0)
		goto fail;
	struct counts n;
	bool ok = header(fd, &n) &&
	          read(fd, book->words, n.words * sizeof(struct entry)) ==
	                  (ssize_t)(n.words * sizeof(struct entry)) &&
	          read(fd, book->pairs, n.pairs * sizeof(struct entry)) ==
	                  (ssize_t)(n.pairs * sizeof(struct entry));
	close(fd);
	if (!ok)
		goto fail;
	for (unsigned i = 0; i < n.words; i++) {
		struct entry *w = &book->words[i];
		if (!w->hits || !valid(w->word) || *w->prev)
			goto fail;
	}
	for (unsigned i = 0; i < n.pairs; i++) {
		struct entry *p = &book->pairs[i];
		if (!p->hits || !valid(p->word) || !valid(p->prev) || russian(p->word) != russian(p->prev))
			goto fail;
	}
	return true;
fail:
	free(book);
	book = NULL;
	return false;
}

int t9_flush(void) {
	if (!dirty)
		return 0;
	int ret = safefile_mkdirs(T9_DIR);
	if (ret)
		return ret;
	struct counts n = {0};
	while (n.words < CAPACITY && book->words[n.words].hits)
		n.words++;
	while (n.pairs < CAPACITY && book->pairs[n.pairs].hits)
		n.pairs++;
	struct safefile f;
	ret = safefile_begin(&f, HISTORY);
	if (ret)
		return ret;
	safefile_write(&f, &n, sizeof(n));
	if (n.words)
		safefile_write(&f, book->words, n.words * sizeof(struct entry));
	if (n.pairs)
		safefile_write(&f, book->pairs, n.pairs * sizeof(struct entry));
	ret = safefile_commit(&f);
	if (!ret)
		dirty = false;
	return ret;
}

static bool remember(struct entry *list, const char *prev, const char *word, bool manual) {
	unsigned i = 0;
	struct entry item = {0};
	while (i < CAPACITY && list[i].hits) {
		if (!strcmp(word, list[i].word) && !strcmp(prev, list[i].prev)) {
			item = list[i];
			break;
		}
		i++;
	}
	if (i == CAPACITY) {
		while (i && list[i - 1].manual)
			i--;
		if (!i)
			return false;
		i--;
	}
	strcpy(item.word, word);
	strcpy(item.prev, prev);
	if (item.hits < UINT16_MAX)
		item.hits++;
	item.manual |= manual;
	memmove(list + 1, list, i * sizeof(item));
	list[0] = item;
	dirty = true;
	return true;
}

void t9_learn(const char *prev, const char *word) {
	if (!valid(word) || !load())
		return;
	if (tx_utf8_length(word) >= 2)
		remember(book->words, "", word, false);
	if (*prev && valid(prev) && russian(word) == russian(prev))
		remember(book->pairs, prev, word, false);
}

bool fw89_t9_word(unsigned index, char *word, size_t capacity) {
	if (index >= CAPACITY || !load() || !book->words[index].hits ||
	        capacity <= strlen(book->words[index].word))
		return false;
	strcpy(word, book->words[index].word);
	return true;
}

int fw89_t9_add(const char *word) {
	char lower[T9_BYTES];
	if (!t9_normalize(word, lower) || tx_utf8_length(lower) < 2)
		return -EINVAL;
	if (!load())
		return -EIO;
	if (!remember(book->words, "", lower, true))
		return -ENOSPC;
	return t9_flush();
}

static void remove_word(struct entry *list, const char *word) {
	unsigned n = 0;
	for (unsigned i = 0; i < CAPACITY && list[i].hits; i++)
		if (strcmp(word, list[i].word) && strcmp(word, list[i].prev))
			list[n++] = list[i];
	memset(list + n, 0, (CAPACITY - n) * sizeof(*list));
}

int fw89_t9_delete(const char *word) {
	if (!word) {
		/* A full clear must work even if the previous file is damaged. */
		if (!book)
			book = malloc(sizeof(*book));
		if (!book)
			return -ENOMEM;
		memset(book, 0, sizeof(*book));
	} else {
		char lower[T9_BYTES];
		if (!t9_normalize(word, lower))
			return -EINVAL;
		if (!load())
			return -EIO;
		remove_word(book->words, lower);
		remove_word(book->pairs, lower);
	}
	dirty = true;
	return t9_flush();
}

/* The generator emits one byte per letter, including Russian а..я and ё. */
static uint32_t unpack(unsigned char c) {
	return c < 128 ? c : c == 160 ? 0x451 : c - 128 + 0x430;
}

static char digit(uint32_t cp) {
	if (cp == 0x451)
		return siemens_digits[32];
	return cp >= 0x430 ? siemens_digits[cp - 0x430] : latin_digits[cp - 'a'];
}

static bool matches(const char *s, const char *digits, size_t n) {
	for (size_t i = 0; i < n; i++)
		if (digit(unpack(s[i])) != digits[i])
			return false;
	return true;
}

static void personal(struct t9_choices *out, const char *prev, const char *digits, bool ru) {
	if (!load())
		return;
	const struct entry *list = prev ? book->pairs : book->words;
	const struct entry *ranked[CAPACITY];
	unsigned count = 0;
	for (unsigned i = 0; i < CAPACITY && list[i].hits; i++) {
		const struct entry *e = list + i;
		if (prev) {
			if (strcmp(e->prev, prev))
				continue;
		} else {
			if (ru != russian(e->word))
				continue;
			const char *p = e->word, *d = digits;
			while (*p && *d && digit(tx_utf8_next(&p)) == *d)
				d++;
			if (*d)
				continue;
		}
		unsigned j = count++;
		while (j && ranked[j - 1]->hits < e->hits) {
			ranked[j] = ranked[j - 1];
			j--;
		}
		ranked[j] = e;
	}
	for (unsigned i = 0; i < count; i++) {
		const char *w = ranked[i]->word;
		size_t bytes = prev ? strlen(w) : strlen(digits) * (ru ? 2 : 1);
		offer(out, w, bytes, !w[bytes]);
	}
}

void t9_next(const char *prev, struct t9_choices *out) {
	out->count = out->exact = 0;
	personal(out, prev, NULL, false);
	for (unsigned i = 0; i < sizeof(phrases) / sizeof(*phrases); i++)
		if (!strcmp(phrases[i].prev, prev))
			offer(out, phrases[i].next, strlen(phrases[i].next), true);
}

static void candidate(struct t9_choices *out, const char *s, size_t len, bool exact) {
	char word[T9_BYTES];
	size_t bytes = 0;
	for (size_t i = 0; i < len; i++)
		bytes += tx_utf8_encode(unpack(s[i]), word + bytes);
	offer(out, word, bytes, exact);
}

static void inflect(unsigned bucket, const char *digits, size_t len, struct t9_choices *out) {
	const uint16_t *start = ms_start, *ids = ms_words;
	for (unsigned i = start[bucket]; i < start[bucket + 1] && out->exact < T9_CHOICES; i++) {
		unsigned id = ids[i];
		const char *stem = stems + inflections[id].stem;
		size_t n = strlen(stem), common = n < len ? n : len;
		if (common > 4 && !matches(stem + 4, digits + 4, common - 4))
			continue;
		const char *tail = endings + inflections[id].endings;
		if (n >= len) {
			bool exact = n == len && (tail[0] == '-' || strstr(tail, " -"));
			candidate(out, stem, len, exact);
			continue;
		}
		size_t need = len - n;
		while (*tail && out->exact < T9_CHOICES) {
			size_t size = strcspn(tail, " ");
			if (*tail != '-' && size >= need && matches(tail, digits + n, len - n)) {
				char word[T9_BYTES];
				memcpy(word, stem, n);
				memcpy(word + n, tail, need);
				candidate(out, word, len, size == need);
			}
			tail += size;
			if (*tail)
				tail++;
		}
	}
}

void t9_lookup(const char *digits, bool ru, struct t9_choices *out) {
	out->count = out->exact = 0;
	size_t len = strlen(digits);
	if (!len || len > T9_LENGTH || strspn(digits, "23456789") != len)
		return;
	personal(out, NULL, digits, ru);
	const uint16_t *start = ru ? siemens_start : latin_start;
	const uint32_t *words = ru ? siemens_words : latin_words;
	unsigned bucket = 0;
	for (unsigned i = 0; i < len && i < 4; i++)
		bucket = bucket * 8 + digits[i] - '1';
	for (unsigned i = start[bucket]; i < start[bucket + 1] && out->exact < T9_CHOICES; i++) {
		const char *w = (ru ? ru_data : en_data) + words[i];
		if (strlen(w) < len || (out->count == T9_CHOICES && w[len]))
			continue;
		if (len <= 4 || matches(w + 4, digits + 4, len - 4))
			candidate(out, w, len, !w[len]);
	}
	if (ru)
		inflect(bucket, digits, len, out);
}
