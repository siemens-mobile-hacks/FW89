/* SPDX-License-Identifier: MIT */
/* platform/dsp's pure parts: SHA-256, the stock-region stream parser and the personalities; the
 * manager's hang recovery (D123) over a fake DSP. */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "../lib/check.h"
#include "dsp_internal.h"
#include "dsp_mp3_code.h"
#include "dsp_sbc_code.h"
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

/* The image's own copy (tools/dsp_bundle.py): as manager.c's locate_stream() and find_stream(). */
static void test_bundled(void) {
	static const uint16_t good[] = {0, 0x0000, 2, 0x1234, 0x5678, 1, 0x61E6, 1, 0xAAAA, 2, 0x0020};
	static const uint16_t broken[] = {0, 0x0000, 2, 0x1234, 0x5678, 7, 0x0000};
	uint8_t data[sizeof(good)], bad[sizeof(broken)];
	uint8_t accepted[2][SHA256_BYTES] = {{0}};
	const uint8_t (*list)[SHA256_BYTES] = (const uint8_t (*)[SHA256_BYTES])accepted;
	struct dsp_stream s;

	put_words(data, good, 11);
	put_words(bad, broken, 7);
	fw89_sha256(data, sizeof(data), accepted[1]);

	CHECK_INT(dsp_stream_at(data, sizeof(data), 0x0801, &s), 0);
	CHECK_INT(s.size, sizeof(data));
	CHECK_INT(s.mask, 0x0801);
	CHECK_INT(dsp_stream_check(&s, 507), 0);
	CHECK_INT(s.records, 2);
	CHECK_INT(s.branch, 0x0020);
	CHECK(dsp_stream_accepted(&s, list, 2));
	CHECK(!dsp_stream_accepted(&s, list, 1));
	/* Several streams one behind the other: the accepted one, wherever it stands; none; a broken one. */
	struct dsp_stream one;
	uint8_t several[2 * sizeof(data)], hash[2][SHA256_BYTES];
	memcpy(several, data, sizeof(data));
	memcpy(several + sizeof(data), data, sizeof(data));
	several[sizeof(data) + 6] ^= 1;
	fw89_sha256(several + sizeof(data), sizeof(data), hash[0]);
	memset(hash[1], 0, SHA256_BYTES);
	CHECK_INT(dsp_stream_pick(several, sizeof(several), 0x0602, 507, list, 2, &one), 0);
	CHECK(one.data == several && one.size == sizeof(data) && one.mask == 0x0602);
	CHECK_INT(dsp_stream_pick(several, sizeof(several), 0x0602, 507,
	                  (const uint8_t (*)[SHA256_BYTES])hash, 1, &one), 0);
	CHECK(one.data == several + sizeof(data));
	CHECK_INT(one.branch, 0x0020);
	CHECK_INT(dsp_stream_pick(several, sizeof(several), 0x0602, 507,
	                  (const uint8_t (*)[SHA256_BYTES])hash + 1, 1, &one), -ENOENT);
	CHECK_INT(dsp_stream_pick(several, sizeof(several), 0x0602, 507, NULL, 0, &one), -ENOENT);
	CHECK_INT(dsp_stream_pick(several, 0, 0x0602, 507, list, 2, &one), -ENOENT);
	CHECK_INT(dsp_stream_pick(several, sizeof(several) - 1, 0x0602, 507,
	                  (const uint8_t (*)[SHA256_BYTES])hash, 1, &one), -EBADMSG);
	/* One changed byte is no longer accepted; records too long for the boot pipe are refused. */
	data[7] ^= 1;
	CHECK_INT(dsp_stream_check(&s, 507), 0);
	CHECK(!dsp_stream_accepted(&s, list, 2));
	CHECK_INT(dsp_stream_check(&s, 1), -EBADMSG);
	/* Cut before its BRANCH, or not records at all. */
	CHECK_INT(dsp_stream_at(data, sizeof(data) - 2, 0x0801, &s), -EBADMSG);
	CHECK_INT(dsp_stream_at(bad, sizeof(bad), 0x0801, &s), -EBADMSG);
}

static void test_personalities(void) {
	const struct dsp_personality *board = dsp_personality(fw89_board()->dsp_personality);

	CHECK(board != NULL);
	CHECK(dsp_personality("x-0801") == NULL);
	static const char *const names[] = {"el71-0801", "e71-0801", "s75-0801"};
	for (size_t k = 0; k < sizeof(names) / sizeof(names[0]); k++) {
		const char *name = names[k];
		bool stereo = strcmp(name, "s75-0801") != 0;
		const struct dsp_personality *p = dsp_personality(name);

		CHECK(p != NULL);
		if (!p)
			continue;
		CHECK_STR(p->name, name);
		CHECK(p->volume >= 2 && p->volume <= 16);
		CHECK_INT(p->midi_channels, stereo ? 2u : 1u);
		CHECK(p->fw89_code == stereo);
	}
}

/* An install file for two phones: one DSP stream, then one audio script per phone. */
static void test_entry_nth(void) {
	static uint8_t r[0x400];
	struct dsp_stock_entry e;

	make_region(r, sizeof(r));
	r[6] = 3;
	for (unsigned i = 1; i < 3; i++) {
		uint8_t *x = r + 0x10 + i * 0x40;
		uint32_t offset = 0x200 + i * 0x40, length = 0x20;
		memset(x, 0, 0x40);
		memcpy(x, "audio-script", 12);
		x[0x10] = 4;
		x[0x12] = (uint8_t)i;
		memcpy(x + 0x14, &offset, 4);
		memcpy(x + 0x18, &length, 4);
	}
	CHECK_INT(dsp_stock_entry_nth(r, sizeof(r), DSP_STOCK_AUDIO_SCRIPT, 0, &e), 0);
	CHECK_INT(e.extra, 1);
	CHECK(e.data == r + 0x240);
	CHECK_INT(dsp_stock_entry_nth(r, sizeof(r), DSP_STOCK_AUDIO_SCRIPT, 1, &e), 0);
	CHECK_INT(e.extra, 2);
	CHECK(e.data == r + 0x280);
	CHECK_INT(dsp_stock_entry_nth(r, sizeof(r), DSP_STOCK_AUDIO_SCRIPT, 2, &e), -ENOENT);
	CHECK_INT(dsp_stock_entry(r, sizeof(r), DSP_STOCK_AUDIO_SCRIPT, &e), 0);
	CHECK_INT(e.extra, 1);
	CHECK_INT(dsp_stock_entry_nth(r, sizeof(r), DSP_STOCK_STREAM, 1, &e), -ENOENT);
}

