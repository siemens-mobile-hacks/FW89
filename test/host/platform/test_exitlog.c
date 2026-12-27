/* SPDX-License-Identifier: MIT */
/*
 * platform/exitlog.h over an in-memory flash in both layouts: a crash, the next start, a region
 * that fills up, a damaged one, the exit record's fields. After each step the region must pass
 * siesexit's model of the stock's checks (third_party/siesexit/tests/stock_model.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <hal/rtc.h>
#include <hal/sccu.h>
#include <platform/exitlog.h>
#include <platform/pmic.h>

#include "stock_model.h"

static int g_fail;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                       \
			fprintf(stderr, __VA_ARGS__);                                              \
			fprintf(stderr, "\n");                                                     \
			g_fail++;                                                                  \
		}                                                                                  \
	} while (0)

struct mem {
	siesexit_flash f;
	uint8_t *p;
	int erases;
	int bad; /* a program that sets a bit, crosses 16 bytes or leaves the A half */
	/* The power, for the flash and the file in /data: goes at the operation left counts to. */
	long left; /* negative: never */
	unsigned ops, saved_at; /* the operations so far, and at the last save */
	bool off;
	enum data { DATA_OK, DATA_FULL, DATA_READONLY, DATA_MISSING, DATA_BAD_FILE, DATA_STATES } data;
	uint8_t *file, *aside;
	uint32_t file_len, aside_len;
};

static bool powered(struct mem *m) {
	m->ops++;
	if (m->left >= 0 && m->left-- == 0)
		m->off = true;
	return !m->off;
}

static int m_read(siesexit_flash *f, uint32_t off, void *buf, uint32_t len) {
	memcpy(buf, ((struct mem *)f->ctx)->p + off, len);
	return 0;
}

static int m_program(siesexit_flash *f, uint32_t off, const void *buf, uint32_t len) {
	struct mem *m = f->ctx;
	const uint8_t *b = buf;
	const bool was_off = m->off;
	if (!powered(m)) {
		if (was_off)
			return -1;
		len /= 2; /* cut in it */
	}
	if (off / 16 != (off + len - 1) / 16 || (f->layout == SIESEXIT_AHALF && off % 32 >= 16))
		m->bad++;
	for (uint32_t i = 0; i < len; i++) {
		if ((m->p[off + i] & b[i]) != b[i])
			m->bad++;
		m->p[off + i] &= b[i];
	}
	return m->off ? -1 : 0;
}

/* What a cut leaves of the region: all of it, its second half, or bits. */
static int g_cut_erase;

static int m_erase(siesexit_flash *f) {
	struct mem *m = f->ctx;
	const bool was_off = m->off;
	if (!powered(m)) {
		if (!was_off && g_cut_erase == 1)
			memset(m->p, 0xFF, f->size / 2);
		for (uint32_t i = 0; !was_off && g_cut_erase == 2 && i < f->size; i++)
			m->p[i] |= (uint8_t)(i * 2654435761u >> 13);
		return -1;
	}
	m->erases++;
	memset(m->p, 0xFF, f->size);
	return 0;
}

static int st_save(void *ctx, const void *data, uint32_t len) {
	struct mem *m = ctx;
	const bool was_off = m->off;
	const bool on = powered(m);
	m->saved_at = m->ops;
	if (was_off || m->data)
		return -1;
	m->file_len = on ? len : len / 2;
	memcpy(m->file, data, m->file_len);
	return on ? 0 : -1;
}

static int st_load(void *ctx, void *buf, uint32_t size) {
	struct mem *m = ctx;
	if (m->data == DATA_BAD_FILE)
		return -5;
	if (m->data == DATA_MISSING)
		return 0;
	CHECK(m->file_len <= size, "the saved file fits");
	memcpy(buf, m->file, m->file_len);
	return (int)m->file_len;
}

static int st_done(void *ctx, bool keep) {
	struct mem *m = ctx;
	if (!powered(m) || m->data > DATA_FULL)
		return -1;
	if (keep) {
		memcpy(m->aside, m->file, m->file_len);
		m->aside_len = m->file_len;
	}
	m->file_len = 0;
	return 0;
}

static void mem_init(struct mem *m, uint32_t size, enum siesexit_layout layout) {
	*m = (struct mem){.p = malloc(size), .file = malloc(EXITLOG_BUF), .aside = malloc(EXITLOG_BUF), .left = -1};
	memset(m->p, 0xFF, size);
	m->f = (siesexit_flash){.ctx = m, .size = size, .layout = (uint8_t)layout, .read = m_read,
	        .program = m_program, .erase = m_erase};
}

static void mem_free(struct mem *m) {
	free(m->p);
	free(m->file);
	free(m->aside);
}

static void stock_ok(struct mem *m, const char *where) {
	struct stock_result r = stock_check(m->p, m->f.size, m->f.layout == SIESEXIT_AHALF);
	CHECK(!r.problems && !m->bad, "%s: stock model:%s, %d bad programs", where,
	        stock_problems(r.problems), m->bad);
}

static const char *const INFO[SIESEXIT_INFO_STRINGS] = {"FW89 0.1.0", "0123abcd-debug",
        "20261215T120000", EXITLOG_PROJECT, "el71"};

