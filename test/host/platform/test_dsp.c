/* SPDX-License-Identifier: MIT */
/* platform/dsp's pure parts: SHA-256, the stock-region stream parser and the personalities. */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <board.h>

#include "../lib/check.h"
#include "personality.h"
#include "sha256.h"
#include "stream.h"

static void hex(const char *s, uint8_t *out) {
	for (size_t i = 0; i < SHA256_BYTES; i++) {
		unsigned int v;

		sscanf(s + 2 * i, "%2x", &v);
		out[i] = (uint8_t)v;
	}
}

static void check_sha(const void *data, size_t n, const char *expected) {
	uint8_t got[SHA256_BYTES], want[SHA256_BYTES];

	fw89_sha256(data, n, got);
	hex(expected, want);
	CHECK(memcmp(got, want, SHA256_BYTES) == 0);
}

static void test_sha256(void) {
	static uint8_t million[1000000];
	const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";

	check_sha("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	check_sha("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	check_sha(two, strlen(two), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	memset(million, 'a', sizeof(million));
	check_sha(million, sizeof(million),
	        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
	/* 55, 56 and 64 bytes: the padding boundaries. */
	check_sha(million, 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
	check_sha(million, 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
	check_sha(million, 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
}

/* A stock region: index with one DSP entry at 0x100, records PLOAD 3 words, DLOAD 2, BRANCH. */
static size_t make_region(uint8_t *r, size_t size) {
	static const uint16_t stream[] = {
	        0, 0x0000, 3, 0x1111, 0x2222, 0x3333, 1, 0x61E6, 2, 0xAAAA, 0xBBBB, 2, 0x0020};
	uint32_t offset = 0x100, length = sizeof(stream);

	memset(r, 0xFF, size);
	memcpy(r, "F89S", 4);
	r[4] = 1, r[5] = 0;
	r[6] = 1, r[7] = 0;
	uint8_t *e = r + 0x10;
	memset(e, 0, 0x40);
	memcpy(e, "dsp-stream", 10);
	e[0x10] = 1;
	e[0x12] = 0x01, e[0x13] = 0x08;
	memcpy(e + 0x14, &offset, 4);
	memcpy(e + 0x18, &length, 4);
	e[0x1C] = 0x18, e[0x1D] = 0x3C, e[0x1E] = 0xC8, e[0x1F] = 0xA0;
	memcpy(r + offset, stream, sizeof(stream));
	return offset;
}

struct walk {
	int records;
	uint16_t first[2];
	uint32_t words;
};

static int count(const struct dsp_record *rec, void *arg) {
	struct walk *w = arg;

	if (w->records < 2)
		w->first[w->records] = (uint16_t)(rec->type << 15 | rec->address);
	w->records++;
	w->words += rec->count;
	return 0;
}

static int fail_second(const struct dsp_record *rec, void *arg) {
	(void)rec;
	return ++*(int *)arg == 2 ? -EIO : 0;
}

static void test_stream(void) {
	static uint8_t r[0x400];
	struct dsp_stream s;
	struct walk w = {0};
	size_t at = make_region(r, sizeof(r));

	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), 0);
	CHECK_INT(s.mask, 0x0801);
	CHECK_INT(s.from, 0xA0C83C18);
	CHECK_INT(s.size, 26);
	CHECK_INT(dsp_stream_check(&s, 507), 0);
	CHECK_INT(s.records, 2);
	CHECK_INT(s.words, 5);
	CHECK_INT(s.branch, 0x0020);
	CHECK_INT(dsp_stream_walk(&s, count, &w), 0);
	CHECK_INT(w.records, 2);
	CHECK_INT(w.first[0], 0x0000);
	CHECK_INT(w.first[1], 0x8000 | 0x61E6);
	int calls = 0;
	CHECK_INT(dsp_stream_walk(&s, fail_second, &calls), -EIO);

	uint8_t digest[SHA256_BYTES];
	fw89_sha256(r + at, 26, digest);
	CHECK(memcmp(digest, s.sha256, SHA256_BYTES) == 0);
	uint8_t list[2][SHA256_BYTES] = {{0}};
	CHECK(!dsp_stream_accepted(&s, (const uint8_t (*)[SHA256_BYTES])list, 2));
	memcpy(list[1], digest, SHA256_BYTES);
	CHECK(dsp_stream_accepted(&s, (const uint8_t (*)[SHA256_BYTES])list, 2));
	CHECK(!dsp_stream_accepted(&s, (const uint8_t (*)[SHA256_BYTES])list, 1));

	/* A record above the size limit, a changed byte, a stream without its BRANCH. */
	CHECK_INT(dsp_stream_check(&s, 2), -EBADMSG);
	r[at + 8] ^= 1;
	CHECK_INT(dsp_stream_check(&s, 507), 0);
	CHECK(!dsp_stream_accepted(&s, (const uint8_t (*)[SHA256_BYTES])list, 2));
	s.size -= 4;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);
	s.size += 2;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);

	/* Bad record type, record past the end, PLOAD beyond program RAM, zero count. */
	make_region(r, sizeof(r));
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), 0);
	r[at] = 7;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);
	make_region(r, sizeof(r));
	r[at + 4] = 50;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);
	make_region(r, sizeof(r));
	r[at + 3] = 0x1F, r[at + 2] = 0xFE;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);
	make_region(r, sizeof(r));
	r[at + 4] = 0;
	CHECK_INT(dsp_stream_check(&s, 507), -EBADMSG);

	/* Index: erased, wrong version, entries beyond the region, blob beyond it, no DSP entry. */
	memset(r, 0xFF, sizeof(r));
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), -ENOENT);
	make_region(r, sizeof(r));
	r[4] = 2;
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), -EBADMSG);
	make_region(r, sizeof(r));
	r[6] = 100;
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), -EBADMSG);
	make_region(r, sizeof(r));
	r[0x10 + 0x19] = 0x10;
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), -EBADMSG);
	make_region(r, sizeof(r));
	r[0x10 + 0x10] = 2;
	CHECK_INT(dsp_stream_find(r, sizeof(r), &s), -ENOENT);
	CHECK_INT(dsp_stream_find(r, 8, &s), -ENOENT);
}

