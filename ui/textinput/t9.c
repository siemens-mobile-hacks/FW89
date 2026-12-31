/* SPDX-License-Identifier: MIT */
/* 7cmOS sdk/src/sms_input.c, adapted for FW89's Siemens keypad and flash storage. */
#include <fw89/system/t9.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/settings.h>
#include <platform/paths.h>
#include <safefile/safefile.h>
#include <text/text.h>

#include "ui/t9.h"

#include "t9_dictionary.h"

#ifdef FW89_T9_PACKAGES
#include <pthread.h>
#include <fw89/system/store.h>

/* A store write can start on another thread. Hold this lock only while
 * reading the dictionary, never across a store call or history I/O. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const struct t9_dictionary *dictionaries[2];
static void *addresses[2][2];
static bool legacy[2];

/* The alphabet is in keypad order. Its letters encode in at most two
 * bytes, and each key's bit field selects one of the letters on that key. */
static bool valid_dictionary(const struct t9_dictionary *dict, bool ru) {
	if (!dict || !dict->words.base || !dict->words.start || !dict->words.bits)
		return false;
	if (!dict->pairs.start || !dict->pairs.common || !dict->pairs.bits || !dict->pairs.words)
		return false;
	if (dict->forms.bits &&
	        (!dict->forms.base || !dict->forms.start || !dict->offsets || !dict->endings))
		return false;
	unsigned letters = ru ? 33 : 26, i = 0;
	for (unsigned key = 0; key < 8; key++) {
		unsigned start = i;
		while (i < letters && dict->digits[i] == (char)('2' + key)) {
			if (!dict->alphabet[i] || dict->alphabet[i] > 0x7ff)
				return false;
			i++;
		}
		unsigned width = dict->width[key];
		if (dict->base[key] != start || !width || width > 3 || i - start > (1u << width) ||
		        i - start <= (1u << (width - 1)))
			return false;
	}
	return i == letters && !dict->digits[i];
}

static void changed(bool ru, bool open) {
	pthread_mutex_lock(&lock);
	legacy[ru] = open && !addresses[ru][0];
	const struct t9_dictionary *dict = open ? addresses[ru][legacy[ru]] : NULL;
	dictionaries[ru] = valid_dictionary(dict, ru) ? dict : NULL;
	pthread_mutex_unlock(&lock);
}

static void english(bool open) {
	changed(false, open);
}

static void russian_words(bool open) {
	changed(true, open);
}

void t9_start(void) {
	static const char *const names[] = {"t9en_v3", "t9ru_v3"};
	static const struct fw89_store_pin pins[] = {
	        {.library = "t9en",
	                .names = names,
	                .count = 1,
	                .addrs = addresses[0],
	                .changed = english,
	                .fallback = "t9en_v2"},
	        {.library = "t9ru",
	                .names = names + 1,
	                .count = 1,
	                .addrs = addresses[1],
	                .fallback = "t9ru_v2",
	                .changed = russian_words},
	};
	fw89_store_pin(&pins[0]);
	fw89_store_pin(&pins[1]);
}

static const struct t9_dictionary *acquire(bool ru) {
	pthread_mutex_lock(&lock);
	return dictionaries[ru];
}

static void release(void) {
	pthread_mutex_unlock(&lock);
}
#else
/* Host tests and RAM boot have no apps area. */
#include "t9en.inc"
#include "t9ru.inc"
static const bool legacy[2];

static const struct t9_dictionary *acquire(bool ru) {
	return ru ? &t9ru_v3 : &t9en_v3;
}

static void release(void) {
}
#endif

bool t9_available(bool ru) {
	bool present = acquire(ru) != NULL;
	release();
	return present;
}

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