/* --- The manager over a fake DSP that can stop answering (D123) --------------------------------- */

static struct {
	bool answers; /* commands are acknowledged */
	bool rejects; /* ... with 0 in word 0 instead of -ID */
	bool restart_after_refusal; /* another thread restarts the DSP as soon as it is taken for hung */
	bool boots;   /* the records and BRANCH make it answer again */
	bool clock;
	bool accept_any;
	bool routed, playing, stays_on, stopped, fail_open;
	uint16_t reject_id; /* the one command the live DSP refuses */
	unsigned idles;
	unsigned resets, records, branches, signals;
	char log[512];
	hal_irq_handler_t irq[HAL_DSP_IRQ_LINES];
} fake = {.answers = true, .boots = true};
static uint16_t shared[0x2000];
static uint16_t flags;
static uint64_t now;
static const uint16_t pipe_word[DSP_PIPES] = {0x005, 0x021, 0x03D};

/* The DSP's memories for the headset test: the memory commands, and the worker with
 * dsp/sbc/block.asm as far as the ARM sees them. Off otherwise, when commands only answer. */
static struct {
	bool on, deaf; /* deaf: block requests stay unanswered */
	unsigned pokes, answers, frames, loads, late;
	uint16_t take[8];
	uint16_t data[0x10000], code[0x2000];
} dram;

uint64_t hal_time_us(void) {
	return ++now;
}
uint32_t hal_stm_us(void) {
	return (uint32_t)++now;
}
void hal_udelay(uint32_t us) {
	now += us;
}
void hal_msleep(uint32_t ms) {
	now += 1000ull * ms;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}
void hal_mutex_init(hal_mutex_t *m) {
	m->opaque[0] = 1;
}
void hal_mutex_destroy(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	CHECK(m->opaque[0]); /* on the phone the caller would wait for ever */
}
static bool codec_busy;
bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)m;
	CHECK_INT(timeout_ms, 0);
	return !codec_busy;
}
void hal_mutex_unlock(hal_mutex_t *m) {
	struct dsp_info i;

	(void)m;
	if (!fake.restart_after_refusal)
		return;
	fake.restart_after_refusal = false; /* dsp_get_info() has a lock of its own */
	dsp_get_info(&i);
	fake.restart_after_refusal = !i.hung;
	if (i.hung) {
		fake.rejects = false;
		CHECK_INT(dsp_power_hold(), 0);
		dsp_power_release();
	}
}
static unsigned sem_count(hal_sem_t *s) {
	unsigned v;
	memcpy(&v, s->opaque, sizeof(v));
	return v;
}
void hal_sem_init(hal_sem_t *s, unsigned int v) {
	memcpy(s->opaque, &v, sizeof(v));
}
void hal_sem_destroy(hal_sem_t *s) {
	(void)s;
}
void hal_sem_post(hal_sem_t *s) {
	hal_sem_init(s, sem_count(s) + 1);
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	unsigned v = sem_count(s);

	if (!v) {
		now += 1000ull * ms;
		return false;
	}
	hal_sem_init(s, v - 1);
	return true;
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	size_t at = strlen(fake.log);
	va_list ap;

	(void)level;
	if (at > sizeof(fake.log) - 200)
		at = 0;
	va_start(ap, fmt);
	vsnprintf(fake.log + at, sizeof(fake.log) - at, fmt, ap);
	va_end(ap);
	strncat(fake.log, "\n", sizeof(fake.log) - strlen(fake.log) - 1);
}

int hal_dsp_start(uint16_t *mask) {
	fake.clock = true;
	*mask = fw89_board()->dsp_rom;
	return 0;
}
int hal_dsp_reset(uint16_t *mask) {
	fake.resets++;
	fake.playing = false;
	fake.clock = true;
	flags = 0;
	*mask = fw89_board()->dsp_rom;
	return 0;
}
void hal_dsp_clock(bool on) {
	/* The DSP stops first, unless it can't. */
	CHECK(on || !fake.clock || fake.stopped || fake.stays_on || fake.reject_id == DSP_CMD_IDLE || !fake.answers);
	fake.clock = on;
	fake.stopped = !on;
}
bool hal_dsp_active(void) {
	return !fake.stopped;
}
int hal_dsp_boot_write(enum hal_dsp_boot t, uint16_t a, const uint16_t *w, size_t n) {
	(void)t, (void)a, (void)w, (void)n;
	fake.records++;
	return 0;
}
int hal_dsp_boot_branch(uint16_t a) {
	(void)a;
	fake.branches++;
	if (fake.boots)
		fake.answers = true;
	return 0;
}
uint16_t hal_dsp_shared_get(unsigned int w) {
	return shared[w];
}
void hal_dsp_shared_set(unsigned int w, uint16_t v) {
	shared[w] = v;
}
void hal_dsp_shared_read(unsigned int w, uint16_t *d, size_t n) {
	memcpy(d, shared + w, 2 * n);
}
void hal_dsp_shared_read_stride(unsigned int w, uint16_t *d, size_t n, unsigned int stride) {
	for (size_t i = 0; i < n; i++)
		d[i * stride] = shared[w + i];
}
void hal_dsp_shared_write(unsigned int w, const uint16_t *s, size_t n) {
	if (n)
		memcpy(shared + w, s, 2 * n);
}
void hal_dsp_shared_write_be(unsigned int w, const uint8_t *s, size_t bytes) {
	for (size_t i = 0; i < bytes; i++)
		((uint8_t *)(shared + w))[i ^ 1] = s[i];
}
void hal_dsp_shared_fill(unsigned int w, uint16_t v, size_t n) {
	while (n--)
		shared[w + n] = v;
}
void hal_dsp_flags_set(uint16_t f) {
	flags |= f;
}
void hal_dsp_flags_clear(uint16_t f) {
	flags &= (uint16_t)~f;
}
uint16_t hal_dsp_flags(void) {
	return flags;
}
int hal_dsp_irq_attach(unsigned int line, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	fake.irq[line] = handler;
	return 0;
}
static uint16_t *dsp_word(uint16_t at) {
	return at >= HAL_DSP_SHARED_DSP && at < HAL_DSP_SHARED_DSP + 0xc00 ?
	        &shared[at - HAL_DSP_SHARED_DSP] : &dram.data[at];
}