static void put_words(uint8_t *at, const uint16_t *w, size_t n) {
	for (size_t i = 0; i < n; i++)
		at[2 * i] = (uint8_t)w[i], at[2 * i + 1] = (uint8_t)(w[i] >> 8);
}

/* RAM boot: the accepted stream wherever the stock firmware version keeps it. */
static void test_search(void) {
	static uint8_t area[0x10000];
	static const uint16_t good[] = {0, 0x0000, 2, 0x1234, 0x5678, 1, 0x61E6, 1, 0xAAAA, 2, 0x0020};
	static const uint16_t other[] = {0, 0x0000, 2, 0x1234, 0x5679, 2, 0x0020};
	static const uint16_t broken[] = {0, 0x0000, 2, 0x1234, 0x5678, 7, 0x0000};
	const size_t at = 0x8002, size = sizeof(good);
	uint8_t accepted[2][SHA256_BYTES] = {{0}};
	const uint8_t (*list)[SHA256_BYTES] = (const uint8_t (*)[SHA256_BYTES])accepted;
	struct dsp_stream s;

	memset(area, 0xFF, sizeof(area));
	memset(area + 0x1000, 0, 0x1000);
	put_words(area + 0x100, other, 7);
	put_words(area + 0x3000, broken, 7);
	put_words(area + at, good, 11);
	fw89_sha256(area + at, size, accepted[1]);

	CHECK_INT(dsp_stream_search(area, sizeof(area), SIZE_MAX, 0x0801, 507, list, 2, &s), 0);
	CHECK(s.data == area + at);
	CHECK_INT(s.size, size);
	CHECK_INT(s.records, 2);
	CHECK_INT(s.mask, 0x0801);
	/* The hint: right, wrong, past the end. */
	CHECK_INT(dsp_stream_search(area, sizeof(area), at, 0x0801, 507, list, 2, &s), 0);
	CHECK(s.data == area + at);
	CHECK_INT(dsp_stream_search(area, sizeof(area), 0x100, 0x0801, 507, list, 2, &s), 0);
	CHECK(s.data == area + at);
	CHECK_INT(dsp_stream_search(area, sizeof(area), sizeof(area), 0x0801, 507, list, 2, &s), 0);
	/* Not accepted, records too long for the boot pipe, cut off by the end of the area. */
	CHECK_INT(dsp_stream_search(area, sizeof(area), at, 0x0801, 507, list, 1, &s), -ENOENT);
	CHECK_INT(dsp_stream_search(area, sizeof(area), at, 0x0801, 1, list, 2, &s), -ENOENT);
	CHECK_INT(dsp_stream_search(area, at + size - 2, SIZE_MAX, 0x0801, 507, list, 2, &s), -ENOENT);
	CHECK_INT(dsp_stream_search(area, 4, SIZE_MAX, 0x0801, 507, list, 2, &s), -ENOENT);
	/* The unaccepted stream is found once its hash is listed. */
	fw89_sha256(area + 0x100, sizeof(other), accepted[0]);
	CHECK_INT(dsp_stream_search(area, sizeof(area), SIZE_MAX, 0x0801, 507, list, 2, &s), 0);
	CHECK(s.data == area + 0x100);
}

