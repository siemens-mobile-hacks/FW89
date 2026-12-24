/* SPDX-License-Identifier: MIT */
/*
 * The contacts (sdk/src/contacts.c, vcard.c): reading vCards of other programs, the store over
 * restarts, cuts and damage, whose number is whose, import and export.
 *
 *   test_contacts WORKDIR
 *
 * A "restart" is contacts.c's state set back, which is why it is included.
 */
#include "../../../sdk/src/contacts.c"

#include <fw89/settings.h>

#include "sdk_port.h"

static int failures;
static char work[200];
static int32_t legacy;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

const char *sdk_port_apps_dir(void) {
	return work;
}

int fw89_sys_get(int id, int32_t *value) {
	CHECK(id == FW89_SYS_LEGACY_CP1251);
	*value = legacy;
	return 0;
}

/* Thousands of files are replaced here; the order of the writes is test_safefile's business. */
int fsync(int fd) {
	(void)fd;
	return 0;
}

static void restart(void) {
	free(cards);
	cards = NULL;
	ncards = 0;
	loaded = false;
	last_id = 0;
}

static const char *file(const char *name) {
	static char path[2][260];
	static unsigned i;
	i = !i;
	snprintf(path[i], sizeof(path[i]), "%s/%s", work, name);
	return path[i];
}

static void write_file(const char *path, const void *data, size_t len) {
	FILE *f = fopen(path, "wb");
	if (!f)
		abort();
	CHECK(fwrite(data, 1, len, f) == len);
	fclose(f);
}

static size_t read_file(const char *path, char *buf, size_t cap) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	size_t n = fread(buf, 1, cap, f);
	fclose(f);
	return n;
}

static void clean(void) {
	char cmd[500];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	if (system(cmd))
		abort();
	restart();
}

/* The cards of a text: the first into c, the last result returned. */
static int parse(const char *text, struct fw89_contact *c, bool *cut) {
	const char *path = file("parse.vcf");
	write_file(path, text, strlen(text));
	int fd = open(path, O_RDONLY);
	struct vcard_reader r;
	vcard_reader_init(&r, fd, 0);
	int rc = vcard_next(&r, c);
	if (cut)
		*cut = r.cut;
	close(fd);
	return rc;
}