/* The side in the staging words is an offset into the shared window. */
static void dsp_copy(uint16_t id, const uint16_t *p) {
	bool write = id == DSP_CMD_WRITE_DSP || id == DSP_CMD_WRITE_PROG;
	bool prog = id == DSP_CMD_WRITE_PROG || id == DSP_CMD_READ_PROG;
	uint16_t at = p[write ? 1 : 0];
	uint16_t *staging = &shared[p[write ? 0 : 1]];

	for (unsigned i = 0; i < p[2]; i++) {
		uint16_t *word = prog ? &dram.code[(at + i) & 0x1fff] : dsp_word((uint16_t)(at + i));
		if (write)
			*word = staging[i];
		else
			staging[i] = *word;
	}
	dram.loads += id == DSP_CMD_WRITE_PROG && p[2] == fw89_dsp_sbc_block_records[0].words;
	dram.pokes += id == DSP_CMD_READ_DSP && p[1] == FW89_DSP_SBC_BLOCK_SPARE - HAL_DSP_SHARED_DSP;
}

/* A subband here is its frame's number and its place, after the parameters were checked. */
static void dsp_worker(void) {
	uint16_t *req = dsp_word(FW89_DSP_MP3_CORE_REQ), *pending = dsp_word(FW89_DSP_MP3_CORE_PENDING);
	if (req[0] != req[2] && !dram.deaf) {
		unsigned sets = shared[FW89_DSP_MP3_CORE_EQ_COUNT - HAL_DSP_SHARED_DSP];
		CHECK(sets == 0 || sets == 4 || sets == 8);
		dram.late += !sets;
		CHECK(!sets || !memcmp(dram.code + FW89_DSP_SBC_BLOCK_CODE, fw89_dsp_sbc_block_record_0,
		        sizeof(fw89_dsp_sbc_block_record_0)));
		CHECK(!memcmp(dsp_word(0xf530), fw89_dsp_sbc_block_record_1 + 304, 80));
		dram.take[dram.answers++ % 8] = req[1];
		for (unsigned f = 0; f < sets / 4; f++, dram.frames++)
			for (unsigned i = 0; i < 256; i++)
				dsp_word(f ? FW89_DSP_SBC_BLOCK_PCMBUF : FW89_DSP_SBC_BLOCK_FIRST)[i] =
				        (uint16_t)(dram.frames << 8 | i);
		req[2] = req[0];
		fake.irq[DSP_DIRECT_IRQ_LINE](DSP_DIRECT_IRQ_LINE, NULL);
	}
	if (*pending) {
		*pending = 0;
		dsp_word(FW89_DSP_MP3_CORE_DONE)[0]++;
		fake.irq[2](2, NULL);
	}
}

/* The stream's dispatcher at once; FW89's long commands then raise INT_TOMCU2. */
void hal_dsp_signal(uint16_t lines) {
	for (unsigned int p = 0; p < DSP_PIPES; p++) {
		uint16_t id = shared[pipe_word[p]];

		if (!(lines & (1u << p)))
			continue;
		fake.signals++;
		if (!fake.answers || !fake.clock)
			continue;
		bool reject = fake.rejects || (id && id == fake.reject_id);
		if (p == DSP_PIPE_RESERVED && id == DSP_CMD_IDLE) {
			CHECK(!fake.routed && !fake.playing);
			fake.idles++;
			fake.stopped = !reject && !fake.stays_on;
		}
		if (p == DSP_PIPE_PCM && id == DSP_CMD_DCONF_PCMA) {
			fake.playing = shared[pipe_word[p] + 3] != 0;
			if (fake.playing)
				CHECK(fake.routed && (flags & DSP_PCM_FLAG));
			else
				hal_dsp_flags_clear(DSP_PCM_FLAG);
		}
		if (dram.on && !reject && id >= DSP_CMD_WRITE_DSP && id <= DSP_CMD_READ_PROG)
			dsp_copy(id, shared + pipe_word[p] + 1);
		shared[pipe_word[p]] = reject ? 0 : (uint16_t)-id;
		flags &= (uint16_t)~(1u << p);
		if (dram.on)
			dsp_worker();
		if (p == DSP_PIPE_CONFIG && !fake.rejects && (id == 53 || id == 54 || id == 57) &&
		        fake.irq[2])
			fake.irq[2](2, NULL);
	}
}

int audio_route_init(void) {
	return 0;
}
int audio_route_open(enum audio_route_user user, const struct audio_route_config *config) {
	(void)config;
	CHECK((user == AUDIO_ROUTE_PCM || user == AUDIO_ROUTE_RECORD) && !fake.routed);
	fake.routed = true;
	return fake.fail_open ? -EIO : 0;
}
int audio_route_close(enum audio_route_user user) {
	CHECK((user == AUDIO_ROUTE_PCM || user == AUDIO_ROUTE_RECORD) && !fake.playing);
	fake.routed = false;
	return 0;
}
void audio_route_info(struct audio_route_info *info) {
	*info = (struct audio_route_info){.users = fake.routed ? 1u << AUDIO_ROUTE_PCM : 0};
}
int audio_route_volume(enum audio_route_user user, unsigned int step) {
	(void)user;
	(void)step;
	return 0;
}
void audio_route_poll(void) {
}
bool dsp_midi_request(void) {
	return false;
}
int dsp_midi_shutdown(void) {
	return 0;
}
int dsp_midi_init(void) {
	return 0;
}
bool dsp_midi_running(void) {
	return false;
}