static void fault_kinds(void) {
	static const uint8_t log[] = "x\0\x05" "Data abort. PC: a0001234 FAR: 0 FSR: 8\n";
	static const uint8_t log2[] = "Prefetch abort. PC: 12345678\n";
	uint32_t regs[16] = {0};
	struct siesexit_exit e;
	regs[15] = 0xA0001234;
	struct exitlog_fault f = {.log = log, .log_len = sizeof(log), .regs = regs, .cpsr = 0x13,
	        .time = 1, .task = "fw89_main", .where = "main.c:12 boom", .pid = 7};

	exitlog_fault(&e, &f);
	CHECK(e.type == 7 && e.code == 0x205 && !strcmp(e.file, "Data_Abort!") &&
	                !strcmp(e.text, "Address: 0xA0001234") && e.address == 0xA0001234 &&
	                e.version == 4 && e.cep_id == 7,
	        "data abort: type %u code %x file %s text %s", e.type, e.code, e.file, e.text);
	f.log = log2;
	f.log_len = sizeof(log2) - 1;
	exitlog_fault(&e, &f);
	CHECK(e.type == 7 && e.code == 0x206 && !strcmp(e.file, "Prefetch_Abort!"), "prefetch abort");
	f.log = NULL;
	exitlog_fault(&e, &f);
	CHECK(e.type == 2 && e.code == 0 && !strcmp(e.file, "fw89_main") &&
	                !strcmp(e.text, "main.c:12 boom"),
	        "assertion: type %u file %s text %s", e.type, e.file, e.text);
	exitlog_turnoff(&e, 6, 5);
	CHECK(e.type == 1 && e.code == 6 && !strcmp(e.text, "Shutdown_By_Register") &&
	                !strcmp(e.file, "TurnOff!"),
	        "turn-off");
	CHECK(!strcmp(exitlog_turnoff_text(42), "Undefined"), "unknown reason");

	/* The SGOLD's: version 3, an abort is type 2 with its code. */
	exitlog_as_stock(&e, 3);
	CHECK(e.version == 3 && e.type == 1 && e.field_0e == 1, "SGOLD turn-off");
	f.log = log;
	f.log_len = sizeof(log);
	exitlog_fault(&e, &f);
	exitlog_as_stock(&e, 3);
	CHECK(e.version == 3 && e.type == 2 && e.code == 0x205 && e.address == 0xA0001234 && !e.field_0e,
	        "SGOLD data abort");
	char name[80];
	exitlog_name(&e, name, sizeof(name));
	CHECK(!strcmp(name, "Data Abort A0001234"), "SGOLD abort's name: %s", name);
	exitlog_fault(&e, &f);
	exitlog_as_stock(&e, 4);
	CHECK(e.version == 4 && e.type == 7, "SGOLD2 data abort stays");
}

static uint8_t g_back[0x8000];
static uint32_t g_back_len;
static char g_notes[256];

static int back_emit(const char *text, uint32_t n, bool note, void *ctx) {
	(void)ctx;
	if (note) {
		strncat(g_notes, text, n < 120 ? n : 120);
	} else {
		memcpy(g_back + g_back_len, text, n);
		g_back_len += n;
	}
	return 0;
}

static int back(struct mem *m, uint16_t seq) {
	static uint8_t part[EXITLOG_PART];
	struct siesexit_scan s;

	g_back_len = 0;
	memset(g_notes, 0, sizeof(g_notes));
	siesexit_scan(&m->f, &s);
	return exitlog_read_report(&m->f, &s, seq, part, back_emit, NULL);
}

static struct exitlog_crash g_out;

/* As the panic does it: pieces of uneven length. */
static int crash(struct mem *m, const struct siesexit_exit *e, const uint8_t *report, uint32_t len) {
	int ret = exitlog_crash_begin(&g_out, &m->f, INFO, e);

	for (uint32_t at = 0, n; ret == 0 && at < len; at += n) {
		n = at % 311 + 1 < len - at ? at % 311 + 1 : len - at;
		ret = exitlog_crash_put(&g_out, report + at, n);
	}
	return ret < 0 ? ret : exitlog_crash_end(&g_out);
}