static void reading(void) {
	struct fw89_contact c;
	bool cut;
	CHECK(parse("BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Anna \r\n Smith\r\nN:Smith;Anna;;;\r\n"
	            "item1.TEL;TYPE=CELL,VOICE;type=pref:+7 (916) 123-45-67\r\n"
	            "TEL;TYPE=WORK:8.495.1234567 p12\r\nTEL;HOME:tel:112;ext=5\r\n"
	            "EMAIL;TYPE=INTERNET:anna@example.org\r\nNOTE:One\\, two\\nthree\\;\r\n"
	            "END:VCARD\r\n", &c, &cut) == 1);
	CHECK(!strcmp(c.name, "Anna Smith") && !cut);
	CHECK(!strcmp(c.numbers[0].number, "+79161234567") && c.numbers[0].kind == FW89_NUMBER_MOBILE);
	CHECK(!strcmp(c.numbers[1].number, "84951234567") && c.numbers[1].kind == FW89_NUMBER_WORK);
	CHECK(!strcmp(c.numbers[2].number, "112") && c.numbers[2].kind == FW89_NUMBER_HOME);
	CHECK(!strcmp(c.email, "anna@example.org") && !strcmp(c.note, "One, two\nthree;"));

	/* 2.1 of old phones: quoted-printable with soft breaks, a declared code page, no FN. */
	CHECK(parse("BEGIN:VCARD\nVERSION:2.1\n"
	            "N;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:=D0=98=D0=B2=D0=B0=\n=D0=BD=D0=BE=D0=B2;"
	            "=D0=9F=D1=91=D1=82=D1=80\nTEL;CELL:+375291234567\nEND:VCARD\n", &c, NULL) == 1);
	CHECK(!strcmp(c.name, "Пётр Иванов"));
	CHECK(parse("BEGIN:VCARD\nFN;CHARSET=windows-1251;ENCODING=QUOTED-PRINTABLE:=C0=ED=ED=E0\n"
	            "END:VCARD\n", &c, NULL) == 1 && !strcmp(c.name, "Анна"));
	/* No charset and not UTF-8: the phone's setting for such text. */
	legacy = 1;
	CHECK(parse("BEGIN:VCARD\nFN:\xC0\xED\xED\xE0\nEND:VCARD\n", &c, NULL) == 1 &&
	        !strcmp(c.name, "Анна"));
	legacy = 0;
	CHECK(parse("BEGIN:VCARD\nFN:Ren\xE9\nEND:VCARD\n", &c, NULL) == 1 && !strcmp(c.name, "René"));

	/* A byte order mark, a nested card, a photo longer than a line, four numbers. */
	char big[9000];
	int n = snprintf(big, sizeof(big), "\xEF\xBB\xBF" "BEGIN:VCARD\nAGENT:\nBEGIN:VCARD\nFN:Other\n"
	                                   "TEL:1\nEND:VCARD\nPHOTO;ENCODING=b:");
	for (unsigned i = 0; i < 100; i++)
		n += snprintf(big + n, sizeof(big) - (size_t)n,
		        "%.*s\n ", 70, "QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVphYmNkZWZnaGlqa2xtbm9wcXJzdHV2d3h5eg");
	snprintf(big + n, sizeof(big) - (size_t)n,
	        "\nFN:Boss\nTEL:100\nTEL:200\nTEL:100\nTEL:300\nTEL:400\nEND:VCARD\n");
	CHECK(parse(big, &c, &cut) == 1 && !strcmp(c.name, "Boss") && cut);
	CHECK(!strcmp(c.numbers[2].number, "300"));

	/* Names from what there is. */
	CHECK(parse("BEGIN:VCARD\nORG:ACME;Sales\nEND:VCARD\n", &c, NULL) == 1 && !strcmp(c.name, "ACME"));
	CHECK(parse("BEGIN:VCARD\nTEL:123456\nEND:VCARD", &c, NULL) == 1 && !strcmp(c.name, "123456"));
	CHECK(parse("BEGIN:VCARD\nTEL:letters\nEND:VCARD\n", &c, &cut) == -EBADMSG && cut);
	CHECK(parse("BEGIN:VCARD\nFN:Cut", &c, NULL) == -EBADMSG);
	CHECK(parse("", &c, NULL) == 0 && parse("hello\n", &c, NULL) == 0);

	/* Text cut to its field ends with a whole character. */
	n = snprintf(big, sizeof(big), "BEGIN:VCARD\nFN:x");
	for (unsigned i = 0; i < 1500; i++)
		n += snprintf(big + n, sizeof(big) - (size_t)n, "ж");
	snprintf(big + n, sizeof(big) - (size_t)n, "\nEND:VCARD\n");
	CHECK(parse(big, &c, NULL) == 1 && strlen(c.name) == 95 && tx_utf8_valid(c.name, 95));
}

static uint32_t add(const char *name, const char *number) {
	struct fw89_contact c = {0};
	snprintf(c.name, sizeof(c.name), "%s", name);
	snprintf(c.numbers[0].number, sizeof(c.numbers[0].number), "%s", number);
	CHECK(fw89_contact_save(&c) == 0 && c.id);
	return c.id;
}

static bool order(const char *want) {
	uint32_t ids[20];
	char got[400] = "";
	int n = fw89_contact_search(NULL, ids, 20);
	for (int i = 0; i < n; i++) {
		struct fw89_contact c;
		CHECK(!fw89_contact_get(ids[i], &c));
		strcat(strcat(got, c.name), ",");
	}
	if (strcmp(got, want))
		fprintf(stderr, "order: %s\n", got);
	return !strcmp(got, want);
}

