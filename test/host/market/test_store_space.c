/* SPDX-License-Identifier: MIT */
/* The app store's search for room in the apps area (find_run() in lib/appstore) against its plain
 * definition on random page maps, and its time where many apps were replaced: a plan that takes
 * longer than the watchdog waits switches the phone off at every start. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "appstore.c"

#define START 0xa0800000u

static uint8_t status[4096];
static uint32_t page_addr[4096];

/* The blocks to erase for the run at FIRST, or ~0 if it can't be used. */
static unsigned cost_of(const struct space *sp, const struct appstore_span *span, unsigned first,
        unsigned pages, unsigned span_first) {
	unsigned block = span->block / APPSTORE_PAGE, cost = 0, counted = ~0u;
	for (unsigned p = first; p < first + pages; p++) {
		unsigned b = (p - span_first) / block;
		if (sp->status[p] == PAGE_FREE)
			continue;
		if (sp->status[p] != PAGE_USED)
			return ~0u;
		for (unsigned q = span_first + b * block; q < span_first + (b + 1) * block; q++)
			if (sp->status[q] == PAGE_LIVE || sp->status[q] == PAGE_RESERVED)
				return ~0u;
		cost += b != counted;
		counted = b;
	}
	return cost;
}

static uint32_t plain(const struct appstore *s, const struct space *sp, uint32_t need, uint32_t to,
        unsigned *cost) {
	uint32_t best = 0;
	unsigned first = 0;
	*cost = ~0u;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		const struct appstore_span *span = &s->f.span[k];
		unsigned pages = span->size / APPSTORE_PAGE;
		for (unsigned p = 0; p < pages && !span->readonly; p++) {
			uint32_t a = span->start + p * APPSTORE_PAGE;
			if (a + need > span->start + span->size || a + need > to)
				break;
			unsigned c = cost_of(sp, span, first + p, need / APPSTORE_PAGE, first);
			if (c < *cost) {
				*cost = c;
				best = a;
			}
		}
		first += pages;
	}
	return best;
}

static void random_area(struct appstore *s, struct space *sp) {
	uint32_t at = START;
	s->f.nspans = 1 + rand() % 3;
	sp->pages = 0;
	for (unsigned k = 0; k < s->f.nspans; k++) {
		uint32_t block = 0x8000u << rand() % 4;
		struct appstore_span span = {
		        .start = at, .size = block * (1 + rand() % 12), .block = block};
		span.readonly = rand() % 9 == 0;
		s->f.span[k] = span;
		for (uint32_t a = at; a < at + span.size; a += APPSTORE_PAGE)
			page_addr[sp->pages++] = a;
		at += span.size + (rand() % 2) * 0x100000u;
	}
	int kept = rand() % 100, used = rand() % 101;
	for (unsigned i = 0; i < sp->pages;) {
		uint8_t st = rand() % 100 < kept   ? (rand() % 20 ? PAGE_LIVE : PAGE_RESERVED)
		             : rand() % 100 < used ? PAGE_USED
		                                   : PAGE_FREE;
		for (int run = 1 + rand() % 60; run && i < sp->pages; run--)
			status[i++] = st;
	}
}

int main(void) {
	static struct appstore s;
	struct space sp = {.status = status, .page_addr = page_addr};
	unsigned found = 0, cost, expected;
	for (unsigned seed = 0; seed < 1500; seed++) {
		srand(seed);
		random_area(&s, &sp);
		for (unsigned i = 0; i < 12; i++) {
			uint32_t need = APPSTORE_PAGE * (1 + rand() % (i < 6 ? 60 : 300));
			uint32_t to = rand() % 3 ? NO_END : START + (uint32_t)(rand() % 2000) * APPSTORE_PAGE;
			uint32_t want = plain(&s, &sp, need, to, &expected);
			uint32_t got = find_run(&s, &sp, need, to, &cost);
			if (got != want || cost != expected) {
				printf("seed %u, %x bytes before %x: %x for %u, not %x for %u\n", seed, (unsigned)need,
				        (unsigned)to, (unsigned)got, cost, (unsigned)want, expected);
				return 1;
			}
			found += got != 0;
		}
	}
	assert(found > 2000 && found < 16000);

	s.f.nspans = 1;
	s.f.span[0] = (struct appstore_span){.start = START, .size = 16 << 20, .block = 0x20000};
	sp.pages = 4096;
	for (unsigned i = 0; i < sp.pages; i++) {
		page_addr[i] = START + i * APPSTORE_PAGE;
		status[i] = i % 2048 ? PAGE_USED : PAGE_LIVE;
	}
	clock_t start = clock();
	for (unsigned i = 0; i < 100; i++)
		assert(find_run(&s, &sp, 4 << 20, NO_END, NULL));
	double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
	printf("%u runs found; 100 searches among replaced apps in %.2f s\n", found, seconds);
	assert(seconds < 5);
	return 0;
}
