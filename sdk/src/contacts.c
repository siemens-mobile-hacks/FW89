/* SPDX-License-Identifier: MIT */
/*
 * The contacts (fw89/contacts.h): one vCard file, sorted by name, with a line after the last card
 * that holds the number of cards and the CRC of everything before it. That line tells a complete
 * file from a cut or damaged one; other programs skip it, as it is outside every card.
 */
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

#include "vcard.h"

#define NO_ID      0
#define IMPORT_MAX (8 << 20) /* the UI waits while it is read */

enum {
	FROM_FILE,
	FROM_IMPORT,
	FROM_MEMORY,
};

/* Where a card is, and for each number its last seven digits with their count above them. */
struct entry {
	uint32_t off;
	uint32_t key[FW89_CONTACT_NUMBERS];
	uint16_t id;
	uint16_t len : 12, from : 2; /* from: only while a new file is written */
};
_Static_assert(sizeof(struct entry) == 20 && VCARD_MAX < 1 << 12, "contact index");

#define KEY_DIGITS 10000000u
#define KEY_COUNT  24

static struct entry *cards;
static unsigned ncards;
static uint32_t cards_end; /* the offset of the last line */
static bool loaded;
static off_t file_size; /* of the file as it was read or written; 0 for none */
static time_t file_time;
static uint16_t last_id;
static uint32_t generation;

/* --- Numbers ------------------------------------------------------------------------------ */

struct digits {
	char d[FW89_NUMBER_MAX + 1];
	unsigned n;
	bool full; /* with the country's code */
};

/* False for a number that is no subscriber's: a service code, a name. */
static bool digits_of(const char *number, struct digits *out) {
	char clean[FW89_NUMBER_MAX + 1];
	if (!vcard_number(number, clean) || strpbrk(clean, "*#"))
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
		return a->full == b->full ? 2 * FW89_NUMBER_MAX : a->n;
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
	return fw89_fs_app_path("contacts", "vcf", path, 128);
}

static void set_keys(struct entry *e, const struct fw89_contact *c) {
	for (unsigned i = 0; i < FW89_CONTACT_NUMBERS; i++)
		e->key[i] = key_of(c->numbers[i].number);
}