/* A damaged history is set aside for whoever wants to look, and learning starts over. */
static bool start_over(void) {
	memset(book, 0, sizeof(*book));
	if (rename(HISTORY, HISTORY ".damaged") && unlink(HISTORY)) {
		free(book);
		book = NULL;
		return false;
	}
	return true;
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
	if (fd < 0) {
		free(book);
		book = NULL;
		return false;
	}
	struct counts n;
	errno = 0;
	bool ok = header(fd, &n) &&
	          read(fd, book->words, n.words * sizeof(struct entry)) ==
	                  (ssize_t)(n.words * sizeof(struct entry)) &&
	          read(fd, book->pairs, n.pairs * sizeof(struct entry)) ==
	                  (ssize_t)(n.pairs * sizeof(struct entry));
	bool unread = !ok && errno;
	close(fd);
	if (unread) { /* not damaged: another try may read it */
		free(book);
		book = NULL;
		return false;
	}
	if (!ok)
		return start_over();
	for (unsigned i = 0; i < n.words; i++) {
		struct entry *w = &book->words[i];
		if (!w->hits || !valid(w->word) || *w->prev)
			return start_over();
	}
	for (unsigned i = 0; i < n.pairs; i++) {
		struct entry *p = &book->pairs[i];
		if (!p->hits || !valid(p->word) || !valid(p->prev) || russian(p->word) != russian(p->prev))
			return start_over();
	}
	return true;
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

/* A learned pair keeps its first word in plain letters: q, which no English word has before an
 * ending, is the apostrophe of "don't". Files stay readable for images before that. */
static const char *pair_key(const char *prev, char key[T9_BYTES]) {
	unsigned n = 0;
	for (; prev[n] && n < T9_BYTES - 1; n++)
		key[n] = prev[n] == '\'' ? 'q' : prev[n];
	key[n] = 0;
	return key;
}

void t9_learn(const char *prev, const char *word) {
	char key[T9_BYTES];
	if (!valid(word) || !load())
		return;
	prev = pair_key(prev, key);
	if (tx_utf8_length(word) >= 2)
		remember(book->words, "", word, false);
	if (*prev && valid(prev) && russian(word) == russian(prev))
		remember(book->pairs, prev, word, false);
}

bool fw89_t9_dictionary_get_word(unsigned index, char *word, size_t capacity) {
	if (index >= CAPACITY || !load() || !book->words[index].hits ||
	        capacity <= strlen(book->words[index].word))
		return false;
	strcpy(word, book->words[index].word);
	return true;
}

int fw89_t9_dictionary_add_word(const char *word) {
	char lower[T9_BYTES];
	if (!t9_normalize(word, lower) || tx_utf8_length(lower) < 2)
		return -EINVAL;
	if (!load())
		return -EIO;
	if (!remember(book->words, "", lower, true))
		return -ENOSPC;
	return t9_flush();
}

void fw89_t9_dictionary_learn_name(const char *name) {
	int32_t on = 0;
	if (fw89_system_setting_get(FW89_SYSTEM_SETTING_T9_LEARNING, &on) || !on)
		return;
	/* A word with any other character is none: t9_learn() refuses it. */
	static const char gaps[] = " \n.,;:-/()'\"&+";
	while (*(name += strspn(name, gaps))) {
		char word[T9_BYTES], lower[T9_BYTES];
		size_t n = strcspn(name, gaps);
		if (n < sizeof(word)) {
			memcpy(word, name, n);
			word[n] = 0;
			if (t9_normalize(word, lower))
				t9_learn("", lower);
		}
		name += n;
	}
	t9_flush();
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

static char digit(const struct t9_dictionary *dict, uint32_t cp) {
	for (unsigned i = 0; i < 33 && dict->digits[i]; i++)
		if (dict->alphabet[i] == cp)
			return dict->digits[i];
	return 0;
}

static void personal(const struct t9_dictionary *dict, struct t9_choices *out, const char *prev,
        const char *digits, bool ru) {
	if (!book)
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
			while (*p && *d && digit(dict, tx_utf8_next(&p)) == *d)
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
		if (prev && !strcmp(w, "i"))
			w = "I";
		size_t bytes = prev ? strlen(w) : strlen(digits) * (ru ? 2 : 1);
		offer(out, w, bytes, !w[bytes]);
	}
}

/* Little-endian fields of at most twelve bits. The generator pads the end. */
static unsigned take(const uint8_t *bits, uint32_t *at, unsigned width) {
	const uint8_t *p = bits + (*at >> 3);
	unsigned shift = *at & 7;
	*at += width;
	unsigned value = p[0] | (p[1] << 8);
	if (shift + width > 16)
		value |= p[2] << 16;
	return (value >> shift) & ((1u << width) - 1);
}

#define PAIR_MARKS "'.,*"

struct pair_word {
	uint32_t at; /* the bits after the word */
	uint8_t code[T9_LENGTH];
	unsigned size;
};

static unsigned letters(const struct t9_dictionary *dict) {
	return dict->forms.bits ? 33 : 26;
}

static void read_word(const struct t9_dictionary *dict, struct pair_word *w) {
	const uint8_t *bits = dict->pairs.bits;
	unsigned width = dict->forms.bits ? 6 : 5;
	unsigned n = take(bits, &w->at, 4);
	for (unsigned left = take(bits, &w->at, 5); left; left--) {
		unsigned code = take(bits, &w->at, width);
		if (n < T9_LENGTH)
			w->code[n++] = code;
	}
	w->size = n;
}

/* The numbers of what may follow the word just read. */
static unsigned read_next(const struct t9_dictionary *dict, struct pair_word *w, uint16_t next[7]) {
	const struct t9_pairs *p = &dict->pairs;
	unsigned count = take(p->bits, &w->at, 3);
	for (unsigned i = 0; i < count; i++)
		next[i] = take(p->bits, &w->at, 1) ? take(p->bits, &w->at, 12)
		                                   : p->common[take(p->bits, &w->at, 6)];
	return count;
}

static void offer_word(const struct t9_dictionary *dict, struct t9_choices *out, unsigned number) {
	if (number >= dict->pairs.words)
		return;
	struct pair_word w = {.at = dict->pairs.start[number / T9_BLOCK]};
	uint16_t next[7];
	read_word(dict, &w);
	for (unsigned i = number % T9_BLOCK; i; i--) {
		read_next(dict, &w, next);
		read_word(dict, &w);
	}
	char text[T9_BYTES];
	size_t bytes = 0;
	unsigned small = letters(dict), capital = small + sizeof(PAIR_MARKS) - 1, up = 0;
	for (unsigned i = 0; i < w.size; i++) {
		unsigned code = w.code[i];
		if (code == capital) {
			up = 32;
			continue;
		}
		uint32_t cp =
		        code < small ? dict->alphabet[code] - up : (uint8_t)PAIR_MARKS[(code - small) & 3];
		up = 0;
		if (sizeof(text) - bytes <= 4)
			return;
		bytes += tx_utf8_encode(cp, text + bytes);
	}
	text[bytes] = 0;
	offer(out, text, bytes, true);
}

static int compare(const struct pair_word *a, const struct pair_word *b) {
	int order = memcmp(a->code, b->code, a->size < b->size ? a->size : b->size);
	return order ? order : (int)a->size - (int)b->size;
}

static void phrase(const struct t9_dictionary *dict, struct t9_choices *out, const char *prev) {
	struct pair_word want = {0}, w;
	unsigned small = letters(dict);
	while (*prev) {
		uint32_t cp = tx_utf8_next(&prev);
		const char *mark = cp && cp < 128 ? strchr(PAIR_MARKS, (int)cp) : NULL;
		unsigned code = 0;
		while (code < small && dict->alphabet[code] != cp)
			code++;
		if ((code == small && !mark) || want.size == T9_LENGTH)
			return;
		want.code[want.size++] = mark ? small + (unsigned)(mark - PAIR_MARKS) : code;
	}
	unsigned low = 0, high = (dict->pairs.words + T9_BLOCK - 1) / T9_BLOCK;
	while (high - low > 1) {
		unsigned middle = (low + high) / 2;
		w.at = dict->pairs.start[middle];
		read_word(dict, &w);
		if (compare(&w, &want) <= 0)
			low = middle;
		else
			high = middle;
	}
	w.at = dict->pairs.start[low];
	for (unsigned i = low * T9_BLOCK; i < dict->pairs.words; i++) {
		uint16_t next[7];
		read_word(dict, &w);
		int order = compare(&w, &want);
		if (order > 0)
			return;
		unsigned count = read_next(dict, &w, next);
		if (!order) {
			for (unsigned j = 0; j < count; j++)
				offer_word(dict, out, next[j]);
			return;
		}
	}
}

void t9_next(const char *prev, bool ru, struct t9_choices *out) {
	char key[T9_BYTES];
	out->count = out->exact = 0;
	load();
	const struct t9_dictionary *dict = acquire(ru);
	if (dict) {
		if (valid(pair_key(prev, key)) && russian(key) == ru)
			personal(dict, out, key, NULL, ru);
		phrase(dict, out, prev);
		if (!out->count)
			phrase(dict, out, "*");
	}
	release();
}

static void candidate(const struct t9_dictionary *dict, struct t9_choices *out, const uint8_t *s,
        unsigned len, bool exact) {
	char word[T9_BYTES];
	size_t bytes = 0;
	for (unsigned i = 0; i < len; i++) {
		if (s[i] >= 33 || !dict->digits[s[i]])
			return;
		char encoded[4];
		size_t count = tx_utf8_encode(dict->alphabet[s[i]], encoded);
		if (count >= sizeof(word) - bytes)
			return;
		memcpy(word + bytes, encoded, count);
		bytes += count;
	}
	offer(out, word, bytes, exact);
}

static void inflect(const struct t9_dictionary *dict, struct t9_choices *out, uint8_t *word,
        const char *digits, unsigned n, unsigned len, unsigned paradigm, bool old) {
	const uint16_t *refs = dict->offsets + paradigm;
	const uint8_t *p = dict->endings;
	const uint16_t *end = NULL;
	if (old)
		p += *refs;
	else {
		end = dict->offsets + refs[1];
		refs = dict->offsets + refs[0];
	}
	unsigned need = len > n ? len - n : 0;
	bool prefix = false;
	while (old ? *p != 255 : refs < end) {
		if (!old)
			p = dict->endings + *refs++;
		unsigned size = *p++;
		if (n >= len) {
			if (n > len || !size) {
				candidate(dict, out, word, len, n == len);
				return;
			}
			prefix = true;
		} else if (size >= need) {
			unsigned k = 0;
			while (k < need && p[k] < 33 && dict->digits[p[k]] == digits[n + k])
				k++;
			if (k == need) {
				memcpy(word + n, p, need);
				candidate(dict, out, word, len, size == need);
			}
		}
		p += size;
	}
	if (prefix)
		candidate(dict, out, word, len, false);
}

static uint32_t bucket_start(const struct t9_index *index, unsigned bucket) {
	return index->base[bucket / 4] + index->start[bucket];
}

static void search(const struct t9_dictionary *dict, const char *digits, unsigned len,
        unsigned bucket, bool forms, bool old, struct t9_choices *out) {
	const struct t9_index *index = forms ? &dict->forms : &dict->words;
	const uint8_t *bits = index->bits;
	uint32_t at = bucket_start(index, bucket), end = bucket_start(index, bucket + 1);
	while (at < end && out->exact < T9_CHOICES) {
		uint8_t word[T9_LENGTH];
		bool exact = len < 4 && take(bits, &at, 1);
		unsigned n = len, width = 5, paradigm = 0;
		if (len >= 4) {
			unsigned extra = take(bits, &at, old ? 5 : 3);
			if (!old && extra == 7)
				extra = take(bits, &at, 5);
			if (!old && extra == 31) {
				width = 6;
				extra = take(bits, &at, 5);
			} else if (old && dict->forms.bits) {
				width = 6;
			}
			n = 4 + extra;
			if (n > T9_LENGTH)
				return;
			if (forms) {
				paradigm = take(bits, &at, old ? 10 : 4);
				if (!old && paradigm == 15)
					paradigm = take(bits, &at, 10);
			}
		}
		for (unsigned i = 0; i < len && i < 4; i++) {
			unsigned key = digits[i] - '2';
			word[i] = dict->base[key] + take(bits, &at, dict->width[key]);
			if (word[i] >= 33 || dict->digits[word[i]] != digits[i])
				return;
		}
		if (len < 4) {
			candidate(dict, out, word, len, exact);
			continue;
		}
		uint32_t tail = at;
		at += (n - 4) * width;
		if (!forms && n < len)
			continue;
		unsigned k = 4;
		while (k < len && k < n) {
			word[k] = take(bits, &tail, width);
			/* The five-bit Russian alphabet uses ъ (27) for я (32). */
			if (width == 5 && word[k] == 27 && dict->forms.bits)
				word[k] = 32;
			if (word[k] >= 33 || dict->digits[word[k]] != digits[k])
				break;
			k++;
		}
		if (k < len && k < n)
			continue;
		if (forms)
			inflect(dict, out, word, digits, n, len, paradigm, old);
		else
			candidate(dict, out, word, len, n == len);
	}
}

void t9_lookup(const char *digits, bool ru, struct t9_choices *out) {
	out->count = out->exact = 0;
	size_t len = strlen(digits);
	if (!len || len > T9_LENGTH || strspn(digits, "23456789") != len)
		return;
	unsigned bucket = 0;
	for (unsigned i = 0; i < len && i < 4; i++)
		bucket = bucket * 8 + digits[i] - '1';
	load();
	const struct t9_dictionary *dict = acquire(ru);
	if (dict) {
		personal(dict, out, NULL, digits, ru);
		search(dict, digits, len, bucket, false, legacy[ru], out);
		if (dict->forms.bits)
			search(dict, digits, len, bucket, true, legacy[ru], out);
	}
	release();
}