/* The image's stream (fw89_dsp_stream.h), accepted whatever its hash. */
static const uint16_t image_stream[] = {0, 0x0000, 2, 0x1234, 0x5678, 2, 0x0020};
const uint8_t *dsp_bundled_stream(size_t *size, uint16_t *mask, uint32_t *from) {
	*size = sizeof(image_stream);
	*mask = fw89_board()->dsp_rom;
	*from = 0;
	return (const uint8_t *)image_stream;
}
bool __real_dsp_stream_accepted(
        const struct dsp_stream *s, const uint8_t (*list)[SHA256_BYTES], size_t n);
bool __wrap_dsp_stream_accepted(
        const struct dsp_stream *s, const uint8_t (*list)[SHA256_BYTES], size_t n) {
	return fake.accept_any || __real_dsp_stream_accepted(s, list, n);
}

static struct {
	unsigned count[3];
	enum dsp_restart_event last;
	enum dsp_restart_reason why;
} events;

static void on_restart(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why) {
	CHECK(ctx == &events);
	events.count[event]++;
	events.last = event;
	events.why = why;
}

static const uint16_t read_word[] = {HAL_DSP_SHARED_DSP, 0x300, 1};

static struct dsp_info info(void) {
	struct dsp_info i;

	dsp_get_info(&i);
	return i;
}

/* The DSP stops answering: the third unanswered command marks it hung, the next one boots it. */
static void test_hang_timeouts(void) {
	unsigned resets = fake.resets, records = fake.records;

	fake.log[0] = 0;
	fake.answers = false;
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
	CHECK(!info().hung);
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
	CHECK(info().hung);
	CHECK_INT(info().state, 0);
	CHECK_INT(info().reason, DSP_RESTART_TIMEOUTS);
	CHECK_INT(events.count[DSP_EVENT_HUNG], 1);
	CHECK(strstr(fake.log, "dsp: hung (timeouts): 3 unanswered in a row, last command 33 on pipe 1"));

	/* Meanwhile nothing reaches the DSP: the codecs' commands fail, the interrupt's are busy. */
	unsigned signals = fake.signals;
	CHECK_INT(dsp_pipe_command(DSP_PIPE_CONFIG, 32, read_word, 3, NULL, 0, NULL), -EIO);
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 5, NULL, 0), -EBUSY);
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK_INT(fake.signals, signals);

	/* The next command restarts it: reset and the whole stream again. */
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), 0);
	CHECK_INT(fake.resets, resets + 1);
	CHECK_INT(fake.records, records + 1);
	CHECK(!info().hung);
	CHECK_INT(info().hangs, 1);
	CHECK_INT(info().restarts, 1);
	CHECK_INT(events.count[DSP_EVENT_RESTARTED], 1);
	CHECK_INT(events.why, DSP_RESTART_TIMEOUTS);
	CHECK(strstr(fake.log, "dsp: restarted after hang (timeouts)"));
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 5, NULL, 0), 0);
	CHECK(!dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK_INT(dsp_irq_reply(DSP_PIPE_RESERVED), 0);
}

/* Answers in between keep a slow DSP from being taken for hung. */
static void test_hang_not_in_a_row(void) {
	for (int i = 0; i < 4; i++) {
		fake.answers = false;
		CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
		CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
		fake.answers = true;
		CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), 0);
	}
	CHECK(!info().hung);
	CHECK_INT(info().hangs, 1);
}

/* IDLE, the DSP's own stop, then the clock; the wake-up is the clock alone. */
static void test_idle(void) {
	unsigned resets = fake.resets, idles = fake.idles;

	CHECK_INT(dsp_power_hold(), 0);
	CHECK(info().held);
	CHECK_INT(dsp_power_down(), -EBUSY);
	CHECK(fake.clock && fake.idles == idles);
	dsp_power_release();
	hal_udelay(5000);
	CHECK(!info().held && info().free_ms >= 5);
	CHECK_INT(dsp_power_down(), 0);
	CHECK(info().powered_down && !info().gated && !fake.clock);
	CHECK_INT(fake.idles, idles + 1);
	CHECK_INT(dsp_power_down(), 0);
	CHECK_INT(fake.idles, idles + 1);
	CHECK_INT(dsp_power_hold(), 0);
	CHECK(!info().powered_down && fake.clock && fake.resets == resets);
	dsp_power_release();
	/* One that doesn't stop by itself, and one that refuses: the clock is cut. */
	for (int i = 0; i < 2; i++) {
		fake.stays_on = i == 0;
		fake.reject_id = i == 1 ? DSP_CMD_IDLE : 0;
		CHECK_INT(dsp_power_down(), 0);
		CHECK(info().powered_down && info().gated && !info().hung && !fake.clock);
		fake.stays_on = false;
		fake.reject_id = 0;
		CHECK_INT(dsp_wake(), 0);
	}
	CHECK_INT(fake.resets, resets);
}

/* An IDLE nobody answers: the clock is cut, and the wake-up boots it. */
static void test_hang_idle(void) {
	unsigned resets = fake.resets;

	fake.answers = false;
	CHECK_INT(dsp_power_down(), 0);
	CHECK(info().powered_down && info().gated && info().hung);
	CHECK_INT(info().reason, DSP_RESTART_IDLE);
	CHECK(!fake.clock);
	CHECK_INT(dsp_power_hold(), 0);
	dsp_power_release();
	CHECK_INT(fake.resets, resets + 1);
	CHECK(!info().powered_down && !info().hung);
	CHECK_INT(info().restarts, 2);
	CHECK_INT(events.why, DSP_RESTART_IDLE);
}

