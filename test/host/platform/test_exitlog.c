/* SPDX-License-Identifier: MIT */
/*
 * platform/exitlog.h over an in-memory flash in both layouts: a crash, the next start, a region
 * that fills up, a damaged one, the exit record's fields. After each step the region must pass
 * siesexit's model of the stock's checks (third_party/siesexit/tests/stock_model.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <platform/exitlog.h>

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
	int bad; /* a program that sets a bit, crosses 16 bytes or leaves the A half */
};

static int m_read(siesexit_flash *f, uint32_t off, void *buf, uint32_t len) {
	memcpy(buf, ((struct mem *)f->ctx)->p + off, len);
	return 0;
}

static int m_program(siesexit_flash *f, uint32_t off, const void *buf, uint32_t len) {
	struct mem *m = f->ctx;
	const uint8_t *b = buf;
	if (off / 16 != (off + len - 1) / 16 || (f->layout == SIESEXIT_AHALF && off % 32 >= 16))
		m->bad++;
	for (uint32_t i = 0; i < len; i++) {
		if ((m->p[off + i] & b[i]) != b[i])
			m->bad++;
		m->p[off + i] &= b[i];
	}
	return 0;
}

static int m_erase(siesexit_flash *f) {
	memset(((struct mem *)f->ctx)->p, 0xFF, f->size);
	return 0;
}

static void mem_init(struct mem *m, uint32_t size, enum siesexit_layout layout) {
	m->p = malloc(size);
	memset(m->p, 0xFF, size);
	m->bad = 0;
	m->f = (siesexit_flash){.ctx = m, .size = size, .layout = (uint8_t)layout, .read = m_read,
	        .program = m_program, .erase = m_erase};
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
}