static void cycle(enum siesexit_layout layout, uint32_t size) {
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e, got, off_rec;
	struct exitlog_boot b;
	static uint8_t report[8900], buf[EXITLOG_BUF];
	uint32_t pos = 0, off;
	uint16_t seq;
	struct exitlog_open o;
	const struct exitlog_store store = {&m, st_save, st_load, st_done};
	const char *name = layout == SIESEXIT_AHALF ? "a-half" : "contiguous";

	for (unsigned i = 0; i < sizeof(report); i++)
		report[i] = (uint8_t)(i * 7);
	mem_init(&m, size, layout);
	exitlog_turnoff(&off_rec, 4, 100);

	/* First start on an erased region: header, info, turn-off record. */
	CHECK(exitlog_boot_open(&m.f, &s, &store, buf, sizeof(buf), &o) == 0 && !o.damaged && !o.saved, "%s: open", name);
	CHECK(exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) == 0, "%s: nothing yet", name);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, &store, buf, sizeof(buf), &b) == 0 &&
	                b.info == 0 && b.turnoff == 0 && b.turnoff_seq == 1 && !b.rewrite,
	        "%s: first start (info %d turnoff %d seq %u)", name, b.info, b.turnoff, b.turnoff_seq);
	stock_ok(&m, "first start");

	/* A crash: exit record seq 2 and the report. */
	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	CHECK(crash(&m, &e, report, sizeof(report)) == 0 && g_out.written == sizeof(report) &&
	                !g_out.cut && g_out.seq == 2,
	        "%s: crash (%s %d)", name, g_out.step, g_out.err);
	stock_ok(&m, "crash");

	/* The next start: the turn-off record (checked as the stock's own) and the crash. */
	pos = 0;
	CHECK(exitlog_boot_open(&m.f, &s, &store, buf, sizeof(buf), &o) == 0, "%s: open 2", name);
	int found = 0;
	while (exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) > 0) {
		found++;
		if (got.type == 7) {
			CHECK(seq == 2, "%s: crash seq %u", name, seq);
			CHECK(back(&m, seq) == 0 && g_back_len == sizeof(report) && !g_notes[0] &&
			                !memcmp(g_back, report, g_back_len),
			        "%s: report back", name);
		}
		CHECK(siesexit_mark(&m.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED) == 0, "%s: mark",
		        name);
	}
	CHECK(found == 2, "%s: %d unchecked", name, found);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, &store, buf, sizeof(buf), &b) == 0 &&
	                b.info == 1 && b.turnoff_seq == 3,
	        "%s: second start (info %d seq %u)", name, b.info, b.turnoff_seq);
	stock_ok(&m, "second start");
	pos = 0;
	siesexit_scan(&m.f, &s);
	CHECK(exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) == 1 && seq == 3 &&
	                got.type == 1,
	        "%s: only the new turn-off is unchecked", name);

	/* A fault in the middle of a part: what was whole stays, the rest goes on behind it. */
	exitlog_crash_begin(&g_out, &m.f, INFO, &e);
	exitlog_crash_put(&g_out, report, EXITLOG_PART);
	exitlog_crash_put(&g_out, report, 1000);
	siesexit_write_payload_no(&m.f, &g_out.s, EXITLOG_KIND, g_out.seq, g_out.no, report, 300, 0);
	m.p[layout == SIESEXIT_AHALF ? (g_out.s.end - 40) / 16 * 32 : g_out.s.end - 40] = 0;
	CHECK(exitlog_crash_resume(&g_out) == 0 && exitlog_crash_put(&g_out, "after", 5) == 0 &&
	                exitlog_crash_end(&g_out) == 0 && back(&m, g_out.seq) == 0,
	        "%s: resumed (%s %d)", name, g_out.step, g_out.err);
	CHECK(g_back_len == EXITLOG_PART + 1005 && !memcmp(g_back + g_back_len - 5, "after", 5) &&
	                strstr(g_notes, "damaged"),
	        "%s: resumed report %u bytes, %s", name, (unsigned)g_back_len, g_notes);

	/* Crashes until not even the exit record fits: each report that doesn't fit whole is there up
	 * to where it was cut, and says so; the reserve always stays. */
	int crashes = 0, cut = 0;
	uint16_t whole = 0;
	for (;;) {
		int ret = crash(&m, &e, report, sizeof(report));
		stock_ok(&m, "filling");
		if (ret < 0)
			break;
		crashes++;
		if (!g_out.cut) {
			whole = g_out.seq;
			continue;
		}
		cut++;
		CHECK(g_out.written + g_out.cut == sizeof(report), "%s: %u + %u", name,
		        (unsigned)g_out.written, (unsigned)g_out.cut);
		if (g_out.written)
			CHECK(back(&m, g_out.seq) == 0 && g_back_len == g_out.written &&
			                !memcmp(g_back, report, g_back_len) && strstr(g_notes, "was cut"),
			        "%s: cut report back, %s", name, g_notes);
		CHECK(siesexit_scan(&m.f, &s) == 0 && s.free >= EXITLOG_RESERVE, "%s: reserve", name);
	}
	CHECK(crashes > cut && cut >= 1 && g_out.err == SIESEXIT_ERR_NOSPC,
	        "%s: %d crashes, %d cut", name, crashes, cut);
	/* The start after: compaction leaves room for a whole crash again. */
	CHECK(exitlog_boot_open(&m.f, &s, &store, buf, sizeof(buf), &o) == 0, "%s: open 3", name);
	const uint16_t newest = s.seq;
	for (pos = 0; exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) > 0;)
		siesexit_mark(&m.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, &store, buf, sizeof(buf), &b) == 0 &&
	                b.rewrite == EXITLOG_WITH_FILE && b.free >= exitlog_crash_space(exitlog_report_max(&m.f)) + EXITLOG_RESERVE,
	        "%s: compacted %d, free %u", name, b.rewrite, (unsigned)b.free);
	stock_ok(&m, "compacted");
	/* The newest crashes are still there though they were read, the last whole report too. */
	uint32_t at_seq[2];
	CHECK(exitlog_newest(&m.f, at_seq, 2) == 2 && siesexit_read_exit(&m.f, at_seq[1], &got, &seq) == 0 &&
	                seq == newest && got.type == 7,
	        "%s: the newest crash kept (seq %u of %u)", name, seq, newest);
	CHECK(back(&m, whole) == 0 && g_back_len == sizeof(report) &&
	                !memcmp(g_back, report, g_back_len),
	        "%s: the last whole report kept", name);

	/* The next start has room for the longest report: nothing to erase. */
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, &store, buf, sizeof(buf), &b) == 0 && !b.rewrite,
	        "%s: compacted again", name);

	/* A damaged region: the crash writes nothing. */
	uint32_t at = layout == SIESEXIT_AHALF ? (s.end / 16) * 32 + s.end % 16 + 32 * 4 : s.end + 64;
	m.p[at] = 0;
	CHECK(crash(&m, &e, report, sizeof(report)) == SIESEXIT_ERR_CORRUPT &&
	                !strcmp(g_out.step, "damaged"),
	        "%s: damaged region refused", name);
	mem_free(&m);
}