/* After the clock comes back the stream doesn't answer. */
static void test_hang_wake(void) {
	unsigned resets = fake.resets;

	CHECK_INT(dsp_power_down(), 0);
	CHECK(info().powered_down && !info().hung);
	fake.answers = false;
	CHECK_INT(dsp_power_hold(), 0);
	dsp_power_release();
	CHECK_INT(fake.resets, resets + 1);
	CHECK_INT(info().reason, DSP_RESTART_WAKE);
	CHECK_INT(info().restarts, 3);
	CHECK_INT(events.count[DSP_EVENT_RESTARTED], 3);
}

/* A crashed DSP clears the flags and does nothing: that isn't a refusal. A live one can refuse. */
static void test_hang_crashed(void) {
	unsigned resets = fake.resets, restarts = info().restarts;

	fake.reject_id = DSP_CMD_IDLE;
	CHECK_INT(dsp_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), -EIO);
	fake.reject_id = 0;
	CHECK(!info().hung);
	fake.rejects = true;
	CHECK_INT(dsp_command(DSP_PIPE_RESERVED, 5, NULL, 0), -EIO);
	CHECK(info().hung);
	fake.rejects = false;
	CHECK_INT(dsp_power_hold(), 0);
	dsp_power_release();
	CHECK(!info().hung);
	CHECK_INT(fake.resets, resets + 1);
	CHECK_INT(info().restarts, restarts + 1);
}

/* Layer 1's interrupt command left unanswered: it sends nothing more, so it's one long wait. */
static void test_hang_irq(void) {
	CHECK_INT(dsp_power_hold(), 0);
	fake.answers = false;
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 5, NULL, 0), 0);
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK(!info().hung);
	hal_udelay(DSP_HANG_TIMEOUTS * 20000u + 1000u);
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK(info().hung);
	CHECK_INT(info().reason, DSP_RESTART_IRQ);
	CHECK_INT(dsp_power_hold(), 0);
	CHECK_INT(info().restarts, 4);
	CHECK(!dsp_irq_pending(DSP_PIPE_RESERVED));
	dsp_power_release();
	dsp_power_release();
}

/* The FIR runs on the DSP again after a restart. */
static void test_hang_latches(void) {
	static int16_t taps[64 * 2], in[64 + 4], out[8];
	static int16_t pcm[400], bands[256];
	int16_t exc[128 + 65] = {0};
	unsigned cookie = 0;

	if (!dsp_codecs_ready())
		return;
	int32_t corr[13] = {123};
	dsp_codec_filters_enable(false);
	CHECK(!dsp_amr_pitch(taps, 20, pcm + 128, 128, 40));
	CHECK(!dsp_aac_correlate(pcm, corr, 400, 13, 10));
	CHECK_INT(corr[0], 123);
	dsp_codec_filters_enable(true);
	CHECK(!dsp_amr_pitch(taps, 32, pcm + 128, 31, 65));
	CHECK(!dsp_aac_correlate(pcm, corr, 12, 13, 10));
	CHECK(dsp_amr_pitch(taps, 20, pcm + 128, 128, 40));
	CHECK(dsp_amr_pitch(taps, 32, pcm + 128, 128, 65));
	CHECK(dsp_aac_correlate(pcm, corr, 400, 13, 10));
	struct dsp_fir_stats filters;
	dsp_fir_get_stats(&filters);
	CHECK_INT(filters.pitch_nb, 1);
	CHECK_INT(filters.pitch_wb, 1);
	CHECK_INT(filters.aac_corr, 1);
	memset(pcm, 0, sizeof(pcm));
	/* A pitch command changes the program but leaves the SBC history
	 * and coefficients ready. FIR replaces both the code and the data. */
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	unsigned before = fake.signals;
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	unsigned hot = fake.signals - before;
	CHECK(hot > 0);
	CHECK(dsp_amr_pitch(taps, 32, exc + 128, 128, 65));
	before = fake.signals;
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	CHECK_INT(fake.signals - before, hot + 1);
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 4);
	before = fake.signals;
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	CHECK(fake.signals - before > hot);
	struct dsp_sbc_stats stats;
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.frames, 4);
	CHECK_INT(stats.reused, 2); /* FIR replaced the third frame's tail. */
	CHECK_INT(stats.errors, 0);
	CHECK_INT(stats.fallback, 0);
	codec_busy = true;
	before = fake.signals;
	CHECK(!dsp_aac_correlate(pcm, corr, 400, 13, 10));
	CHECK(!dsp_amr_pitch(taps, 20, pcm + 128, 128, 40));
	CHECK(!dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	CHECK_INT(cookie, 0);
	CHECK_INT(fake.signals, before);
	codec_busy = false;
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.busy, 1);
	CHECK_INT(stats.fallback, 1);
	CHECK_INT(stats.reused, 2); /* The first job after fallback must reseed. */
	dsp_xram_claim();
	dsp_xram_release();
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.reused, 2); /* Owner cookie cannot survive a radio claim. */
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.reused, 3);
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 4);
	fake.answers = false;
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 0); /* FIR disabled after -110 */
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 0);
	unsigned signals = fake.signals;
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 0);
	CHECK_INT(fake.signals, signals); /* latched: not even tried */
	bool flac = dsp_current_personality()->fw89_code;
	CHECK(dsp_flac_available() == flac);
	while (!info().hung)
		dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3);
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), 0);
	CHECK_INT(dsp_fir_upsample(taps, 2, in, 4, out, 1), 4);
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.reused, 3);
	/* Mono saved only a left tail. Stereo must restore both from the caller. */
	pcm[1] = 1;
	before = fake.signals;
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	CHECK(fake.signals - before > hot);
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.reused, 3);
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &cookie));
	dsp_sbc_get_stats(&stats);
	CHECK_INT(stats.reused, 4);
	CHECK(dsp_flac_available() == flac);
}