static void storing(void) {
	struct fw89_contact c = {0}, d;
	clean();
	CHECK(fw89_contact_count() == 0 && fw89_contact_save(&c) == -EINVAL);
	uint32_t boris = add("Борис", "+79161234567");
	add("анна", "100");
	add("Zoe", "200");
	add("Émile", "300");
	CHECK(order("Émile,Zoe,анна,Борис,"));
	strcpy(c.name, "All; of\\it, \"quoted\"");
	strcpy(c.email, "a@b");
	strcpy(c.note, "line\nline; and, more\\");
	for (unsigned i = 0; i < 3; i++) {
		snprintf(c.numbers[i].number, 33, "+%u00", i + 1);
		c.numbers[i].kind = (uint8_t)(i + 1);
	}
	CHECK(!fw89_contact_save(&c));
	restart();
	CHECK(fw89_contact_count() == 5);
	uint32_t ids[5];
	CHECK(fw89_contact_search("", ids, 5) == 5 && !fw89_contact_get(ids[0], &d));
	d.id = c.id;
	CHECK(!memcmp(&c, &d, sizeof(c)));

	/* Renamed: moves in the list and keeps its id. */
	boris = ids[4];
	CHECK(!fw89_contact_get(boris, &d));
	strcpy(d.name, "Bob");
	uint32_t before = fw89_contact_generation();
	CHECK(!fw89_contact_save(&d) && d.id == boris && fw89_contact_generation() != before);
	CHECK(order("All; of\\it, \"quoted\",Bob,Émile,Zoe,анна,"));
	CHECK(!fw89_contact_delete(boris) && fw89_contact_delete(boris) == -ENOENT);
	CHECK(fw89_contact_get(boris, &d) == -ENOENT);
	restart();
	CHECK(fw89_contact_count() == 4);
	while (fw89_contact_search("", ids, 5) > 0)
		CHECK(!fw89_contact_delete(ids[0]));
	restart();
	CHECK(fw89_contact_count() == 0);

	strcpy(d.name, "\xFF");
	d.id = 0;
	CHECK(fw89_contact_save(&d) == -EILSEQ);
	strcpy(d.name, "x");
	strcpy(d.numbers[1].number, "12a");
	CHECK(fw89_contact_save(&d) == -EINVAL);

	/* The longest contact, every byte escaped. */
	memset(&c, 0, sizeof(c));
	memset(c.name, ';', sizeof(c.name) - 1);
	memset(c.email, ',', sizeof(c.email) - 1);
	memset(c.note, '\\', sizeof(c.note) - 1);
	for (unsigned i = 0; i < 3; i++) {
		memset(c.numbers[i].number, '1', FW89_NUMBER_MAX);
		c.numbers[i].number[0] = (char)('1' + i);
	}
	CHECK(!fw89_contact_save(&c));
	restart();
	CHECK(fw89_contact_search("", ids, 5) == 1 && !fw89_contact_get(ids[0], &d));
	d.id = c.id;
	CHECK(!memcmp(&c, &d, sizeof(c)));
}

static void cuts(void) {
	static char data[8192], tmp[8192];
	struct fw89_contact c;
	uint32_t ids[4];
	char path[260], tmp_path[300], aside[128];
	clean();
	add("One", "1111111");
	add("Two", "2222222");
	snprintf(path, sizeof(path), "%s", file("contacts.vcf"));
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
	size_t n = read_file(path, data, sizeof(data));
	CHECK(n > 100 && n < sizeof(data));

	/* A replace cut before its rename: the .tmp counts only when it is whole. */
	for (size_t len = 0; len <= n; len++) {
		restart();
		remove(path);
		write_file(tmp_path, data, len);
		/* The last line may lack its line end. */
		CHECK(fw89_contact_count() == (len + 2 >= n ? 2 : 0));
		remove(tmp_path);
	}

	/* Damage: nothing is written over, and what is readable can be brought back. */
	for (size_t at = 0; at < n - 2; at++) {
		memcpy(tmp, data, n);
		tmp[at] ^= 1;
		write_file(path, tmp, n);
		restart();
		if (fw89_contact_count() != -EBADMSG) {
			/* Only the case of the CRC's own digits or the mark's sign can't be told. */
			fprintf(stderr, "byte %zu not noticed\n", at);
			failures++;
			continue;
		}
		memset(&c, 0, sizeof(c));
		strcpy(c.name, "New");
		CHECK(fw89_contact_save(&c) == -EBADMSG && fw89_contact_delete(1) == -EBADMSG);
		CHECK(fw89_contact_find("1111111", NULL, 0, NULL) == -EBADMSG);
		static char after[8192];
		CHECK(read_file(path, after, sizeof(after)) == n && !memcmp(after, tmp, n));
	}
	CHECK(fw89_contact_set_aside(aside, sizeof(aside)) == 0);
	CHECK(fw89_contact_count() == 0 && fw89_contact_set_aside(aside, sizeof(aside)) == -EINVAL);
	add("New", "3333333");
	struct fw89_contact_import in;
	CHECK(!fw89_contact_import(aside, &in) && in.added == 2 && fw89_contact_count() == 3);
	write_file(path, "", 0);
	restart();
	CHECK(fw89_contact_search("", ids, 4) == -EBADMSG);
	char second[128];
	CHECK(!fw89_contact_set_aside(second, sizeof(second)) && strcmp(second, aside));
}

static const char *who(const char *number) {
	static char name[97];
	uint32_t id;
	int rc = fw89_contact_find(number, name, sizeof(name), &id);
	CHECK(rc >= 0 && (rc == 1) == (id != 0) && (rc == 1) == (name[0] != 0));
	return name;
}
#define WHO(number, name) CHECK(!strcmp(who(number), name))

