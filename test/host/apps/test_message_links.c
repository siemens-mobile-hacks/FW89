/* SPDX-License-Identifier: MIT */
/* What Messages offers as "Links and numbers" (apps/messages/links.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "links.h"

static int failed;

/* want: the items as they are written, parted by "|". */
static void finds(const char *text, const char *want) {
	const char *items[LINKS_MAX];
	size_t size = LINKS_SIZE(strlen(text) + 1);
	char *buf = malloc(size), got[2048] = "";
	unsigned n = links_find(text, buf, size, items);
	for (unsigned i = 0; i < n; i++)
		snprintf(got + strlen(got), sizeof(got) - strlen(got), "%s%s", i ? "|" : "", items[i]);
	if (strcmp(got, want)) {
		printf("FAIL \"%s\"\n  got  %s\n  want %s\n", text, got, want);
		failed = 1;
	}
	free(buf);
}

static void dials(const char *item, const char *want) {
	char number[LINKS_DIGITS + 2];
	links_dialled(item, number);
	if (strcmp(number, want)) {
		printf("FAIL %s dials %s, not %s\n", item, number, want);
		failed = 1;
	}
}

int main(void) {
	/* Numbers in groups */
	finds("Call 8 (800) 555-35-35 or +7 916 123-45-67, www.example.org",
	        "8 (800) 555-35-35|+7 916 123-45-67|www.example.org");
	finds("Звоните 8(495)1234567, 8 916 123 45 67 или 8-916-123-45-67.",
	        "8(495)1234567|8 916 123 45 67|8-916-123-45-67");
	finds("Такси (495) 123-45-67; офис 8 (4852) 12-34-56", "(495) 123-45-67|8 (4852) 12-34-56");
	finds("+7(916)123-45-67 +7 (916) 123 45 67", "+7(916)123-45-67|+7 (916) 123 45 67");
	finds("+49 30 1234567, +380 44 123-45-67, +1 (800) 555-3535, +34 612 345 678, +33 6 12 34 56 "
	      "78",
	        "+49 30 1234567|+380 44 123-45-67|+1 (800) 555-3535|+34 612 345 678|+33 6 12 34 56 78");
	finds("800-555-3535 or 123-45-67", "800-555-3535|123-45-67");
	finds("8 800 555 35 35", "8 800 555 35 35");
	finds("(8 916 123-45-67)", "8 916 123-45-67");
	/* In one piece, as ever */
	finds("+79161234567, 89161234567 код 1234, 12", "+79161234567|89161234567|1234");

	/* What follows a number stays apart from it */
	finds("+7 916 123-45-67 10:30", "+7 916 123-45-67");
	finds("+7 916 123-45-67 100 рублей", "+7 916 123-45-67|100");
	finds("8 916 123-45-67 8 916 765-43-21", "8 916 123-45-67|8 916 765-43-21");
	finds("+7 916 123-45-67 +7 916 765-43-21", "+7 916 123-45-67|+7 916 765-43-21");
	finds("+47 22 12 34 56 14:30", "+47 22 12 34 56");
	finds("+49 30 1234567 5 человек", "+49 30 1234567");

	/* Dates, times, sums and lists */
	finds("31.12.2026 10:30", "2026");
	finds("2026-12-31 14:30", "2026");
	finds("2026-12-31 14 часов", "2026");
	finds("31-12-2026 в 18:00-19:00", "2026");
	finds("100 200 300 рублей", "100|200|300");
	finds("100 200 300 rubles", "100|200|300");
	finds("+100 200 300 руб.", "+100|200|300");
	finds("Баланс 1 250 300,50 р. 12 345-67", "250|300|345");
	finds("Сумма 8 500 000 руб., 8 000 000 000", "500|000|000|000|000");
	finds("Комнаты 101-105, 200-3000", "101|105|200|3000");
	finds("Счёт 495 123 45 67", "495|123");
	finds("Card 4276 1234 5678 9012", "4276|1234|5678|9012");
	finds("192.168.100.200", "192|168|100|200");
	finds("8 (800", "800");
	finds("(800) 5", "800");
	finds("+", "");
	finds("8 (", "");

	/* Addresses */
	finds("WWW.Example.org/a?b=1. xwww.no.org http://www.a.org www. (www.b.org)",
	        "WWW.Example.org/a?b=1|http://www.a.org|www.b.org");
	finds("a@www.b.org", "");
	finds("www.пример.рф!", "www.пример.рф");

	dials("8 (800) 555-35-35", "88005553535");
	dials("+7 916 123-45-67", "+79161234567");
	dials("+12345678901234567890", "+12345678901234567890");
	if (!links_is_url("www.a.org") || !links_is_url("https://a") ||
	        links_is_url("+7 916 123-45-67"))
		failed = 1;

	/* The longest texts: items without anything between them, and more than are kept. */
	char text[481];
	for (size_t i = 0; i < sizeof(text) - 1; i++)
		text[i] = "+123"[i % 4];
	text[sizeof(text) - 1] = 0;
	const char *items[LINKS_MAX];
	char *buf = malloc(LINKS_SIZE(sizeof(text)));
	failed |= links_find(text, buf, LINKS_SIZE(sizeof(text)), items) != LINKS_MAX;
	for (size_t i = 0; i < sizeof(text) - 1; i++)
		text[i] = i < 460 ? 'a' : "+123"[i % 4];
	memcpy(text, "www.", 4);
	text[459] = ' ';
	failed |= links_find(text, buf, LINKS_SIZE(sizeof(text)), items) != 6;
	free(buf);
	puts(failed ? "message links: FAIL" : "message links: OK");
	return failed;
}