static void test_synth_restart_loop(void) {
	uint16_t job[8] = {0};
	int16_t pcm[8];
	unsigned cookie = 0;

	if (!dsp_codecs_ready())
		return;
	for (unsigned i = 0; i < 2; i++) {
		CHECK(dsp_synth_available(DSP_SYNTH_AAC));
		fake.answers = false;
		CHECK_INT(dsp_aac_frame(job, 8, pcm, 8, &cookie), -ETIMEDOUT);
		CHECK(!dsp_synth_available(DSP_SYNTH_AAC));
		while (!info().hung)
			dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3);
		CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), 0);
	}
	CHECK(!dsp_synth_available(DSP_SYNTH_AAC));
	CHECK(dsp_synth_available(DSP_SYNTH_MP3));
	/* The decoder probes before sending a batch. Check again after codec sync. */
	CHECK_INT(dsp_aac_frame(NULL, 0, NULL, 0, &cookie), -ENOTSUP);
	dsp_codecs_sync();
	CHECK_INT(dsp_aac_frame(NULL, 0, NULL, 0, &cookie), -ENOTSUP);
	unsigned signals = fake.signals;
	CHECK_INT(dsp_aac_frame(job, 8, pcm, 8, &cookie), -ENOTSUP);
	CHECK_INT(fake.signals, signals);
}

static int granule(unsigned frames, unsigned *cookie, int16_t *bands) {
	const struct dsp_direct_granule g = {.codec = DSP_SYNTH_MP3, .frames = frames};
	return dsp_pcm_bt_granule(&g, cookie, bands);
}

/* Headset playback (doc/hw/bluetooth.md "DSP path for headset playback"): one command, one
 * interrupt and one wake-up for up to two SBC frames. */
static void test_headset(void) {
	static int16_t bands[DSP_BT_BANDS], pcm[400];
	static const uint16_t idle[] = {0xd4bc, 0xde92, 0x0000};
	unsigned cookie = 0, pcm_cookie = 0;
	struct dsp_sbc_stats before, after;
	unsigned int idles;

	if (!dsp_codecs_ready())
		return;
	dram.on = true;
	memcpy(dram.code + 0xc4, idle, sizeof(idle));
	dsp_synth_invalidate(true);
	dsp_fir_reset();
	dsp_sbc_get_stats(&before);
	CHECK_INT(dsp_pcm_bt_start(2, 32768), 0);
	/* 576 sample pairs: four frames, 64 pairs stay. The next granule makes five of them. */
	CHECK_INT(granule(576, &cookie, bands), 1024);
	CHECK_INT(dram.answers, 2);
	CHECK_INT(dram.loads, 1);
	CHECK(dram.take[0] == 512 && dram.take[1] == 512);
	CHECK_INT(granule(576, &cookie, bands), 1280);
	CHECK_INT(dram.answers, 5);
	CHECK(dram.take[3] == 512 && dram.take[4] == 256);
	CHECK_INT(dram.pokes, 5);
	CHECK_INT(dram.loads, 1);
	for (unsigned i = 0; i < 1280; i++)
		CHECK_INT((uint16_t)bands[i], (4 + i / 256) << 8 | i % 256);
	dsp_sbc_get_stats(&after);
	CHECK_INT(after.frames - before.frames, 9);
	CHECK_INT(after.reused - before.reused, 7);
	CHECK_INT(after.errors, before.errors);
	/* No analysis is left on for whoever uses the program words next. */
	const unsigned count = FW89_DSP_MP3_CORE_EQ_COUNT - HAL_DSP_SHARED_DSP;
	CHECK_INT(shared[count], 0);

	/* PCM for the headset brings the other program, and playback its own again. */
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &pcm_cookie));
	CHECK_INT(granule(576, &cookie, bands), 1024);
	CHECK_INT(dram.loads, 2);
	/* 64 pairs are left: the end pads them to a frame. */
	CHECK_INT(granule(64, &cookie, bands), 256);
	CHECK_INT(granule(10, &cookie, bands), 0);
	CHECK_INT(dsp_pcm_bt_stop(bands), 256);
	CHECK_INT(dram.take[(dram.answers - 1) % 8], 20);

	/* A traffic channel in between ends the stream without giving up the DSP. */
	CHECK_INT(dsp_pcm_bt_start(1, 32768), 0);
	CHECK_INT(granule(576, &cookie, bands), 1024);
	CHECK(dram.take[(dram.answers - 1) % 8] == 256);
	idles = fake.idles;
	CHECK_INT(dsp_power_hold(), 0); /* layer 1's */
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	dsp_power_release();
	CHECK_INT(fake.idles, idles);
	dsp_xram_claim();
	CHECK_INT(granule(576, &cookie, bands), -ENOTSUP);
	dsp_xram_release();
	CHECK_INT(granule(576, &cookie, bands), -ENOTSUP);
	CHECK_INT(dsp_pcm_bt_left(), 64); /* the ARM plays them */
	CHECK_INT(dsp_pcm_bt_left(), 0);
	CHECK_INT(dsp_pcm_bt_stop(NULL), 0);

	/* No answer: this stream ends, the next one may use the DSP again. */
	CHECK_INT(dsp_pcm_bt_start(2, 32768), 0);
	dram.deaf = true;
	CHECK_INT(granule(576, &cookie, bands), -ETIMEDOUT);
	dram.deaf = false;
	CHECK_INT(shared[count], 0);
	CHECK_INT(dsp_pcm_bt_stop(NULL), 0);
	dsp_sbc_get_stats(&after);
	CHECK_INT(after.errors, before.errors + 1);
	CHECK_INT(dram.late, 0);
	CHECK(dsp_sbc_analyze(pcm, pcm + 256, bands, &pcm_cookie));
	CHECK_INT(dram.late, 1); /* answered at last, with no analysis over the other program */
	dram.on = false;
	dsp_synth_invalidate(true);
}

/* A DSP the boot can't bring back stays off, as one refused at start. */
static void test_hang_dead(void) {
	fake.boots = false;
	fake.answers = false;
	while (!info().hung)
		dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3);
	CHECK(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3) < 0);
	CHECK(info().state < 0);
	CHECK_INT(events.last, DSP_EVENT_DEAD);
	CHECK(strstr(fake.log, "the DSP stays off"));
	CHECK_INT(dsp_power_hold(), info().state);
}