/* What Developer's Exit log shows: the newest records first, and one as text. */
/* A phone that crashes at every start: never an erase in the crash itself, a compaction only every
 * few starts, and the last crash's report whole each time. */
static void crash_loop(enum siesexit_layout layout, uint32_t size) {
	enum { STARTS = 200 };
	static uint8_t report[9000], buf[EXITLOG_BUF];
	const char *name = layout == SIESEXIT_AHALF ? "a-half" : "contiguous";
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e, got, off_rec;
	struct exitlog_boot b;
	int compactions = 0;

	mem_init(&m, size, layout);
	exitlog_turnoff(&off_rec, 8, 100);
	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	for (int i = 0; i < STARTS; i++) {
		uint32_t pos = 0, off;
		uint16_t seq;
		struct exitlog_open o;
		const struct exitlog_store store = {&m, st_save, st_load, st_done};
		CHECK(exitlog_boot_open(&m.f, &s, &store, buf, sizeof(buf), &o) == 0 && !o.damaged && !o.saved, "%s: start %d", name, i);
		while (exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) > 0) {
			if (got.type == 7)
				CHECK(back(&m, seq) == 0 && g_back_len == sizeof(report) && g_back[5] == (uint8_t)(i - 1),
				        "%s: start %d: the report before", name, i);
			siesexit_mark(&m.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
		}
		CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, &store, buf, sizeof(buf), &b) == 0, "%s: finish %d",
		        name, i);
		compactions += b.rewrite == EXITLOG_WITH_FILE;
		memset(report, i, sizeof(report));
		const int before = m.erases;
		CHECK(crash(&m, &e, report, sizeof(report)) == 0 && !g_out.cut && m.erases == before,
		        "%s: crash %d", name, i);
		stock_ok(&m, "crash loop");
	}
	CHECK(compactions && compactions <= STARTS / 2, "%s: %d compactions in %d starts", name, compactions,
	        STARTS);
	printf("test_exitlog: %s: %d compactions in %d starts that all crash\n", name, compactions, STARTS);
	mem_free(&m);
}

enum { SEQS = 64 };

/* What a reader finds: 1 the record, 2 with its whole report (the bytes are seq's), 3 also checked. */
static void look(struct mem *m, uint32_t len, uint8_t have[SEQS]) {
	struct siesexit_walk w;
	struct siesexit_rec r;
	struct siesexit_exit e;
	uint16_t seq;

	siesexit_walk_init(&w, siesexit_capacity(&m->f));
	while (siesexit_walk_next(&m->f, &w, &r) > 0) {
		if (r.kind != SIESEXIT_KIND_EXIT || siesexit_read_exit(&m->f, r.off, &e, &seq) || seq >= SEQS ||
		        r.status >= SIESEXIT_ST_BODY)
			continue;
		uint8_t what = 1;
		if (back(m, seq) == 0 && g_back_len == len && g_back[0] == (uint8_t)seq &&
		        !memcmp(g_back, g_back + 1, len - 1))
			what = r.status == SIESEXIT_ST_DONE ? 2 : 3;
		if (what > have[seq])
			have[seq] = what;
	}
}

/* The records in a file of the store, by a flash that holds just them. */
static void look_file(const uint8_t *file, uint32_t file_len, uint32_t len, uint8_t have[SEQS]) {
	struct mem m;
	uint32_t recs;

	if (!file_len)
		return;
	mem_init(&m, 0x20000, SIESEXIT_CONTIGUOUS);
	memcpy(&recs, file + 4, 4);
	memcpy(m.p, file + 16, recs < file_len - 16 ? recs : file_len - 16);
	look(&m, len, have);
	mem_free(&m);
}

static uint32_t g_buf_size = EXITLOG_BUF; /* of the next starts */