static void check_jtab(const struct dsp_jtab *t) {
	size_t i = 0;

	CHECK(t->n > 0);
	while (i < t->n) {
		size_t n = (size_t)t->words[i] + 1;

		CHECK(n <= 27);
		i += n;
	}
	CHECK_INT(i, t->n);
}

static void test_personalities(void) {
	static const unsigned int rates[] = {32000, 44100, 48000};
	const struct dsp_personality *board = dsp_personality(fw89_board()->dsp_personality);

	CHECK(board != NULL);
	CHECK(dsp_personality("x-0801") == NULL);
	CHECK_INT(dsp_rate_bit(22050), 0);
	for (unsigned int k = 0; k < 2; k++) {
		const char *name = k ? "s75-0801" : "el71-0801";
		const struct dsp_personality *p = dsp_personality(name);

		CHECK(p != NULL);
		if (!p)
			continue;
		CHECK_STR(p->name, name);
		for (size_t i = 0; i < p->n_graphs; i++) {
			check_jtab(&p->graphs[i].graph);
			check_jtab(&p->graphs[i].close);
		}
		/* Every output, channel count and rate has a graph; the graph's rate node, if any,
		 * names the rate (S75). */
		for (unsigned int o = 0; o < 2; o++)
			for (unsigned int ch = 1; ch <= 2; ch++)
				for (unsigned int r = 0; r < 3; r++) {
					const struct dsp_graph *g =
					        dsp_personality_graph(p, (enum audio_output)o, ch, rates[r]);
					unsigned int rate_nodes = 0;

					CHECK(g != NULL);
					if (!g)
						continue;
					CHECK_INT(g->channels, ch);
					for (size_t i = 0; i < g->graph.n; i += g->graph.words[i] + 1u)
						if (g->graph.words[i] == 2 &&
						        DSP_JTAB_TYPE(g->graph.words[i + 1]) == DSP_JTAB_RATE) {
							CHECK_INT(g->graph.words[i + 2], (uint16_t)rates[r]);
							rate_nodes++;
						}
					CHECK_INT(rate_nodes, k ? 1u : 0u);
				}
		CHECK(dsp_personality_graph(p, AUDIO_SPEAKER, 1, 22050) == NULL);
		CHECK(dsp_personality_graph(p, AUDIO_SPEAKER, 3, 44100) == NULL);
		CHECK(p->volume >= 2 && p->volume <= 16);
	}
	const struct dsp_personality *s75 = dsp_personality("s75-0801");
	CHECK_INT(s75 ? s75->after_mic.n : 0, 3);
}

int main(void) {
	test_sha256();
	test_stream();
	test_search();
	test_personalities();
	return check_result("dsp");
}