/* Layer 1's IDLE goes out only while no player is on, and playback doesn't notice it. */
static void test_pcm_idle(void) {
	const struct dsp_pcm_config c = {
	        .rate = 32000, .channels = 2, .output = AUDIO_SPEAKER, .volume = 8};
	int16_t block[640] = {0};
	unsigned int idles = fake.idles;

	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	CHECK_INT(fake.idles, idles + 1);
	/* layer 1's own hold; sound adds another, and its IDLE from the interrupt must wait */
	CHECK_INT(dsp_power_hold(), 0);
	CHECK(dsp_l1_alone());
	CHECK_INT(dsp_pcm_start(&c), 0);
	CHECK(!dsp_l1_alone());
	for (int i = 1; i <= 5; i++) {
		block[0] = (int16_t)i;
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	}
	CHECK(fake.playing);
	CHECK_INT(shared[DSP_PCM_BUFFER], 1);
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	CHECK_INT(fake.idles, idles + 1);
	CHECK(fake.routed && fake.playing && (flags & DSP_PCM_FLAG));
	CHECK_INT(shared[DSP_PCM_BUFFER], 1);
	CHECK_INT(dsp_pcm_stop(), 0);
	CHECK(!fake.routed && !fake.playing);
	CHECK(dsp_l1_alone());
	dsp_power_release();
	fake.reject_id = DSP_CMD_IDLE;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), -EIO);
	fake.reject_id = 0;
	CHECK_INT(fake.idles, idles + 2);
}

static void pcm_request(void) {
	hal_dsp_flags_clear(DSP_PCM_FLAG);
	fake.irq[DSP_PCM_IRQ_LINE](DSP_PCM_IRQ_LINE, NULL);
}

/* A deep ring: the interrupt goes on alone for its length, and what it hasn't handed over comes
 * back newest first, but for the next two blocks. */
static void test_pcm_queue(void) {
	const struct dsp_pcm_config c = {.rate = 44100, .channels = 2, .output = AUDIO_SPEAKER,
	        .volume = 8, .depth = DSP_PCM_DEPTH_MAX};
	int16_t block[640] = {0};
	uint32_t underruns = info().pcm.underruns;

	CHECK_INT(dsp_pcm_start(&c), 0);
	dsp_pcm_low_reset();
	for (unsigned int i = 1; i <= DSP_PCM_DEPTH_MAX + 1; i++) {
		block[0] = (int16_t)i;
		CHECK_INT(dsp_pcm_write(block, 640), 0);
		CHECK_INT(fake.playing, i >= 5);
	}
	CHECK_INT(dsp_pcm_queued(), DSP_PCM_DEPTH_MAX * 640);
	for (unsigned int i = 2; i <= DSP_PCM_DEPTH_MAX - 6; i++) {
		pcm_request();
		CHECK_INT(shared[DSP_PCM_BUFFER], i);
	}
	CHECK_INT(info().pcm.underruns, underruns);
	CHECK_INT(info().pcm.low, 8);
	CHECK_INT(dsp_pcm_queued(), 7 * 640);

	CHECK_INT(dsp_pcm_take_back(2 * 640 + 100), 2 * 640);
	CHECK_INT(dsp_pcm_queued(), 5 * 640);
	CHECK_INT(dsp_pcm_write(block, 100), 0);
	CHECK_INT(dsp_pcm_take_back(99), 0);
	CHECK_INT(dsp_pcm_take_back(SIZE_MAX), 3 * 640 + 100);
	CHECK_INT(dsp_pcm_queued(), 2 * 640);
	/* The writer goes on where it was taken back, as deep as before. */
	for (unsigned int i = 0; i < DSP_PCM_DEPTH_MAX - 2; i++) {
		block[0] = (int16_t)(100 + i);
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	}
	CHECK_INT(dsp_pcm_queued(), DSP_PCM_DEPTH_MAX * 640);
	static const int next[] = {DSP_PCM_DEPTH_MAX - 5, DSP_PCM_DEPTH_MAX - 4, 100, 101};
	for (unsigned int i = 0; i < 4; i++) {
		pcm_request();
		CHECK_INT(shared[DSP_PCM_BUFFER], next[i]);
	}
	for (unsigned int i = 0; i < DSP_PCM_DEPTH_MAX - 4; i++)
		pcm_request();
	CHECK_INT(info().pcm.underruns, underruns);
	pcm_request();
	CHECK_INT(info().pcm.underruns, underruns + 1);
	CHECK_INT(info().pcm.low, 0);
	CHECK_INT(dsp_pcm_stop(), 0);
}

/* The writer finds the ring full and no request comes: another thread has restarted the DSP, or it runs
 * and has only stopped asking. Playback goes on and the time without sound is counted. */
static void test_pcm_silent(void) {
	const struct dsp_pcm_config c = {.rate = 44100, .channels = 2, .output = AUDIO_SPEAKER,
	        .volume = 8, .depth = DSP_PCM_DEPTH_MAX};
	int16_t block[640] = {0};

	CHECK_INT(dsp_pcm_start(&c), 0);
	for (unsigned int i = 0; i <= DSP_PCM_DEPTH_MAX; i++)
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	for (unsigned int i = 0; i < 100; i++) {
		pcm_request();
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	}

	uint32_t underruns = info().pcm.underruns, restarts = info().restarts;
	uint64_t since = now;
	fake.restart_after_refusal = fake.rejects = true;
	CHECK_INT(dsp_pcm_write(block, 640), 0);
	CHECK_INT(info().restarts, restarts + 1);
	CHECK(now - since < 250000);
	CHECK(info().pcm.underruns - underruns >= 100000 / 7256);

	for (unsigned int i = 0; i < DSP_PCM_DEPTH_MAX; i++)
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	for (unsigned int i = 0; i < 100; i++) {
		pcm_request();
		CHECK_INT(dsp_pcm_write(block, 640), 0);
	}
	underruns = info().pcm.underruns;
	CHECK_INT(dsp_pcm_write(block, 640), 0);
	CHECK_INT(info().restarts, restarts + 1);
	CHECK(info().pcm.underruns - underruns >= 1000000 / 7256);
	/* Not for ever: no request after that either. */
	int ret = 0;
	for (unsigned int i = 0; i <= DSP_PCM_DEPTH_MAX + 1 && !ret; i++)
		ret = dsp_pcm_write(block, 640);
	CHECK_INT(ret, -ETIMEDOUT);
	CHECK_INT(dsp_pcm_stop(), 0);
}