static void finding(void) {
	clean();
	WHO("+79161234567", "");
	add("Russia", "+7 916 123-45-67");
	WHO("+79161234567", "Russia");
	WHO("8 (916) 1234567", "Russia");
	WHO("9161234567", "Russia");
	WHO("1234567", "Russia");
	WHO("234567", "");
	WHO("+19161234567", "");
	WHO("+375161234567", "");
	WHO("0079161234567", "Russia");
	add("Local", "1234567");
	WHO("+79161234567", "Russia");
	WHO("+74951234567", "Local");
	WHO("1234567", "Local");
	add("Germany", "0171 2345678");
	WHO("+491712345678", "Germany");
	WHO("+431812345678", "");
	add("US", "+1 916 765 4321");
	WHO("8167654321", "");
	WHO("9167654321", "US");
	WHO("19167654321", "US");
	add("Minsk", "80291112233");
	WHO("+375291112233", "Minsk");
	add("Vilnius", "861234567");
	WHO("+37061234567", "Vilnius");
	add("Short", "0611");
	WHO("0611", "Short");
	WHO("+790611", "");
	WHO("5550611", "");
	add("Code", "*100#");
	WHO("*100#", "");
	WHO("Bank1234567", "");
	WHO("", "");
	CHECK(fw89_contact_find(NULL, NULL, 0, NULL) == 0);

	/* A short form that fits two people is nobody's; each full number is still its own. */
	add("City A", "+7 495 5556677");
	add("City B", "+7 812 5556677");
	WHO("5556677", "");
	WHO("+74955556677", "City A");
	WHO("88125556677", "City B");

	uint32_t ids[20];
	CHECK(fw89_contact_search("4489", ids, 20) == 0);
	CHECK(fw89_contact_search("2489", ids, 20) == 2); /* c-i-t-y */
	CHECK(fw89_contact_search("ci", ids, 1) == 2);
	CHECK(fw89_contact_search("b", ids, 20) == 1); /* the second word */
	CHECK(fw89_contact_search("555", ids, 20) == 2 && fw89_contact_search("55", ids, 20) == 0);
	add("Щербаков Ёж", "7");
	CHECK(fw89_contact_search("83", ids, 20) == 1 && fw89_contact_search("33", ids, 20) == 1);
	CHECK(fw89_contact_search("ещ", ids, 20) == 0 && fw89_contact_search("ЕЖ", ids, 20) == 1);
}

/* The file changed behind the store: by a PC, or deleted. */
static void replaced(void) {
	static char data[2048];
	struct fw89_contact c;
	clean();
	add("Old", "1111111");
	const char *path = file("contacts.vcf");
	size_t n = read_file(path, data, sizeof(data));
	uint32_t second = add("Older", "2222222");
	uint32_t before = fw89_contact_generation();
	write_file(path, data, n);
	CHECK(fw89_contact_count() == 1 && fw89_contact_generation() != before);
	CHECK(fw89_contact_get(second, &c) == -ENOENT);
	add("New", "3333333");
	CHECK(order("New,Old,"));
	remove(path);
	CHECK(fw89_contact_count() == 0);
	add("Alone", "4");
	restart();
	CHECK(order("Alone,"));
}