/* A start as fw89_logs.c does it; copied[seq]: the crash's whole report went to /data. */
static int start(struct mem *m, uint32_t len, uint8_t copied[SEQS], struct exitlog_open *o,
        struct exitlog_boot *b) {
	static uint8_t buf[EXITLOG_BUF];
	const struct exitlog_store store = {m, st_save, st_load, st_done};
	struct siesexit_scan s;
	struct siesexit_exit e, off_rec;
	uint32_t pos = 0, off;
	uint16_t seq;

	memset(b, 0, sizeof(*b));
	if (exitlog_boot_open(&m->f, &s, &store, buf, g_buf_size, o) < 0)
		return -1;
	while (exitlog_next_unchecked(&m->f, &s, &pos, &off, &seq, &e) > 0) {
		if (e.type != SIESEXIT_TYPE_TURNOFF) {
			if (m->off || m->data)
				continue;
			if (back(m, seq) == 0 && g_back_len == len && seq < SEQS)
				copied[seq] = 1;
		}
		siesexit_mark(&m->f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
	}
	exitlog_turnoff(&off_rec, 4, 100);
	return exitlog_boot_finish(&m->f, &s, INFO, &off_rec, o->saved < 0 ? NULL : &store, buf,
	        g_buf_size, b);
}

enum region { NEARLY_FULL, DIRTY_TAIL, STATUS_FF, BAD_STATUS, NO_HEADER, REGIONS };
static const char *const g_regions[] = {"nearly full", "a byte behind the end", "a status FF", "a bad status",
        "no header"};

/* Five crashes in the newest 24 KiB, the last two unchecked, in a region that the start rewrites. */
static void fill_region(struct mem *m, enum region how, uint32_t len) {
	static const char pad[250];
	struct siesexit_scan s;
	struct siesexit_exit e;
	uint8_t report[4000];
	uint16_t seq;

	siesexit_scan(&m->f, &s);
	siesexit_prepare(&m->f, &s);
	siesexit_write_info(&m->f, &s, INFO, EXITLOG_RESERVE);
	while (how == NEARLY_FULL && s.free > 0x7000)
		siesexit_append(&m->f, &s, 0, 9, pad, sizeof(pad), 0);
	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	for (int i = 0; i < 5; i++) {
		memset(report, s.seq + 1, len);
		CHECK(crash(m, &e, report, len) == 0 && !g_out.cut, "crash %d", i);
		siesexit_scan(&m->f, &s);
		if (i < 3)
			siesexit_mark(&m->f, &s, s.seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
	}
	siesexit_scan(&m->f, &s);
	seq = s.seq;
	CHECK(seq == 5, "seq %u", seq);
	const bool half = m->f.layout == SIESEXIT_AHALF;
	uint32_t at = how == DIRTY_TAIL ? s.end + 64 : how == BAD_STATUS ? s.end + 3 : how == NO_HEADER ? 2 : s.end;
	static const uint8_t bad[] = {[DIRTY_TAIL] = 0, [STATUS_FF] = 0, [BAD_STATUS] = 0xF4, [NO_HEADER] = 0};
	if (how != NEARLY_FULL)
		m->p[half ? at / 16 * 32 + at % 16 : at] = bad[how];
	if (how == BAD_STATUS)
		for (uint32_t i = 0; i < 3; i++) {
			static const uint8_t h[] = {0, 20, 9};
			at = s.end + i;
			m->p[half ? at / 16 * 32 + at % 16 : at] = h[i];
		}
}

static const char *const g_states[] = {"/data fine", "/data full", "/data read-only", "/data missing",
        "a file that can't be read"};

/* A report of the longest kind, all its bytes seq's: whether it is whole in the region. */
static bool whole_report(struct mem *m, uint16_t seq) {
	return back(m, seq) == 0 && !g_notes[0] && g_back_len == exitlog_report_max(&m->f) &&
	       g_back[0] == (uint8_t)seq && !memcmp(g_back, g_back + 1, g_back_len - 1);
}

/* The longest report; its sequence, 0: it isn't whole in the region. */
static uint16_t long_crash(struct mem *m, uint16_t expected) {
	static uint8_t report[EXITLOG_REPORT];
	struct siesexit_exit e;

	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	memset(report, expected, sizeof(report));
	const int erases = m->erases;
	const bool ok = crash(m, &e, report, exitlog_report_max(&m->f)) == 0 && !g_out.cut &&
	                g_out.seq == expected && m->erases == erases;
	return ok && whole_report(m, expected) ? expected : 0;
}

static uint16_t newest_seq(struct mem *m) {
	struct siesexit_scan s;

	siesexit_scan(&m->f, &s);
	return s.seq;
}

/* Whatever /data does, and with little memory too, the start leaves room for the longest report, and
 * the newest crash before it stays. */
static void always_room(enum siesexit_layout layout, uint32_t size) {
	static const uint32_t sizes[] = {EXITLOG_BUF, EXITLOG_BUF / 2, 1024};
	struct mem m;
	struct exitlog_open o;
	struct exitlog_boot b;
	uint8_t copied[SEQS];

	for (int state = DATA_OK; state < DATA_STATES; state++)
		for (int how = 0; how < REGIONS; how++)
			for (unsigned k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
				uint8_t have[SEQS] = {0};
				char name[96];
				snprintf(name, sizeof(name), "%s, %s, %u bytes of memory", g_states[state], g_regions[how],
				        (unsigned)sizes[k]);
				mem_init(&m, size, layout);
				fill_region(&m, how, 3500);
				/* Not a byte more than the reserve is left. */
				static const char pad[60];
				struct siesexit_scan s;
				siesexit_scan(&m.f, &s);
				while (how == NEARLY_FULL &&
				        siesexit_append(&m.f, &s, 0, 9, pad, sizeof(pad), EXITLOG_RESERVE) == 0)
					;
				m.data = state;
				g_buf_size = sizes[k];
				start(&m, 3500, copied, &o, &b);
				stock_ok(&m, name);
				look(&m, 3500, have);
				CHECK(have[5] >= (k == 2 ? 1 : 2) && (k == 2 || have[4] >= 2), "%s: the unread crashes: %u %u",
				        name, have[4], have[5]);
				const uint16_t next = (uint16_t)(newest_seq(&m) + 1);
				CHECK(long_crash(&m, next) == next, "%s: a crash then: %s %d, %u cut", name, g_out.step,
				        g_out.err, (unsigned)g_out.cut);
				stock_ok(&m, name);
				start(&m, 3500, copied, &o, &b);
				CHECK(k == 2 || whole_report(&m, next), "%s: its report after the next start", name);
				mem_free(&m);
			}
	g_buf_size = EXITLOG_BUF;
}

/* Without /data nothing is erased as long as the longest report fits, and no start leaves less. */
static void put_off(enum siesexit_layout layout, uint32_t size) {
	static const char pad[60];
	struct mem m;
	struct siesexit_scan s;
	struct exitlog_open o;
	struct exitlog_boot b;
	uint8_t copied[SEQS];
	unsigned ways[4] = {0};

	for (uint32_t used = 0x100; used < siesexit_capacity(&(siesexit_flash){.size = size, .layout = (uint8_t)layout});
	        used += 0x3C1) {
		mem_init(&m, size, layout);
		m.data = DATA_FULL;
		siesexit_scan(&m.f, &s);
		siesexit_prepare(&m.f, &s);
		const uint16_t first = long_crash(&m, 1);
		siesexit_scan(&m.f, &s);
		while (s.end < used && siesexit_append(&m.f, &s, 0, 9, pad, sizeof(pad), 0) == 0)
			;
		const uint32_t before = s.free;
		CHECK(start(&m, 0, copied, &o, &b) == 0 && b.rewrite >= 0 && m.erases == (b.rewrite == EXITLOG_FROM_RAM),
		        "%u used: start: %d", (unsigned)used, b.rewrite);
		ways[b.rewrite]++;
		CHECK(first == 1 && whole_report(&m, 1), "%u used: the unread crash", (unsigned)used);
		const uint16_t next = (uint16_t)(newest_seq(&m) + 1);
		CHECK(long_crash(&m, next) == next, "%u used, %u free, way %d: the next crash", (unsigned)used,
		        (unsigned)before, b.rewrite);
		mem_free(&m);
	}
	CHECK(ways[EXITLOG_NOT_NEEDED] && ways[EXITLOG_PUT_OFF] && ways[EXITLOG_FROM_RAM] && !ways[EXITLOG_WITH_FILE],
	        "ways: %u %u %u", ways[0], ways[2], ways[3]);
}

/* A phone whose /data takes nothing and that crashes at every start with the longest report. */
static void crash_loop_without_data(enum siesexit_layout layout, uint32_t size) {
	enum { STARTS = 50 };
	const char *name = layout == SIESEXIT_AHALF ? "a-half" : "contiguous";
	uint8_t copied[SEQS];

	for (int state = DATA_FULL; state < DATA_STATES; state++) {
		struct mem m;
		struct exitlog_open o;
		struct exitlog_boot b;
		uint16_t last = 0, before = 0;
		mem_init(&m, size, layout);
		m.data = state;
		for (int i = 0; i < STARTS; i++) {
			start(&m, 0, copied, &o, &b);
			stock_ok(&m, name);
			CHECK(!last || whole_report(&m, last), "%s, %s: start %d: the crash before", name, g_states[state], i);
			CHECK(!before || whole_report(&m, before), "%s, %s: start %d: the one before that", name,
			        g_states[state], i);
			before = last;
			last = (uint16_t)(newest_seq(&m) + 1);
			CHECK(long_crash(&m, last) == last, "%s, %s: crash %d: %s %d, %u cut", name, g_states[state], i,
			        g_out.step, g_out.err, (unsigned)g_out.cut);
		}
		printf("test_exitlog: %s, %s: %d rewrites in %d starts that all crash\n", name, g_states[state],
		        m.erases, STARTS);
		mem_free(&m);
	}
}

/* Everything that could be read before the start can be read after the next one, whatever the power
 * does in between and with a crash that comes before the next start gets to EXIT, too. */
static void nothing_lost(enum siesexit_layout layout, uint32_t size) {
	enum { LEN = 3500 };
	static uint8_t base[0x40000], report[LEN];
	struct mem m;
	struct exitlog_open o;
	struct exitlog_boot b;
	struct siesexit_exit e;
	unsigned cuts = 0, restored = 0, aside = 0;

	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	for (int how = 0; how < REGIONS; how++) {
		mem_init(&m, size, layout);
		fill_region(&m, how, LEN);
		memcpy(base, m.p, size);

		/* Without /data all of them stay too, the last two still unread. */
		uint8_t copied[SEQS] = {0}, have[SEQS] = {0};
		m.data = DATA_FULL;
		start(&m, LEN, copied, &o, &b);
		CHECK(b.rewrite == EXITLOG_FROM_RAM && m.erases == 1 && b.unread == 2 && !b.dropped,
		        "%s: no /data: %d", g_regions[how], b.rewrite);
		look(&m, LEN, have);
		for (int seq = 1; seq <= 5; seq++)
			CHECK(have[seq] == (seq < 4 ? 3 : 2), "%s: no /data: seq %d: %u", g_regions[how], seq, have[seq]);

		memcpy(m.p, base, size);
		m.data = DATA_OK;
		m.ops = 0;
		m.erases = 0;
		memset(have, 0, sizeof(have));
		CHECK(start(&m, LEN, copied, &o, &b) == 0 && b.rewrite == EXITLOG_WITH_FILE && m.erases == 1 &&
		                !o.damaged == (how == NEARLY_FULL) && !m.file_len && copied[4] && copied[5],
		        "%s: start %d, flags %x", g_regions[how], b.rewrite, (unsigned)o.damaged);
		stock_ok(&m, g_regions[how]);
		look(&m, LEN, have);
		for (int seq = 1; seq <= 5; seq++)
			CHECK(have[seq] == 3, "%s: seq %d after the start: %u", g_regions[how], seq, have[seq]);
		CHECK(have[6] == 1, "%s: the turn-off", g_regions[how]);
		const unsigned ops = m.ops, saved_at = m.saved_at;

		for (int again = 0; again < 3; again++)
			for (g_cut_erase = 0; g_cut_erase < 3; g_cut_erase++)
				for (unsigned cut = 0; cut < ops; cut++) {
					/* Each one around the save and the erase and at the end, some of the many of the
					 * write-back. */
					if (cut > saved_at + 12 && cut + 12 < ops && cut % 211)
						continue;
					if (g_cut_erase && cut != saved_at)
						continue;
					memcpy(m.p, base, size);
					memset(copied, 0, sizeof(copied));
					memset(have, 0, sizeof(have));
					m.file_len = m.aside_len = 0;
					m.left = (long)cut;
					start(&m, LEN, copied, &o, &b);
					CHECK(m.off, "%s: cut %u", g_regions[how], cut);
					m.off = false;
					m.left = -1;
					uint16_t new_seq = 0;
					/* 1: a second cut, in what the next start does; 2: a crash before it */
					if (again == 1) {
						m.left = (long)(cut * 7 % ops);
						start(&m, LEN, copied, &o, &b);
						m.off = false;
						m.left = -1;
					} else if (again == 2) {
						memset(report, 0x77, sizeof(report));
						if (crash(&m, &e, report, sizeof(report)) == 0)
							new_seq = g_out.seq;
					}
					uint8_t got[SEQS] = {0};
					int ret = start(&m, LEN, got, &o, &b);
					CHECK(ret == 0, "%s: %d: start after cut %u: %d", g_regions[how], again, cut, ret);
					restored += o.saved == 1;
					aside += o.saved == 2;
					stock_ok(&m, "after a cut");
					CHECK(!m.file_len, "%s: cut %u: the file is gone", g_regions[how], cut);
					look(&m, LEN, have);
					look_file(m.aside, m.aside_len, LEN, have);
					for (int seq = 1; seq <= 5; seq++) {
						CHECK(have[seq] >= 2,
						        "%s: %d/%d: cut %u: seq %d is lost (%u)", g_regions[how], again,
						        g_cut_erase, cut, seq, have[seq]);
						CHECK(seq < 4 || copied[seq] || got[seq], "%s: cut %u: seq %d not copied",
						        g_regions[how], cut, seq);
					}
					CHECK(!new_seq || got[new_seq], "%s: cut %u: the crash after it, seq %u",
					        g_regions[how], cut, new_seq);
					cuts++;
				}
		mem_free(&m);
	}
	CHECK(restored > 100 && aside > 10, "%u restored, %u put aside", restored, aside);
	printf("test_exitlog: %u cuts, %u regions restored, %u files put aside\n", cuts, restored, aside);
}

/* A record that says it is an exit record and isn't one doesn't hide the crash behind it. */
static void odd_record(void) {
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e;
	uint32_t pos = 0, off;
	uint16_t seq;

	mem_init(&m, 0x20000, SIESEXIT_CONTIGUOUS);
	siesexit_format(&m.f, &s);
	siesexit_write_info(&m.f, &s, INFO, EXITLOG_RESERVE);
	siesexit_append(&m.f, &s, 0, SIESEXIT_KIND_EXIT, "\1\0short", 7, EXITLOG_RESERVE);
	exitlog_turnoff(&e, 4, 100);
	siesexit_write_exit(&m.f, &s, &e, EXITLOG_RESERVE, &seq);
	const uint16_t want = seq;
	CHECK(exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &e) == 1 && seq == want, "behind an odd record");
	mem_free(&m);
}

static void mark(void) {
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e;
	char text[1200];
	uint32_t off;
	uint16_t seq;

	CHECK(!exitlog_mark_text(0, text, sizeof(text))[0], "no mark");
	CHECK(!exitlog_mark_text(0xFFFFAD00, text, sizeof(text))[0], "the stock's marker");
	exitlog_mark_text(HAL_RTC_MARK(HAL_RTC_MARK_WOKEN, 0, 200), text, sizeof(text));
	CHECK(!strcmp(text, "awake after deep sleep 200"), "%s", text);

	mem_init(&m, 0x20000, SIESEXIT_CONTIGUOUS);
	siesexit_format(&m.f, &s);
	siesexit_write_info(&m.f, &s, INFO, EXITLOG_RESERVE);
	exitlog_turnoff(&e, 8, 100);
	exitlog_turnoff_mark(&e, HAL_RTC_MARK(HAL_RTC_MARK_ASLEEP_OFF, 475, 7) |
	                                 HAL_SCCU_STEP_PLL_LOCK << HAL_RTC_MARK_STEP_SHIFT);
	CHECK(siesexit_write_exit(&m.f, &s, &e, EXITLOG_RESERVE, &seq) == 0 &&
	                exitlog_newest(&m.f, &off, 1) == 1 &&
	                exitlog_text(&m.f, off, text, sizeof(text)) > 0 &&
	                strstr(text, "\nbefore it: in deep sleep 7 of 475 frames, GSM off: the PLL did not lock\n"),
	        "%s", text);
	stock_ok(&m, "mark");
	exitlog_turnoff(&e, 8, 100);
	exitlog_turnoff_mark(&e, 0);
	CHECK(!e.context[0], "none given");

	/* Which turn-offs are recorded, and shown. */
	const uint32_t as_asked = HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0), awake = HAL_RTC_MARK(HAL_RTC_MARK_AWAKE, 0, 0);
	static const bool fault[] = {false, false, false, true, true, true, false, true, true, true};
	for (uint8_t i = 0; i < sizeof(fault); i++) {
		exitlog_turnoff(&e, i, 100);
		CHECK(exitlog_turnoff_fault(&e) == fault[i], "reason %u without a mark", i);
		exitlog_turnoff_mark(&e, as_asked);
		CHECK(exitlog_turnoff_fault(&e) == fault[i], "reason %u, as asked", i);
		exitlog_turnoff(&e, i, 100);
		exitlog_turnoff_mark(&e, awake);
		CHECK(exitlog_turnoff_fault(&e) == (fault[i] || i == PMIC_TURNOFF_BY_REGISTER || i == PMIC_TURNOFF_UNDEFINED),
		        "reason %u while running", i);
	}
	exitlog_turnoff(&e, PMIC_TURNOFF_BY_REGISTER, 100);
	siesexit_write_exit(&m.f, &s, &e, EXITLOG_RESERVE, &seq);
	uint32_t shown[4];
	CHECK(exitlog_newest(&m.f, shown, 4) == 1 && shown[0] == off, "an ordinary turn-off isn't listed");
	mem_free(&m);
}