#define MIC_FLAG  0x0040u
#define MIC_WORDS 1280u

/* The DSP's recorder: block n of a ramp, unless the ARM hasn't taken the last one. */
static bool mic_block(unsigned n) {
	bool lost = flags & MIC_FLAG;

	for (unsigned i = 0; !lost && i < MIC_WORDS; i++)
		shared[DSP_PCM_BUFFER + i] = (uint16_t)(n * MIC_WORDS + i);
	flags |= MIC_FLAG;
	fake.irq[DSP_DIRECT_IRQ_LINE](DSP_DIRECT_IRQ_LINE, NULL);
	return !lost;
}

static unsigned mic_check(unsigned at, unsigned samples) {
	int16_t pcm[320];
	uint32_t age;

	for (unsigned got = 0; got < samples; got += 320) {
		CHECK_INT(dsp_mic_read(pcm, 320, &age, 0), 320);
		for (unsigned i = 0; i < 320; i++)
			if (pcm[i] != (int16_t)(at + got + i)) {
				CHECK_INT(pcm[i], (int16_t)(at + got + i));
				return 0;
			}
	}
	return at + samples;
}

static void test_mic(void) {
	struct dsp_mic_stats st;
	int16_t pcm[320];
	uint32_t age = 0;
	unsigned at = 0, n = 0;

	CHECK_INT(dsp_mic_start(48000, AUDIO_SPEAKER), -ENOTSUP);
	CHECK_INT(dsp_mic_read(pcm, 320, &age, 0), -EINVAL);
	CHECK_INT(dsp_mic_start(DSP_MIC_WIDE, AUDIO_SPEAKER), 0);
	CHECK_INT(dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER), -EBUSY);
	CHECK(fake.routed);
	CHECK_INT(shared[0x03D + 1], 0x0010);
	/* The player's interrupts on the same line aren't blocks. */
	fake.irq[DSP_DIRECT_IRQ_LINE](DSP_DIRECT_IRQ_LINE, NULL);
	CHECK_INT(dsp_mic_read(pcm, 320, &age, 5), -ETIMEDOUT);

	for (; n < 10; n++) {
		now += 80000;
		CHECK(mic_block(n) && !(flags & MIC_FLAG));
		at = mic_check(at, MIC_WORDS);
	}
	dsp_mic_get_stats(&st);
	CHECK(st.blocks == 10 && !st.late && !st.lost && st.timeouts == 1);

	/* The age of the first samples of a block that waited 5 ms: 60 ms were still to come. */
	now += 80000;
	mic_block(n++);
	now += 5000;
	CHECK_INT(dsp_mic_read(pcm, 320, &age, 0), 320);
	CHECK(age >= 65000 && age < 65100);
	at = mic_check(at + 320, 960);

	/* A reader held up for four blocks loses the newest one and only that. */
	for (unsigned i = 0; i < 4; i++, n++) {
		now += 80000;
		mic_block(n);
	}
	at = mic_check(at, 3 * MIC_WORDS);
	CHECK_INT(dsp_mic_read(pcm, 320, &age, 0), -ETIMEDOUT);
	now += 80000;
	mic_block(n++);
	mic_check(at + MIC_WORDS, MIC_WORDS);
	dsp_mic_get_stats(&st);
	CHECK(st.lost == 1 && !st.late);
	now += 90000; /* a 160-sample frame that the DSP dropped */
	mic_block(n);
	dsp_mic_get_stats(&st);
	CHECK(st.late == 1);

	CHECK_INT(dsp_mic_stop(), 0);
	CHECK(!fake.routed && !(flags & MIC_FLAG));
	CHECK_INT(shared[0x03D + 1], 0);
	CHECK_INT(dsp_mic_stop(), -EINVAL);
}

/* Other pipes can keep answering while audio configuration stalls. */
static void test_config_timeout_with_traffic(void) {
	unsigned resets = fake.resets;
	for (unsigned i = 0; i < 3; i++) {
		fake.answers = false;
		CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), -ETIMEDOUT);
		fake.answers = true;
		if (i < 2) {
			CHECK(!info().hung);
			CHECK_INT(dsp_command(DSP_PIPE_RESERVED, 33, read_word, 3), 0);
		}
	}
	CHECK(info().hung);
	CHECK_INT(dsp_command(DSP_PIPE_CONFIG, 33, read_word, 3), 0);
	CHECK_INT(fake.resets, resets + 1);
	CHECK(!info().hung);
}

static void test_hang(void) {
	fake.accept_any = true;
	CHECK_INT(dsp_init(), 0);
	fake.accept_any = false;
	dsp_on_restart(on_restart, &events);
	test_hang_timeouts();
	test_hang_not_in_a_row();
	test_idle();
	test_hang_idle();
	test_hang_wake();
	test_hang_irq();
	test_hang_crashed();
	test_hang_latches();
	test_synth_restart_loop();
	test_config_timeout_with_traffic();
	test_pcm_idle();
	test_pcm_queue();
	test_pcm_silent();
	test_mic();
	test_headset();
	test_hang_dead();
}

int main(void) {
	test_sha256();
	test_stream();
	test_entry_nth();
	test_bundled();
	test_personalities();
	CHECK(info().state == -ENODEV); /* powerd asks before the DSP's start */
	test_hang();
	return check_result("dsp");
}
