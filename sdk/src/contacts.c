/* SPDX-License-Identifier: MIT */
/*
 * The contacts (fw89/contacts.h): one vCard file, sorted by name, with a line after the last card
 * that holds the number of cards and the CRC of everything before it. That line tells a complete
 * file from a cut or damaged one; other programs skip it, as it is outside every card.
 */
#include <fw89/system/fs.h>
#include <fw89/system/contacts.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <text/text.h>

#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <fw89/system/target.h>
#include <fw89/timer.h>

#include "sdk_port.h"
#include "vcard.h"

#define NO_ID       0
#define STORE_MAX   (FW89_CONTACT_MAX_COUNT * VCARD_MAX + 64)
#define IMPORT_MAX  (8 << 20)
#define FILE_BLOCK  4096
#define EXPORT_BLOCK 8192

/* Where a card is, and for each number its last seven digits with their count above them. */
struct entry {
	uint32_t off;
	uint32_t key[FW89_CONTACT_MAX_NUMBERS];
	uint16_t id, len;
	uint8_t month, day; /* the birthday, as in struct fw89_birthday */
	int16_t remind;
};
_Static_assert(sizeof(struct entry) == 24, "contact index");

#define KEY_DIGITS 10000000u
#define KEY_COUNT  24

static struct entry *cards;
static unsigned ncards;
static uint32_t cards_end; /* the offset of the last line */
static bool loaded, damaged;
static off_t file_size; /* of the file as it was read or written; 0 for none */
static time_t file_time;
static uint16_t last_id;
static uint32_t generation;
static fw89_contact_job *job; /* the import that runs, or NULL */

/* --- Numbers ------------------------------------------------------------------------------ */

struct digits {
	char d[FW89_PHONE_NUMBER_MAX + 1];
	unsigned n;
	bool full; /* with the country's code */
};

/* False for a number that is no subscriber's: a service code, a name. */
static bool digits_of(const char *number, struct digits *out) {
	char clean[FW89_PHONE_NUMBER_MAX + 1];
	bool cut;
	if (!vcard_number(number, clean, &cut))
		return false;
	clean[fw89_phone_number_dialed_length(clean)] = 0;
	if (strpbrk(clean, "*#"))
		return false;
	const char *s = clean;
	out->full = *s == '+' || (!strncmp(s, "00", 2) && strlen(s) > 9);
	if (out->full)
		s += *s == '+' ? 1 : 2;
	else if (*s == '0' && s[strspn(s, "0")])
		s++; /* the trunk prefix of most countries */
	strcpy(out->d, s);
	out->n = (unsigned)strlen(s);
	return true;
}

static uint32_t key_of(const char *number) {
	struct digits d;
	if (!number[0] || !digits_of(number, &d))
		return 0;
	uint32_t v = 0;
	for (unsigned i = d.n > 7 ? d.n - 7 : 0; i < d.n; i++)
		v = v * 10 + (uint32_t)(d.d[i] - '0');
	return d.n << KEY_COUNT | v;
}

static bool key_fits(uint32_t a, uint32_t b) {
	unsigned na = a >> KEY_COUNT, nb = b >> KEY_COUNT;
	return na && nb && (na == nb || (na >= 7 && nb >= 7)) && !((a ^ b) & 0xFFFFFF);
}

static bool tail_of(const char *s, size_t n, const char *of, size_t len) {
	return n >= 7 && n <= len && !memcmp(of + len - n, s, n);
}

/* How well two numbers agree: the digits they share at the end, 0 for different numbers. Only a
   whole national number may be the end of a longer one: 816 123 4567 isn't 916 123 4567. */
static unsigned same_number(const struct digits *a, const struct digits *b) {
	if (a->n == b->n && !strcmp(a->d, b->d))
		return a->full == b->full ? 2 * FW89_PHONE_NUMBER_MAX : a->n;
	if (a->full && b->full)
		return 0;
	for (unsigned swap = 0; swap < 2; swap++) {
		const struct digits *s = swap ? b : a, *l = swap ? a : b;
		if (s->full)
			continue;
		if (tail_of(s->d, s->n, l->d, l->n))
			return s->n;
		/* 8 is the trunk prefix in Russia, Kazakhstan, Belarus (80) and Lithuania. */
		if (s->d[0] == '8' && (s->n == 11 || s->n == 9)) {
			unsigned skip = s->d[1] == '0' ? 2 : 1;
			if (tail_of(s->d + skip, s->n - skip, l->d, l->n))
				return s->n - skip;
		}
	}
	return 0;
}