static void viewer(enum siesexit_layout layout) {
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e;
	char text[1024], tiny[8];
	uint32_t ids[3];
	uint16_t seq;

	mem_init(&m, 0x20000, layout);
	CHECK(exitlog_newest(&m.f, ids, 3) == 0, "viewer: an erased region has no records");
	siesexit_scan(&m.f, &s);
	siesexit_prepare(&m.f, &s);
	siesexit_write_info(&m.f, &s, INFO, 0);
	for (uint8_t i = 1; i <= 4; i++) {
		exitlog_turnoff(&e, i, 1798209343);
		siesexit_write_exit(&m.f, &s, &e, 0, &seq);
	}
	static const char *const newer[SIESEXIT_INFO_STRINGS] = {"FW89 9.9.9", "", "", "", ""};
	siesexit_write_info(&m.f, &s, newer, 0);
	memset(&e, 0, sizeof(e));
	e.type = SIESEXIT_TYPE_CPU;
	e.code = SIESEXIT_CODE_DABORT;
	memcpy(e.text, "Address: \x01\xFF", 12);
	memset(e.file, 'F', sizeof(e.file)); /* no NUL */
	e.regs[15] = 0xA0001234;
	siesexit_write_exit(&m.f, &s, &e, 0, &seq);

	CHECK(exitlog_newest(&m.f, ids, 3) == 3 && ids[0] > ids[1] && ids[1] > ids[2],
	        "viewer: three newest");
	siesexit_read_exit(&m.f, ids[0], &e, &seq);
	exitlog_name(&e, text, sizeof(text));
	CHECK(seq == 5 && !strcmp(text, "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF Address: ??"),
	        "viewer: crash name %s", text);
	CHECK(exitlog_text(&m.f, ids[0], text, sizeof(text)) == (int)strlen(text) &&
	                strstr(text, "\n#5 CPU fault 0x0205 counter 0\nno time\nFW89 "
	                             "9.9.9\naddr=00000000 id=0 "
	                             "cpsr=00000000\nr0  00000000 00000000\n") &&
	                strstr(text, "r14 00000000 a0001234\n"),
	        "viewer: crash text\n%s", text);
	CHECK(exitlog_text(&m.f, ids[1], text, sizeof(text)) > 0 &&
	                !strncmp(text,
	                        "TurnOff! Undervoltage_REG_2a\n#4 turn-off 0x0004 counter 0\n"
	                        "2026-12-25 14:35:43 (next start)\nFW89 0.1.0 0123abcd-debug",
	                        100) &&
	                !strstr(text, "r14") && !strstr(text, "\n\n"),
	        "viewer: turn-off text\n%s", text);
	siesexit_read_exit(&m.f, ids[1], &e, &seq);
	exitlog_name(&e, text, sizeof(text));
	CHECK(!strcmp(text, "REG 2a low"), "viewer: turn-off name %s", text);
	strcpy(e.text, "Something_Else");
	exitlog_name(&e, text, sizeof(text));
	CHECK(!strcmp(text, "Something_Else"), "viewer: another text for that code: %s", text);
	exitlog_fault(&e, &(struct exitlog_fault){.log = (const uint8_t *)"Data abort. PC: a0001234",
	                          .log_len = 24,
	                          .regs = (const uint32_t[16]){[15] = 0xA0001234}});
	exitlog_name(&e, text, sizeof(text));
	CHECK(!strcmp(text, "Data Abort A0001234"), "viewer: fault name %s", text);
	CHECK(exitlog_text(&m.f, ids[0], tiny, sizeof(tiny)) == 7 && strlen(tiny) == 7,
	        "viewer: cut text");
	mem_free(&m);
}

int main(void) {
	viewer(SIESEXIT_AHALF);
	viewer(SIESEXIT_CONTIGUOUS);
	fault_kinds();
	cycle(SIESEXIT_AHALF, 0x40000);
	cycle(SIESEXIT_CONTIGUOUS, 0x20000);
	crash_loop(SIESEXIT_AHALF, 0x40000);
	crash_loop(SIESEXIT_CONTIGUOUS, 0x20000);
	nothing_lost(SIESEXIT_AHALF, 0x40000);
	nothing_lost(SIESEXIT_CONTIGUOUS, 0x20000);
	always_room(SIESEXIT_AHALF, 0x40000);
	always_room(SIESEXIT_CONTIGUOUS, 0x20000);
	put_off(SIESEXIT_AHALF, 0x40000);
	put_off(SIESEXIT_CONTIGUOUS, 0x20000);
	crash_loop_without_data(SIESEXIT_AHALF, 0x40000);
	crash_loop_without_data(SIESEXIT_CONTIGUOUS, 0x20000);
	odd_record();
	mark();
	if (g_fail)
		return 1;
	printf("test_exitlog: ok\n");
	return 0;
}