static void cycle(enum siesexit_layout layout, uint32_t size) {
	struct mem m;
	struct siesexit_scan s;
	struct siesexit_exit e, got, off_rec;
	struct exitlog_crash out;
	struct exitlog_boot b;
	static uint8_t report[8900], back[8900], buf[EXITLOG_BUF];
	uint32_t pos = 0, off, len;
	uint16_t seq;
	bool formatted;
	const char *name = layout == SIESEXIT_AHALF ? "a-half" : "contiguous";

	for (unsigned i = 0; i < sizeof(report); i++)
		report[i] = (uint8_t)(i * 7);
	mem_init(&m, size, layout);
	exitlog_turnoff(&off_rec, 4, 100);

	/* First start on an erased region: header, info, turn-off record. */
	CHECK(exitlog_boot_open(&m.f, &s, &formatted) == 0 && !formatted, "%s: open", name);
	CHECK(exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) == 0, "%s: nothing yet", name);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, sizeof(report), buf, sizeof(buf), &b) == 0 &&
	                b.info == 0 && b.turnoff == 0 && b.turnoff_seq == 1 && b.compacted == 0,
	        "%s: first start (info %d turnoff %d seq %u)", name, b.info, b.turnoff, b.turnoff_seq);
	stock_ok(&m, "first start");

	/* A crash: exit record seq 2 and the report. */
	exitlog_turnoff(&e, 0, 0);
	e.type = 7;
	CHECK(exitlog_write_crash(&m.f, INFO, &e, report, sizeof(report), &out) == 0 && out.report &&
	                out.seq == 2,
	        "%s: crash (%s %d)", name, out.step, out.err);
	stock_ok(&m, "crash");

	/* The next start: the turn-off record (checked as the stock's own) and the crash. */
	pos = 0;
	CHECK(exitlog_boot_open(&m.f, &s, &formatted) == 0, "%s: open 2", name);
	int found = 0;
	while (exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) > 0) {
		found++;
		if (got.type == 7) {
			CHECK(seq == 2, "%s: crash seq %u", name, seq);
			CHECK(siesexit_read_payload(&m.f, &s, EXITLOG_KIND, seq, back, sizeof(back), &len) ==
			                        0 &&
			                len == sizeof(report) && !memcmp(back, report, len),
			        "%s: report back", name);
		}
		CHECK(siesexit_mark(&m.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED) == 0, "%s: mark",
		        name);
	}
	CHECK(found == 2, "%s: %d unchecked", name, found);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, sizeof(report), buf, sizeof(buf), &b) == 0 &&
	                b.info == 1 && b.turnoff_seq == 3,
	        "%s: second start (info %d seq %u)", name, b.info, b.turnoff_seq);
	stock_ok(&m, "second start");
	pos = 0;
	siesexit_scan(&m.f, &s);
	CHECK(exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) == 1 && seq == 3 &&
	                got.type == 1,
	        "%s: only the new turn-off is unchecked", name);

	/* Crashes until only the exit record fits, then none: the reserve always stays. */
	int crashes = 0, exit_only = 0;
	for (;;) {
		int ret = exitlog_write_crash(&m.f, INFO, &e, report, sizeof(report), &out);
		stock_ok(&m, "filling");
		if (ret < 0)
			break;
		crashes++;
		exit_only += !out.report;
	}
	CHECK(exit_only >= 1 && out.err == SIESEXIT_ERR_NOSPC, "%s: %d crashes, %d exit records only",
	        name, crashes, exit_only);
	/* The start after: compaction leaves room for a whole crash again. */
	CHECK(exitlog_boot_open(&m.f, &s, &formatted) == 0, "%s: open 3", name);
	const uint16_t newest = s.seq;
	const uint16_t whole = (uint16_t)(newest - exit_only);
	for (pos = 0; exitlog_next_unchecked(&m.f, &s, &pos, &off, &seq, &got) > 0;)
		siesexit_mark(&m.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
	CHECK(exitlog_boot_finish(&m.f, &s, INFO, &off_rec, sizeof(report), buf, sizeof(buf), &b) == 0 &&
	                b.compacted == 1 && b.free >= exitlog_crash_space(sizeof(report)) + EXITLOG_RESERVE,
	        "%s: compacted %d, free %u", name, b.compacted, (unsigned)b.free);
	stock_ok(&m, "compacted");
	/* The newest crashes are still there though they were read, the last whole report too. */
	uint32_t at_seq[2];
	CHECK(exitlog_newest(&m.f, at_seq, 2) == 2 && siesexit_read_exit(&m.f, at_seq[1], &got, &seq) == 0 &&
	                seq == newest && got.type == 7,
	        "%s: the newest crash kept (seq %u of %u)", name, seq, newest);
	CHECK(siesexit_read_payload(&m.f, &s, EXITLOG_KIND, whole, back, sizeof(back), &len) == 0 &&
	                len == sizeof(report) && !memcmp(back, report, len),
	        "%s: the last whole report kept", name);

	/* A damaged region: the crash writes nothing, the next start formats it. */
	uint32_t at = layout == SIESEXIT_AHALF ? (s.end / 16) * 32 + s.end % 16 + 32 * 4 : s.end + 64;
	m.p[at] = 0;
	CHECK(exitlog_write_crash(&m.f, INFO, &e, report, sizeof(report), &out) ==
	                        SIESEXIT_ERR_CORRUPT &&
	                !strcmp(out.step, "damaged"),
	        "%s: damaged region refused", name);
	CHECK(exitlog_boot_open(&m.f, &s, &formatted) == 0 && formatted && s.records == 1,
	        "%s: damaged region formatted", name);
	stock_ok(&m, "formatted");
	free(m.p);
}

/* What Developer's Exit log shows: the newest records first, and one as text. */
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
	free(m.p);
}

int main(void) {
	viewer(SIESEXIT_AHALF);
	viewer(SIESEXIT_CONTIGUOUS);
	fault_kinds();
	cycle(SIESEXIT_AHALF, 0x40000);
	cycle(SIESEXIT_CONTIGUOUS, 0x20000);
	if (g_fail)
		return 1;
	printf("test_exitlog: ok\n");
	return 0;
}