static void files(void) {
	struct fw89_contact_import in;
	uint32_t ids[20];
	clean();
	add("Anna", "100");
	const char *path = file("in.vcf");
	const char text[] = "BEGIN:VCARD\nFN:Anna\nTEL;CELL:100\nEND:VCARD\n"
	                    "BEGIN:VCARD\nFN:Anna\nTEL:101\nEND:VCARD\n"
	                    "BEGIN:VCARD\nFN:Broken\nBEGIN:VCARD\nFN:Zed\nTEL:1\nTEL:2\nTEL:3\nTEL:4\nEND:VCARD\n"
	                    "BEGIN:VCARD\nEND:VCARD\nBEGIN:VCARD\nFN:Zed\nTEL:1\nTEL:2\nTEL:3\nEND:VCARD\n"
	                    "BEGIN:VCARD\nFN:Aaron\nEND:VCARD\n";
	write_file(path, text, sizeof(text) - 1);
	CHECK(!fw89_contact_import(path, &in));
	CHECK(in.added == 3 && in.known == 2 && in.failed == 2 && in.cut == 1);
	CHECK(order("Aaron,Anna,Anna,Zed,"));
	CHECK(fw89_contact_search("", ids, 20) == 4 && ids[0] != ids[1] && ids[1] != ids[3]);
	uint32_t before = fw89_contact_generation();
	CHECK(!fw89_contact_import(path, &in) && !in.added && fw89_contact_generation() == before);
	restart();
	CHECK(order("Aaron,Anna,Anna,Zed,"));

	/* Out and in again: the same contacts. */
	const char *out = file("out.vcf");
	CHECK(fw89_contact_export(out) == 4);
	static char data[4096];
	size_t n = read_file(out, data, sizeof(data) - 1);
	data[n] = 0;
	CHECK(!strstr(data, "X-FW89") && !strcmp(data + n - 11, "END:VCARD\r\n"));
	CHECK(!fw89_contact_import(out, &in) && in.known == 4 && !in.added);
	clean();
	CHECK(fw89_contact_export(file("none.vcf")) == -ENOENT);
	CHECK(fw89_contact_import(file("missing.vcf"), &in) == -ENOENT);
	CHECK(fw89_contact_import(work, &in) == -EBADMSG);
	write_file(file("text.vcf"), "no cards\n", 9);
	CHECK(fw89_contact_import(file("text.vcf"), &in) == -EBADMSG);

	/* The limit: all or nothing. */
	path = file("many.vcf");
	FILE *f = fopen(path, "w");
	for (unsigned i = 0; f && i < FW89_CONTACTS_MAX; i++)
		fprintf(f, "BEGIN:VCARD\nFN:Person %u\nTEL:+7916%07u\nEND:VCARD\n", i, i * 7919 % 10000000);
	if (f)
		fclose(f);
	uint32_t anna = add("Anna", "100");
	CHECK(fw89_contact_import(path, &in) == -E2BIG && fw89_contact_count() == 1);
	CHECK(!fw89_contact_delete(anna));
	CHECK(!fw89_contact_import(path, &in) && in.added == FW89_CONTACTS_MAX);
	struct fw89_contact c = {.name = "One more"};
	CHECK(fw89_contact_save(&c) == -E2BIG);
	WHO("+79160007919", "Person 1");
	restart();
	CHECK(fw89_contact_count() == FW89_CONTACTS_MAX);
	WHO("89160015838", "Person 2");
}

/* Damaged and random cards: no crash, and whatever is imported is stored and read back. */
static void mangled(void) {
	static const char seed_text[] =
	        "BEGIN:VCARD\r\nVERSION:2.1\r\nN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:=D0=98=\r\n=D0=B2;A\r\n"
	        "FN:Иван \r\n Петров\r\nTEL;TYPE=\"cell,work\";PREF:+7 916 1234567\r\nitem.EMAIL:a\\,b@c\r\n"
	        "NOTE;CHARSET=WINDOWS-1251:\xC0\\n\xC1\\\r\nEND:VCARD\r\nBEGIN:VCARD\r\nFN:B\r\nAGENT:\r\n"
	        "BEGIN:VCARD\r\nEND:VCARD\r\nEND:VCARD\r\n" VCARD_END_MARK "2:00000000\r\n";
	static const char bits[] = "=;:\\\r\n \t\",.\0\xD0\x80\xFF+*";
	static char data[sizeof(seed_text) * 2];
	srand(1);
	for (unsigned round = 0; round < 1000; round++) {
		size_t n = sizeof(seed_text) - 1;
		memcpy(data, seed_text, n);
		for (int k = rand() % 12; k >= 0; k--) {
			size_t at = (size_t)rand() % n;
			switch (rand() % 4) {
				case 0:
					data[at] = (char)rand();
					break;
				case 1:
					data[at] = bits[(size_t)rand() % (sizeof(bits) - 1)];
					break;
				case 2: {
					size_t len = (size_t)rand() % (n - at);
					if (len < n / 2) {
						memmove(data + at, data + at + len, n - at - len);
						n -= len;
					}
					break;
				}
				default: {
					size_t len = (size_t)rand() % 40;
					if (at + len <= n && n + len <= sizeof(data)) {
						memmove(data + at + len, data + at, n - at);
						n += len;
					}
				}
			}
			if (n < 10)
				break;
		}
		if (round % 100 == 0)
			clean();
		const char *path = file("bad.vcf");
		write_file(path, data, n);
		struct fw89_contact_import in;
		int before = fw89_contact_count(), rc = fw89_contact_import(path, &in);
		CHECK(rc == 0 || rc == -EBADMSG);
		int count = fw89_contact_count();
		CHECK(count == before + (rc ? 0 : (int)in.added));
		restart();
		CHECK(fw89_contact_count() == count);
		/* The same bytes as the phone's own file. */
		write_file(file("own.vcf"), data, n);
		CHECK(!complete(file("own.vcf"), NULL));
	}
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	snprintf(work, sizeof(work), "%s", argv[1]);
	clean();
	reading();
	storing();
	cuts();
	finding();
	replaced();
	files();
	mangled();
	restart();
	printf("test_contacts: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