/* --- Reading ------------------------------------------------------------------------------ */

static int store_path(char path[128]) {
	return fw89_app_get_file_path("contacts", "vcf", path, 128);
}

static void set_keys(
        struct entry *e, const struct fw89_contact *c, const struct fw89_birthday *b) {
	e->month = b->month;
	e->day = b->day;
	e->remind = b->remind_at_minute;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		e->key[i] = key_of(c->numbers[i].number);
}

/* Reads a whole file of ours; with into, its index goes there. -EBADMSG unless it is complete. */
static int scan(int fd, struct entry **into, unsigned *count, uint32_t *end) {
	struct fw89_contact c;
	struct entry *list = NULL;
	unsigned n = 0, cap = 0;
	struct stat st;
	int rc;
	if (fstat(fd, &st))
		return -errno;
	if (st.st_size > STORE_MAX)
		return -EBADMSG;
	struct vcard_reader *r = malloc(sizeof(*r) + FILE_BLOCK);
	if (!r)
		return -ENOMEM;
	vcard_reader_init(r, fd, 0, (uint8_t *)(r + 1), FILE_BLOCK);
	while ((rc = vcard_next(r, &c)) > 0) {
		uint32_t len = r->pos - r->start;
		if (n == FW89_CONTACT_MAX_COUNT || len > VCARD_MAX) {
			rc = -EBADMSG;
			break;
		}
		if (into && n == cap) {
			cap += 64;
			struct entry *more = realloc(list, cap * sizeof(*more));
			if (!more) {
				rc = -ENOMEM;
				break;
			}
			list = more;
		}
		if (into) {
			struct entry *e = &list[n];
			*e = (struct entry){.off = r->start};
			e->len = (uint16_t)len;
			set_keys(e, &c, &r->birthday);
		}
		n++;
	}
	if (!rc) {
		unsigned want;
		unsigned long crc;
		if (sscanf(r->line, VCARD_END_MARK "%u:%8lx", &want, &crc) != 2 || want != n ||
		        crc != r->line_crc)
			rc = -EBADMSG;
		if (end)
			*end = r->line_pos;
	}
	free(r);
	if (rc || !into) {
		free(list);
		return rc;
	}
	*into = list;
	*count = n;
	return 0;
}