/* Reads a whole file of ours; with into, its index goes there. -EBADMSG unless it is complete. */
static int scan(int fd, struct entry **into, unsigned *count, uint32_t *end) {
	struct vcard_reader *r = malloc(sizeof(*r));
	struct fw89_contact c;
	struct entry *list = NULL;
	unsigned n = 0, cap = 0;
	int rc;
	if (!r)
		return -ENOMEM;
	vcard_reader_init(r, fd, 0);
	while ((rc = vcard_next(r, &c)) > 0) {
		uint32_t len = r->pos - r->start;
		if (n == FW89_CONTACTS_MAX || len > VCARD_MAX) {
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
			e->len = len & 0xFFF;
			set_keys(e, &c);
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
	if (loaded) {
		off_t size = file_size;
		time_t time = file_time;
		file_seen(path);
		if (size == file_size && time == file_time)
			return 0;
		/* Replaced by a PC, or deleted in Files. Ids given out are of contacts no more. */
		free(cards);
		cards = NULL;
		ncards = 0;
		loaded = false;
		generation++;
	}
	int fd = fw89_fs_open(path, complete, NULL);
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

/* The card at off of an open file. */
static int read_card(int fd, uint32_t off, struct fw89_contact *out) {
	if (lseek(fd, (off_t)off, SEEK_SET) < 0)
		return -errno;
	struct vcard_reader *r = malloc(sizeof(*r));
	if (!r)
		return -ENOMEM;
	vcard_reader_init(r, fd, off);
	int rc = vcard_next(r, out);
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

int fw89_contact_get(uint32_t id, struct fw89_contact *out) {
	int rc = load();
	if (rc)
		return rc;
	const struct entry *e = by_id(id);
	if (!e)
		return -ENOENT;
	int fd = store_open();
	if (fd < 0)
		return fd;
	rc = read_card(fd, e->off, out);
	close(fd);
	out->id = id;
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

static bool found(const struct fw89_contact *c, const char *query, bool numbers) {
	bool word = true;
	for (const char *s = c->name; *s; s++) {
		if (word && starts(s, query))
			return true;
		word = strchr(" -.,(\"'/", *s) != NULL;
	}
	for (unsigned i = 0; numbers && i < FW89_CONTACT_NUMBERS; i++)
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
	struct vcard_reader *r = malloc(sizeof(*r));
	if (!r) {
		close(fd);
		return -ENOMEM;
	}
	bool numbers = strlen(query) >= 3 && !query[strspn(query, "0123456789")];
	unsigned n = 0;
	struct fw89_contact c;
	vcard_reader_init(r, fd, 0);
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

int fw89_contact_find(const char *number, char *name, size_t len, uint32_t *id) {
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
	for (unsigned i = 0; i < ncards && score < 2 * FW89_NUMBER_MAX; i++) {
		const struct entry *e = &cards[i];
		unsigned fits = 0;
		for (unsigned k = 0; k < FW89_CONTACT_NUMBERS; k++)
			fits += key_fits(key, e->key[k]);
		if (!fits)
			continue;
		if (fd < 0 && (fd = store_open()) < 0)
			return fd;
		if ((rc = read_card(fd, e->off, &c)))
			break;
		unsigned mine = 0;
		for (unsigned k = 0; k < FW89_CONTACT_NUMBERS; k++) {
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
	return fw89_fs_write(o->u, data, len);
}

static int copy(struct output *o, int fd, uint32_t off, uint32_t len) {
	char buf[512];
	if (lseek(fd, (off_t)off, SEEK_SET) < 0)
		return -errno;
	while (len) {
		ssize_t n = read(fd, buf, len < sizeof(buf) ? len : sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n ? -errno : -EIO;
		int rc = emit(o, buf, (size_t)n);
		if (rc)
			return rc;
		len -= (uint32_t)n;
	}
	return 0;
}

static int put_card(struct output *o, struct entry *e, const struct fw89_contact *c) {
	char buf[VCARD_MAX];
	int len = vcard_write(c, buf, sizeof(buf));
	if (len < 0)
		return len;
	e->len = (unsigned)len & 0xFFF;
	return emit(o, buf, (size_t)len);
}

/*
 * Writes the file of list's cards and makes list the index; frees it on an error. The cards come
 * from the present file, from fd at their offsets, or from c.
 */
static int replace(struct entry *list, unsigned n, int fd, const struct fw89_contact *c) {
	char path[128], end[40];
	struct output o = {0};
	int own = -1, rc = store_path(path);
	if (!rc && ncards && (own = store_open()) < 0)
		rc = own;
	if (!rc && !(o.u = fw89_fs_begin(path)))
		rc = -errno;
	for (unsigned i = 0; !rc && i < n;) {
		struct entry *e = &list[i];
		uint32_t off = e->off;
		if (e->from == FROM_FILE) {
			uint32_t len = 0;
			/* Neighbours stay neighbours: one copy for a run of them. */
			while (i < n && list[i].from == FROM_FILE && list[i].off == off + len) {
				list[i].off = o.pos + len;
				len += list[i++].len;
			}
			rc = copy(&o, own, off, len);
			continue;
		}
		struct fw89_contact *read = NULL;
		if (e->from == FROM_IMPORT) {
			read = malloc(sizeof(*read));
			rc = read ? read_card(fd, off, read) : -ENOMEM;
		}
		e->off = o.pos;
		if (!rc)
			rc = put_card(&o, e, read ? read : c);
		e->from = FROM_FILE;
		free(read);
		i++;
	}
	if (own >= 0)
		close(own);
	uint32_t cards_len = o.pos;
	if (!rc) {
		int len = snprintf(end, sizeof(end), VCARD_END_MARK "%u:%08lx\r\n", n, (unsigned long)o.crc);
		rc = emit(&o, end, (size_t)len);
	}
	if (o.u && rc)
		fw89_fs_abort(o.u);
	else if (o.u)
		rc = fw89_fs_commit(o.u);
	if (rc) {
		free(list);
		return rc;
	}
	free(cards);
	cards = list;
	ncards = n;
	cards_end = cards_len;
	file_seen(path);
	generation++;
	return 0;
}

static bool field_ok(const char *s, size_t cap) {
	return strnlen(s, cap) < cap;
}

static int check(const struct fw89_contact *c) {
	char number[FW89_NUMBER_MAX + 1];
	if (!field_ok(c->name, sizeof(c->name)) || !field_ok(c->email, sizeof(c->email)) ||
	        !field_ok(c->note, sizeof(c->note)) || !c->name[strspn(c->name, " ")])
		return -EINVAL;
	for (unsigned i = 0; i < FW89_CONTACT_NUMBERS; i++)
		if (!field_ok(c->numbers[i].number, sizeof(c->numbers[i].number)) ||
		        c->numbers[i].kind >= FW89_NUMBER_KINDS ||
		        (c->numbers[i].number[0] && !vcard_number(c->numbers[i].number, number)))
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
		if ((rc = read_card(fd, cards[mid].off, &c)))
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
	int rc = check(c);
	if (!rc)
		rc = load();
	if (rc)
		return rc;
	const struct entry *old = by_id(c->id);
	if (c->id != NO_ID && !old)
		return -ENOENT;
	if (!old && ncards == FW89_CONTACTS_MAX)
		return -E2BIG;
	unsigned at, n = 0;
	if ((rc = place(c->name, &at)))
		return rc;
	struct entry *list = malloc((ncards + 1) * sizeof(*list));
	if (!list)
		return -ENOMEM;
	struct entry e = {.id = old ? old->id : new_id(), .from = FROM_MEMORY};
	set_keys(&e, c);
	for (unsigned i = 0; i <= ncards; i++) {
		if (i == at)
			list[n++] = e;
		if (i < ncards && &cards[i] != old)
			list[n++] = cards[i];
	}
	rc = replace(list, n, -1, c);
	if (!rc)
		c->id = e.id;
	return rc;
}

int fw89_contact_delete(uint32_t id) {
	int rc = load();
	if (rc)
		return rc;
	const struct entry *old = by_id(id);
	if (!old)
		return -ENOENT;
	struct entry *list = malloc(ncards * sizeof(*list));
	if (!list)
		return -ENOMEM;
	unsigned n = 0;
	for (unsigned i = 0; i < ncards; i++)
		if (&cards[i] != old)
			list[n++] = cards[i];
	return replace(list, n, -1, NULL);
}

/* --- Files -------------------------------------------------------------------------------- */

struct named {
	char *name;
	struct entry e;
};

static int by_name(const void *a, const void *b) {
	const struct named *x = a, *y = b;
	int c = tx_collate(x->name, y->name);
	if (c)
		return c;
	if (x->e.from != y->e.from)
		return x->e.from < y->e.from ? -1 : 1;
	return x->e.off < y->e.off ? -1 : x->e.off > y->e.off;
}

static bool same_contact(const struct fw89_contact *a, const struct fw89_contact *b) {
	for (unsigned i = 0; i < FW89_CONTACT_NUMBERS; i++)
		if (strcmp(a->numbers[i].number, b->numbers[i].number))
			return false;
	return !strcmp(a->name, b->name) && !strcmp(a->email, b->email) && !strcmp(a->note, b->note);
}

static int add_named(struct named **list, unsigned *n, unsigned *cap, const char *name,
        const struct entry *e) {
	if (*n == *cap) {
		struct named *more = realloc(*list, (*cap + 64) * sizeof(*more));
		if (!more)
			return -ENOMEM;
		*list = more;
		*cap += 64;
	}
	char *copy_of = strdup(name);
	if (!copy_of)
		return -ENOMEM;
	(*list)[(*n)++] = (struct named){copy_of, *e};
	return 0;
}

static int collect(int fd, bool import, struct named **list, unsigned *n, unsigned *cap,
        struct fw89_contact_import *out) {
	struct vcard_reader *r = malloc(sizeof(*r));
	struct fw89_contact c;
	unsigned count = 0;
	int rc;
	if (!r)
		return -ENOMEM;
	vcard_reader_init(r, fd, 0);
	while ((rc = vcard_next(r, &c)) > 0 || (import && rc == -EBADMSG)) {
		if (rc < 0) {
			out->failed++;
			continue;
		}
		struct entry e = {.off = r->start, .from = FROM_IMPORT};
		if (!import) {
			e = cards[count];
		} else {
			set_keys(&e, &c);
			out->cut += r->cut;
			/* Far more than fit, whatever turns out to be known already. */
			if (count == 2 * FW89_CONTACTS_MAX) {
				rc = -E2BIG;
				break;
			}
		}
		count++;
		if ((rc = add_named(list, n, cap, c.name, &e)))
			break;
	}
	free(r);
	return rc;
}

/* Drops the imported cards that are there already; a card is compared with the few before it that
   have the same name. */
static int drop_known(struct named *list, unsigned *n, int own, int fd, unsigned *known) {
	struct fw89_contact *c = malloc(2 * sizeof(*c));
	unsigned kept = 0;
	int rc = c ? 0 : -ENOMEM;
	for (unsigned i = 0; i < *n; i++) {
		bool same = false;
		if (!rc && list[i].e.from == FROM_IMPORT) {
			bool have = false;
			for (unsigned k = kept; !rc && !same && k > 0 && kept - k < 8; k--) {
				struct named *b = &list[k - 1];
				if (strcmp(b->name, list[i].name))
					break;
				if (!have)
					rc = read_card(fd, list[i].e.off, &c[0]);
				have = true;
				if (!rc)
					rc = read_card(b->e.from == FROM_IMPORT ? fd : own, b->e.off, &c[1]);
				same = !rc && same_contact(&c[0], &c[1]);
			}
		}
		if (same) {
			free(list[i].name);
			(*known)++;
		} else {
			list[kept++] = list[i];
		}
	}
	*n = kept;
	free(c);
	return rc;
}

int fw89_contact_import(const char *path, struct fw89_contact_import *out) {
	memset(out, 0, sizeof(*out));
	int rc = load();
	if (rc)
		return rc;
	int fd = open(path, O_RDONLY | O_CLOEXEC), own = -1;
	if (fd < 0)
		return -errno;
	struct named *all = NULL;
	struct entry *list = NULL;
	unsigned n = 0, cap = 0, before = ncards;
	struct stat st;
	if (fstat(fd, &st))
		rc = -errno;
	else if (!S_ISREG(st.st_mode))
		rc = -EBADMSG;
	else if (st.st_size > IMPORT_MAX)
		rc = -EFBIG;
	if (!rc && ncards && (own = store_open()) < 0)
		rc = own;
	if (!rc && own >= 0)
		rc = collect(own, false, &all, &n, &cap, out);
	if (!rc && n != before)
		rc = -EBADMSG;
	if (!rc)
		rc = collect(fd, true, &all, &n, &cap, out);
	if (!rc && n == before)
		rc = -EBADMSG;
	if (!rc) {
		qsort(all, n, sizeof(*all), by_name);
		rc = drop_known(all, &n, own, fd, &out->known);
	}
	if (!rc && n > FW89_CONTACTS_MAX)
		rc = -E2BIG;
	if (own >= 0)
		close(own);
	if (!rc && n > before && !(list = malloc(n * sizeof(*list))))
		rc = -ENOMEM;
	for (unsigned i = 0; i < n; i++) {
		if (list) {
			list[i] = all[i].e;
			if (list[i].from == FROM_IMPORT)
				list[i].id = new_id();
		}
		free(all[i].name);
	}
	free(all);
	if (list)
		rc = replace(list, n, fd, NULL);
	close(fd);
	if (!rc)
		out->added = n - before;
	return rc;
}

int fw89_contact_export(const char *path) {
	int rc = load();
	if (rc)
		return rc;
	if (!ncards)
		return -ENOENT;
	int fd = store_open();
	if (fd < 0)
		return fd;
	struct output o = {.u = fw89_fs_begin(path)};
	if (!o.u) {
		rc = -errno;
		close(fd);
		return rc;
	}
	rc = copy(&o, fd, 0, cards_end);
	close(fd);
	if (rc)
		fw89_fs_abort(o.u);
	else
		rc = fw89_fs_commit(o.u);
	return rc ? rc : (int)ncards;
}

int fw89_contact_set_aside(char *path, size_t len) {
	char from[128], name[24], to[128];
	int rc = load();
	if (rc != -EBADMSG)
		return rc ? rc : -EINVAL;
	if ((rc = store_path(from)))
		return rc;
	for (unsigned i = 1; i < 100; i++) {
		snprintf(name, sizeof(name), "damaged-%u.vcf", i);
		if ((rc = fw89_fs_app_path("contacts", name, to, sizeof(to))))
			return rc;
		if (!access(to, F_OK))
			continue;
		if (rename(from, to))
			return -errno;
		snprintf(path, len, "%s", to);
		generation++;
		return 0;
	}
	return -EEXIST;
}