static bool complete(const char *tmp, void *ctx) {
	(void)ctx;
	int fd = open(tmp, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	int rc = scan(fd, NULL, NULL, NULL);
	close(fd);
	return !rc;
}

static struct entry *by_id(uint32_t id) {
	for (unsigned i = 0; id != NO_ID && i < ncards; i++)
		if (cards[i].id == id)
			return &cards[i];
	return NULL;
}

static uint16_t new_id(void) {
	do
		last_id++;
	while (last_id == NO_ID || by_id(last_id));
	return last_id;
}

static void file_seen(const char *path) {
	struct stat st;
	bool there = !stat(path, &st);
	file_size = there ? st.st_size : 0;
	file_time = there ? st.st_mtime : 0;
}

static int load(void) {
	char path[128];
	int rc = store_path(path);
	if (rc)
		return rc;
	if (loaded || damaged) {
		off_t size = file_size;
		time_t time = file_time;
		file_seen(path);
		if (size == file_size && time == file_time)
			return damaged ? -EBADMSG : 0;
		/* Replaced by a PC, or deleted in Files. Ids given out are of contacts no more. */
		free(cards);
		cards = NULL;
		ncards = 0;
		loaded = damaged = false;
		generation++;
	}
	int fd = fw89_file_open_legacy(path, complete, NULL);
	if (fd == -ENOENT) {
		loaded = true;
		cards_end = 0;
		file_seen(path);
		return 0;
	}
	if (fd < 0)
		return fd;
	rc = scan(fd, &cards, &ncards, &cards_end);
	close(fd);
	if (rc == -EBADMSG) {
		/* Not read again for each number looked up. */
		damaged = true;
		file_seen(path);
	}
	if (rc)
		return rc;
	for (unsigned i = 0; i < ncards; i++)
		cards[i].id = new_id();
	loaded = true;
	file_seen(path);
	return 0;
}

static int store_open(void) {
	char path[128];
	int rc = store_path(path);
	if (rc)
		return rc;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	return fd < 0 ? -errno : fd;
}

/* The card at off of an open file; b may be NULL. */
static int read_card(int fd, uint32_t off, struct fw89_contact *out, struct fw89_birthday *b) {
	if (lseek(fd, (off_t)off, SEEK_SET) < 0)
		return -errno;
	struct vcard_reader *r = malloc(sizeof(*r) + VCARD_BLOCK);
	if (!r)
		return -ENOMEM;
	vcard_reader_init(r, fd, off, (uint8_t *)(r + 1), VCARD_BLOCK);
	int rc = vcard_next(r, out);
	if (b)
		*b = r->birthday;
	free(r);
	return rc > 0 ? 0 : rc ? rc : -EBADMSG;
}

int fw89_contact_count(void) {
	int rc = load();
	return rc ? rc : (int)ncards;
}

uint32_t fw89_contact_generation(void) {
	return generation;
}

static int get(uint32_t id, struct fw89_contact *out, struct fw89_birthday *b) {
	int rc = load();
	if (rc)
		return rc;
	const struct entry *e = by_id(id);
	if (!e)
		return -ENOENT;
	int fd = store_open();
	if (fd < 0)
		return fd;
	rc = read_card(fd, e->off, out, b);
	close(fd);
	out->id = id;
	return rc;
}

int fw89_contact_get(uint32_t id, struct fw89_contact *out) {
	return out ? get(id, out, &out->birthday) : -EINVAL;
}

int fw89_contact_birthday(uint32_t id, struct fw89_birthday *out) {
	struct fw89_contact c;
	return get(id, &c, out);
}

int fw89_contact_search_by_birthday(unsigned month, unsigned day, uint32_t *ids, unsigned max) {
	int rc = load();
	if (rc)
		return rc;
	unsigned n = 0;
	for (unsigned i = 0; month && i < ncards; i++)
		if (cards[i].month == month && cards[i].day == day) {
			if (n < max)
				ids[n] = cards[i].id;
			n++;
		}
	return (int)n;
}

int sdk_birthdays(void (*each)(uint32_t id, const struct fw89_birthday *b, void *ctx), void *ctx) {
	int rc = load();
	for (unsigned i = 0; !rc && i < ncards; i++) {
		const struct entry *e = &cards[i];
		const struct fw89_birthday b = {.month = e->month, .day = e->day, .remind_at_minute = e->remind};
		if (b.month && b.remind_at_minute >= 0)
			each(e->id, &b, ctx);
	}
	return rc;
}

/* --- Search ------------------------------------------------------------------------------- */

/* The digit a letter is on, by the phones' Latin and Russian keypads (ui/textinput/multitap.c). */
static char key_digit(uint32_t c) {
	static const char latin[] = "22233344455566677778889999";
	static const char russian[] = "22223333444455566677778888899999";
	if (c >= 'a' && c <= 'z')
		return latin[c - 'a'];
	if (c >= 0x430 && c < 0x450)
		return russian[c - 0x430];
	return c == 0x456 || c == 0x457 ? '4' : c == 0x454 ? '3' : c == 0x491 ? '2' : 0;
}

static bool starts(const char *name, const char *query) {
	while (*query) {
		uint32_t q = tx_fold(tx_utf8_next(&query)), c = tx_fold(tx_utf8_next(&name));
		if (!c || (q != c && !(q < 0x80 && key_digit(c) == (char)q)))
			return false;
	}
	return true;
}

bool fw89_name_matches(const char *name, const char *query) {
	bool word = true;
	for (const char *s = name; *s; s++) {
		if (word && starts(s, query))
			return true;
		word = strchr(" -.,(\"'/", *s) != NULL;
	}
	return false;
}

static bool found(const struct fw89_contact *c, const char *query, bool numbers) {
	if (fw89_name_matches(c->name, query))
		return true;
	for (unsigned i = 0; numbers && i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (strstr(c->numbers[i].number, query))
			return true;
	return false;
}

int fw89_contact_search(const char *query, uint32_t *ids, unsigned max) {
	int rc = load();
	if (rc)
		return rc;
	if (!query || !*query) {
		for (unsigned i = 0; i < ncards && i < max; i++)
			ids[i] = cards[i].id;
		return (int)ncards;
	}
	if (!ncards)
		return 0;
	int fd = store_open();
	if (fd < 0)
		return fd;
	struct vcard_reader *r = malloc(sizeof(*r) + FILE_BLOCK);
	if (!r) {
		close(fd);
		return -ENOMEM;
	}
	bool numbers = strlen(query) >= 3 && !query[strspn(query, "0123456789")];
	unsigned n = 0;
	struct fw89_contact c;
	vcard_reader_init(r, fd, 0, (uint8_t *)(r + 1), FILE_BLOCK);
	for (unsigned i = 0; i < ncards && (rc = vcard_next(r, &c)) > 0; i++)
		if (found(&c, query, numbers)) {
			if (n < max)
				ids[n] = cards[i].id;
			n++;
		}
	free(r);
	close(fd);
	return rc > 0 ? (int)n : rc ? rc : -EBADMSG;
}

int fw89_contact_find_by_number(const char *number, uint32_t *id, char *name, size_t len) {
	struct digits want, have;
	if (name && len)
		name[0] = 0;
	if (id)
		*id = NO_ID;
	if (!number || !digits_of(number, &want))
		return 0;
	int rc = load();
	if (rc)
		return rc;
	uint32_t key = key_of(number);
	const struct entry *best = NULL;
	unsigned score = 0;
	bool several = false;
	int fd = -1;
	struct fw89_contact c;
	for (unsigned i = 0; i < ncards && score < 2 * FW89_PHONE_NUMBER_MAX; i++) {
		const struct entry *e = &cards[i];
		unsigned fits = 0;
		for (unsigned k = 0; k < FW89_CONTACT_MAX_NUMBERS; k++)
			fits += key_fits(key, e->key[k]);
		if (!fits)
			continue;
		if (fd < 0 && (fd = store_open()) < 0)
			return fd;
		if ((rc = read_card(fd, e->off, &c, NULL)))
			break;
		unsigned mine = 0;
		for (unsigned k = 0; k < FW89_CONTACT_MAX_NUMBERS; k++) {
			unsigned s = c.numbers[k].number[0] && digits_of(c.numbers[k].number, &have)
			                     ? same_number(&want, &have)
			                     : 0;
			mine = s > mine ? s : mine;
		}
		if (mine > score) {
			score = mine;
			several = false;
			best = e;
			if (name && len)
				tx_utf8_copy(name, len, c.name);
		} else if (mine && mine == score) {
			several = true;
		}
	}
	if (fd >= 0)
		close(fd);
	if (rc || !best || several) {
		if (name && len)
			name[0] = 0;
		return rc;
	}
	if (id)
		*id = best->id;
	return 1;
}

/* --- Writing ------------------------------------------------------------------------------ */

struct output {
	fw89_file_update *u;
	uint32_t pos, crc;
};

static int emit(struct output *o, const void *data, size_t len) {
	o->crc = vcard_crc32(o->crc, data, len);
	o->pos += (uint32_t)len;
	return fw89_file_update_write(o->u, data, len);
}

/* len bytes at off of an open file, len at most the size of buf. */
static int read_at(int fd, uint32_t off, char *buf, uint32_t len) {
	if (lseek(fd, (off_t)off, SEEK_SET) < 0)
		return -errno;
	for (uint32_t have = 0; have < len;) {
		ssize_t n = read(fd, buf + have, len - have);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n ? -errno : -EIO;
		have += (uint32_t)n;
	}
	return 0;
}

/* A card of the new file: text if it is a new one, else the present file has it at e.off. */
struct slot {
	struct entry e;
	uint32_t hash; /* import: of the numbers, the e-mail and the note */
	char *name, *text;
};

static int make_text(
        struct slot *s, const struct fw89_contact *c, const struct fw89_birthday *b) {
	char buf[VCARD_MAX];
	int len = vcard_write(c, b, buf, sizeof(buf));
	if (len < 0)
		return len;
	if (!(s->text = malloc((size_t)len)))
		return -ENOMEM;
	memcpy(s->text, buf, (size_t)len);
	s->e.len = (uint16_t)len;
	set_keys(&s->e, c, b);
	return 0;
}

struct rewrite {
	struct output o;
	struct slot *list;
	unsigned n, at;
	char buf[FILE_BLOCK];
};
_Static_assert(FILE_BLOCK >= VCARD_MAX, "a card fits");

static int write_begin(struct rewrite *w, struct slot *list, unsigned n) {
	char path[128];
	int rc = store_path(path);
	w->o = (struct output){0};
	w->list = list;
	w->n = n;
	w->at = 0;
	if (!rc)
		rc = fw89_file_update_begin(path, &w->o.u);
	return rc;
}

/* The next card, or a block of those that are neighbours in the present file, which own is. */
static int write_next(struct rewrite *w, int own) {
	struct slot *s = &w->list[w->at];
	uint32_t off = s->e.off, pos = w->o.pos, len = 0;
	if (s->text) {
		s->e.off = pos;
		w->at++;
		return emit(&w->o, s->text, s->e.len);
	}
	for (; w->at < w->n; w->at++, len += s->e.len) {
		s = &w->list[w->at];
		if (s->text || s->e.off != off + len || len + s->e.len > sizeof(w->buf))
			break;
		s->e.off = pos + len;
	}
	int rc = read_at(own, off, w->buf, len);
	return rc ? rc : emit(&w->o, w->buf, len);
}

/* Puts the new file in place of the present one, or drops it if rc is an error already. */
static int write_end(struct rewrite *w, int rc) {
	char path[128], end[40];
	struct entry *index = NULL;
	uint32_t cards_len = w->o.pos;
	if (!w->o.u)
		return rc;
	if (!rc)
		rc = store_path(path);
	if (!rc && !(index = malloc((w->n + 1) * sizeof(*index))))
		rc = -ENOMEM;
	if (!rc) {
		int len = snprintf(
		        end, sizeof(end), VCARD_END_MARK "%u:%08lx\r\n", w->n, (unsigned long)w->o.crc);
		rc = emit(&w->o, end, (size_t)len);
	}
	if (rc)
		fw89_file_update_cancel(w->o.u);
	else
		rc = fw89_file_update_commit(w->o.u);
	w->o.u = NULL;
	if (rc) {
		free(index);
		return rc;
	}
	for (unsigned i = 0; i < w->n; i++)
		index[i] = w->list[i].e;
	free(cards);
	cards = index;
	ncards = w->n;
	cards_end = cards_len;
	file_seen(path);
	generation++;
	return 0;
}

static int replace(struct slot *list, unsigned n) {
	struct rewrite *w = malloc(sizeof(*w));
	if (!w)
		return -ENOMEM;
	int own = -1, rc = write_begin(w, list, n);
	if (!rc && ncards && (own = store_open()) < 0)
		rc = own;
	while (!rc && w->at < n)
		rc = write_next(w, own);
	if (own >= 0)
		close(own);
	rc = write_end(w, rc);
	free(w);
	return rc;
}

static bool field_ok(const char *s, size_t cap) {
	return strnlen(s, cap) < cap;
}

/* Whether something is left of a name once it is read back: text() in vcard.c. */
static bool name_ok(const char *s) {
	while (*s && ((unsigned char)*s <= ' ' || *s == 0x7F))
		s++;
	return *s != 0;
}

static int check(const struct fw89_contact *c) {
	char number[FW89_PHONE_NUMBER_MAX + 1];
	bool cut = false;
	if (!field_ok(c->name, sizeof(c->name)) || !field_ok(c->email, sizeof(c->email)) ||
	        !field_ok(c->note, sizeof(c->note)) || !name_ok(c->name))
		return -EINVAL;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		if (!field_ok(c->numbers[i].number, sizeof(c->numbers[i].number)) ||
		        c->numbers[i].kind >= FW89_PHONE_NUMBER_KIND_COUNT ||
		        (c->numbers[i].number[0] &&
		                (!vcard_number(c->numbers[i].number, number, &cut) || cut)))
			return -EINVAL;
	if (!tx_utf8_valid(c->name, strlen(c->name)) || !tx_utf8_valid(c->email, strlen(c->email)) ||
	        !tx_utf8_valid(c->note, strlen(c->note)))
		return -EILSEQ;
	return 0;
}

/* The first card whose name comes after this one's. */
static int place(const char *name, unsigned *out) {
	unsigned lo = 0, hi = ncards;
	int fd = -1, rc = 0;
	if (hi && (fd = store_open()) < 0)
		return fd;
	while (lo < hi) {
		struct fw89_contact c;
		unsigned mid = (lo + hi) / 2;
		if ((rc = read_card(fd, cards[mid].off, &c, NULL)))
			break;
		if (tx_collate(c.name, name) <= 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (fd >= 0)
		close(fd);
	*out = lo;
	return rc;
}

int fw89_contact_save(struct fw89_contact *c) {
	return c ? fw89_contact_save_birthday(c, &c->birthday) : -EINVAL;
}

int fw89_contact_save_birthday(struct fw89_contact *c, const struct fw89_birthday *b) {
	int rc = b && !vcard_birthday_ok(b) ? -EINVAL : check(c);
	if (!rc)
		rc = job ? -EBUSY : load();
	if (rc)
		return rc;
	const struct entry *old = by_id(c->id);
	if (c->id != NO_ID && !old)
		return -ENOENT;
	if (!old && ncards == FW89_CONTACT_MAX_COUNT)
		return -E2BIG;
	unsigned at, n = 0;
	struct fw89_birthday was = {.remind_at_minute = -1};
	if (!b && old && old->month)
		rc = fw89_contact_birthday(c->id, &was);
	if (rc || (rc = place(c->name, &at)))
		return rc;
	struct slot *list = calloc(ncards + 1, sizeof(*list)), new = {.e.id = old ? old->id : new_id()};
	rc = list ? make_text(&new, c, b ? b : &was) : -ENOMEM;
	for (unsigned i = 0; !rc && i <= ncards; i++) {
		if (i == at)
			list[n++] = new;
		if (i < ncards && &cards[i] != old)
			list[n++].e = cards[i];
	}
	if (!rc)
		rc = replace(list, n);
	free(new.text);
	free(list);
	if (!rc) {
		c->id = new.e.id;
		c->birthday = b ? *b : was;
		if (!c->birthday.month)
			c->birthday = (struct fw89_birthday){.remind_at_minute = -1};
	}
	return rc;
}

int fw89_contact_delete(uint32_t id) {
	int rc = job ? -EBUSY : load();
	if (rc)
		return rc;
	const struct entry *old = by_id(id);
	if (!old)
		return -ENOENT;
	struct slot *list = calloc(ncards, sizeof(*list));
	if (!list)
		return -ENOMEM;
	unsigned n = 0;
	for (unsigned i = 0; i < ncards; i++)
		if (&cards[i] != old)
			list[n++].e = cards[i];
	rc = replace(list, n);
	free(list);
	return rc;
}

/* --- Files -------------------------------------------------------------------------------- */

/*
 * An import, a piece at a time: the names of the contacts there are, then the file's cards, each
 * put in its place among them unless it is known, then the new file. Nothing stays open between
 * the pieces but the .tmp of the new file, so that the card can go to a PC meanwhile.
 */
enum phase {
	OWN,
	READ,
	WRITE,
};

struct fw89_contact_job {
	enum phase phase;
	char *path;
	off_t size;
	time_t time;
	uint32_t generation;
	struct slot *list;
	unsigned n, cap, own; /* own: contacts of the phone listed */
	bool changed;         /* a contact of the phone got a birthday */
	struct fw89_contact c;
	struct fw89_contact_import out;
	struct vcard_reader r;
	struct rewrite w; /* its buf is the reader's too, which is done by then */
};

static uint32_t hash_of(const struct fw89_contact *c) {
	uint32_t h = 0;
	for (unsigned i = 0; i < FW89_CONTACT_MAX_NUMBERS; i++)
		h = vcard_crc32(h, c->numbers[i].number, strlen(c->numbers[i].number) + 1);
	h = vcard_crc32(h, c->email, strlen(c->email) + 1);
	return vcard_crc32(h, c->note, strlen(c->note));
}

/* A known contact gets the birthday it lacks: s is its place in the list. */
static int add_birthday(fw89_contact_job *j, struct slot *s) {
	if (!j->r.birthday.month || s->e.month)
		return 0;
	j->changed = true;
	if (s->text) {
		free(s->text);
		s->text = NULL;
		return make_text(s, &j->c, &j->r.birthday);
	}
	struct fw89_contact c;
	int fd = store_open(), rc = fd < 0 ? fd : read_card(fd, s->e.off, &c, NULL);
	if (fd >= 0)
		close(fd);
	return rc ? rc : make_text(s, &c, &j->r.birthday);
}

/* Lists j->c after the contacts with a name up to its own. */
static int put_slot(fw89_contact_job *j, struct slot *s) {
	unsigned lo = 0, hi = j->n;
	if (j->phase == OWN)
		lo = hi; /* sorted already */
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (tx_collate(j->list[mid].name, j->c.name) <= 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	s->hash = hash_of(&j->c);
	if (j->phase == READ) {
		set_keys(&s->e, &j->c, &j->r.birthday);
		for (unsigned i = lo; i > 0 && !strcmp(j->list[i - 1].name, j->c.name); i--)
			if (j->list[i - 1].hash == s->hash &&
			        !memcmp(j->list[i - 1].e.key, s->e.key, sizeof(s->e.key))) {
				j->out.known++;
				return add_birthday(j, &j->list[i - 1]);
			}
		if (j->n == FW89_CONTACT_MAX_COUNT)
			return -E2BIG;
	}
	if (j->n == j->cap) {
		struct slot *more = realloc(j->list, (j->cap + 64) * sizeof(*more));
		if (!more)
			return -ENOMEM;
		j->list = more;
		j->cap += 64;
	}
	if (!(s->name = strdup(j->c.name)))
		return -ENOMEM;
	int rc = j->phase == READ ? make_text(s, &j->c, &j->r.birthday) : 0;
	if (rc) {
		free(s->name);
		return rc;
	}
	memmove(&j->list[lo + 1], &j->list[lo], (j->n - lo) * sizeof(*j->list));
	j->list[lo] = *s;
	j->n++;
	if (j->phase == READ) {
		j->out.added++;
		j->out.cut += j->r.cut;
	}
	return 0;
}

static void read_from(fw89_contact_job *j, enum phase phase) {
	j->phase = phase;
	vcard_reader_init(&j->r, -1, 0, (uint8_t *)j->w.buf, sizeof(j->w.buf));
	j->r.step = true;
}

/* A block of the file at fd, or a card. 1: more to do, 0: the import is done. */
static int read_piece(fw89_contact_job *j, int fd) {
	j->r.fd = fd;
	int rc = vcard_next(&j->r, &j->c);
	if (rc == -EAGAIN)
		return 1;
	if (rc == -EBADMSG && j->phase == READ) {
		j->out.failed++;
		return 1;
	}
	if (rc < 0)
		return rc;
	if (rc) {
		struct slot s = {0};
		if (j->phase == OWN) {
			if (j->own == ncards)
				return -EBADMSG;
			s.e = cards[j->own++];
		}
		rc = put_slot(j, &s);
		return rc ? rc : 1;
	}
	if (j->phase == OWN) {
		if (j->own != ncards)
			return -EBADMSG;
		read_from(j, READ);
		return 1;
	}
	if (!j->out.added && !j->changed)
		return j->out.known ? 0 : -EBADMSG;
	for (unsigned i = 0; i < j->n; i++)
		if (!j->list[i].e.id)
			j->list[i].e.id = new_id();
	j->phase = WRITE;
	rc = write_begin(&j->w, j->list, j->n);
	return rc ? rc : 1;
}

/* The file that j reads now, where it goes on; the source must still be the same one. */
static int open_piece(const fw89_contact_job *j) {
	int fd = j->phase == READ ? open(j->path, O_RDONLY | O_CLOEXEC) : store_open(), rc = 0;
	struct stat st;
	if (fd < 0)
		return j->phase == READ ? -errno : fd;
	if (j->phase == READ && (fstat(fd, &st) || st.st_size != j->size || st.st_mtime != j->time))
		rc = -EIO;
	else if (j->phase != WRITE &&
	         lseek(fd, (off_t)(j->r.pos + (j->r.have - j->r.at)), SEEK_SET) < 0)
		rc = -errno;
	if (rc)
		close(fd);
	return rc ? rc : fd;
}

fw89_contact_job *fw89_contact_import_start(const char *path) {
	struct stat st;
	int rc = job ? -EBUSY : load();
	if (!rc && stat(path, &st))
		rc = -errno;
	else if (!rc && !S_ISREG(st.st_mode))
		rc = -EBADMSG;
	else if (!rc && st.st_size > IMPORT_MAX)
		rc = -EFBIG;
	fw89_contact_job *j = rc ? NULL : calloc(1, sizeof(*j));
	if (!rc && (!j || !(j->path = strdup(path))))
		rc = -ENOMEM;
	if (rc) {
		free(j);
		errno = -rc;
		return NULL;
	}
	j->size = st.st_size;
	j->time = st.st_mtime;
	j->generation = generation;
	read_from(j, ncards ? OWN : READ);
	return job = j;
}

void fw89_contact_import_cancel(fw89_contact_job *j) {
	if (!j)
		return;
	write_end(&j->w, -ECANCELED);
	for (unsigned i = 0; i < j->n; i++) {
		free(j->list[i].name);
		free(j->list[i].text);
	}
	free(j->list);
	free(j->path);
	free(j);
	job = NULL;
}

int fw89_contact_import_step(fw89_contact_job *j, unsigned ms, struct fw89_contact_import *out) {
	uint32_t from = fw89_uptime_ms();
	int fd = -1, rc = load();
	if (!rc && j->generation != generation)
		rc = -EIO; /* replaced by a PC meanwhile */
	rc = rc ? rc : 1;
	while (rc > 0) {
		enum phase phase = j->phase;
		bool last = phase == WRITE && j->w.at == j->n;
		if (!last && fd < 0 && (phase != WRITE || ncards) && (fd = open_piece(j)) < 0)
			rc = fd;
		else if (last)
			rc = write_end(&j->w, 0);
		else if (phase != WRITE)
			rc = read_piece(j, fd);
		else if (!(rc = write_next(&j->w, fd)))
			rc = 1;
		/* The present file can't be replaced while it is open. */
		if (fd >= 0 && (phase != j->phase || (phase == WRITE && j->w.at == j->n))) {
			close(fd);
			fd = -1;
		}
		if (fw89_uptime_ms() - from >= ms)
			break;
	}
	if (fd >= 0)
		close(fd);
	if (rc > 0) {
		/* Per mille, by about how long each part takes. */
		return j->phase == OWN    ? 1 + (int)(49 * j->own / ncards)
		       : j->phase == READ ? 50 + (int)((uint64_t)j->r.pos * 750 / ((uint64_t)j->size + 1))
		                          : 800 + (int)(200 * j->w.at / (j->n + 1));
	}
	*out = j->out;
	if (rc)
		out->added = out->cut = 0;
	fw89_contact_import_cancel(j);
	return rc;
}

int fw89_contact_export_all(const char *path) {
	int rc = load();
	if (rc)
		return rc;
	if (!ncards)
		return -ENOENT;
	int fd = store_open();
	if (fd < 0)
		return fd;
	struct output o = {0};
	char *buf = malloc(EXPORT_BLOCK);
	rc = !buf ? -ENOMEM : fw89_file_update_begin(path, &o.u);
	while (!rc && o.pos < cards_end) {
		uint32_t off = o.pos, len = cards_end - off;
		len = len < EXPORT_BLOCK ? len : EXPORT_BLOCK;
		if (!(rc = read_at(fd, off, buf, len)))
			rc = emit(&o, buf, len);
	}
	free(buf);
	close(fd);
	if (rc && o.u)
		fw89_file_update_cancel(o.u);
	else if (!rc)
		rc = fw89_file_update_commit(o.u);
	return rc ? rc : (int)ncards;
}

int fw89_contact_set_aside_damaged_file(char *path, size_t len) {
	char from[128], name[24], to[128];
	int rc = load();
	if (rc != -EBADMSG)
		return rc ? rc : -EINVAL;
	if ((rc = store_path(from)))
		return rc;
	for (unsigned i = 1; i < 100; i++) {
		snprintf(name, sizeof(name), "damaged-%u.vcf", i);
		if ((rc = fw89_app_get_file_path("contacts", name, to, sizeof(to))))
			return rc;
		if (!access(to, F_OK))
			continue;
		if (rename(from, to))
			return -errno;
		damaged = false;
		snprintf(path, len, "%s", to);
		generation++;
		return 0;
	}
	return -EEXIST;
}
