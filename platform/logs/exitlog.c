/* SPDX-License-Identifier: MIT */
/* FW89's EXIT log policy (platform/exitlog.h, doc/decisions.md D101). No allocation: the crash
 * path runs in a panic. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <hal/rtc.h>
#include <hal/sccu.h>
#include <platform/exitlog.h>
#include <platform/pmic.h>

/* The stock's turn-off texts by reason (doc/hw/exit-crashlog.md fact 7, pmic.md fact 6). */
static const char *const g_turnoff[] = {
        "Undefined",
        "No_Reason_Stored",
        "Undervoltage_VBATT",
        "Undervoltage_REG_3",
        "Undervoltage_REG_2a",
        "Undervoltage_REG_1",
        "Shutdown_By_Register",
        "WatchDog_min_Time",
        "WatchDog_max_Time",
        "Overvoltage_VBATT",
};

uint32_t exitlog_report_max(siesexit_flash *f) {
	uint32_t quarter = siesexit_capacity(f) / 4;

	return quarter < EXITLOG_REPORT ? quarter : EXITLOG_REPORT;
}

uint32_t exitlog_crash_space(uint32_t len) {
	return SIESEXIT_HEAD + SIESEXIT_INFO_MAX + SIESEXIT_HEAD + SIESEXIT_EXIT_LEN +
	       siesexit_payload_space(len);
}

#define NOTE_MAX 80u

/* What has to be free after a start, before its turn-off record: a crash with the longest report. */
static uint32_t crash_room(siesexit_flash *f) {
	return EXITLOG_RESERVE + SIESEXIT_HEAD + SIESEXIT_EXIT_LEN + exitlog_crash_space(exitlog_report_max(f)) +
	       siesexit_payload_space(NOTE_MAX);
}

const char *exitlog_turnoff_text(uint8_t reason) {
	return reason < sizeof(g_turnoff) / sizeof(g_turnoff[0]) ? g_turnoff[reason] : g_turnoff[0];
}

static void copy(char *dst, size_t size, const char *src) {
	size_t n = src ? strlen(src) : 0;

	if (n >= size)
		n = size - 1;
	memset(dst, 0, size);
	if (n)
		memcpy(dst, src, n);
}

void exitlog_turnoff(struct siesexit_exit *e, uint8_t reason, uint32_t time) {
	memset(e, 0, sizeof(*e));
	e->version = 4;
	e->type = SIESEXIT_TYPE_TURNOFF;
	e->code = reason;
	e->time = time;
	copy(e->text, sizeof(e->text), exitlog_turnoff_text(reason));
	copy(e->file, sizeof(e->file), "TurnOff!");
}

#define MARK_FIELD "FW89 mark "

void exitlog_turnoff_mark(struct siesexit_exit *e, uint32_t mark) {
	if (mark)
		snprintf((char *)e->context, sizeof(e->context), MARK_FIELD "%08lx", (unsigned long)mark);
}

/* The mark in a turn-off's record, 0 without one. */
static uint32_t turnoff_mark(const struct siesexit_exit *e) {
	char hex[9] = "";

	if (memcmp(e->context, MARK_FIELD, sizeof(MARK_FIELD) - 1))
		return 0;
	memcpy(hex, e->context + sizeof(MARK_FIELD) - 1, 8);
	return (uint32_t)strtoul(hex, NULL, 16);
}

bool exitlog_turnoff_fault(const struct siesexit_exit *e) {
	const uint32_t mark = turnoff_mark(e);

	switch (e->code) {
		case PMIC_TURNOFF_UNDERVOLTAGE_REG3:
		case PMIC_TURNOFF_UNDERVOLTAGE_REG2A:
		case PMIC_TURNOFF_UNDERVOLTAGE_REG1:
		case PMIC_TURNOFF_WATCHDOG_MIN:
		case PMIC_TURNOFF_WATCHDOG_MAX:
		case PMIC_TURNOFF_OVERVOLTAGE_VBATT:
			return true;
		case PMIC_TURNOFF_NO_REASON:
		case PMIC_TURNOFF_UNDERVOLTAGE_VBATT:
			return false;
		default:
			return mark >> 24 == HAL_RTC_MARK_ID && (mark >> 21 & 7u) != HAL_RTC_MARK_OFF;
	}
}

const char *exitlog_mark_text(uint32_t mark, char *buf, size_t size) {
	static const char *const steps[] = {
	        [HAL_SCCU_STEP_ASLEEP] = "it did not wake, or the CPU stopped on the bus",
	        [HAL_SCCU_STEP_SDRAM_IN] = "the SDRAM did not go to sleep",
	        [HAL_SCCU_STEP_GSM_STOP] = "the GSM timer did not stop",
	        [HAL_SCCU_STEP_CPU_CLOCK] = "the oscillator did not come back",
	        [HAL_SCCU_STEP_PLL_LOCK] = "the PLL did not lock",
	        [HAL_SCCU_STEP_GSM_EARLY] = "woken early, the GSM timer did not come back",
	        [HAL_SCCU_STEP_CPU_ABANDONED] = "given up, the oscillator did not come back",
	        [HAL_SCCU_STEP_SDRAM_OUT] = "the SDRAM did not wake",
	        [HAL_SCCU_STEP_GSM_ABANDONED] = "given up, the GSM timer did not come back",
	};
	const unsigned step = mark >> HAL_RTC_MARK_STEP_SHIFT & 0xFu, frames = mark >> 8 & 0x1FFu;
	const unsigned number = mark & 0xFFu;

	buf[0] = 0;
	if (mark >> 24 != HAL_RTC_MARK_ID)
		return buf;
	switch ((enum hal_rtc_mark)(mark >> 21 & 7u)) {
		case HAL_RTC_MARK_OFF:
			snprintf(buf, size, "switching off as asked");
			break;
		case HAL_RTC_MARK_AWAKE:
			snprintf(buf, size, "awake, no deep sleep yet");
			break;
		case HAL_RTC_MARK_WOKEN:
			snprintf(buf, size, "awake after deep sleep %u", number);
			break;
		case HAL_RTC_MARK_ASLEEP:
		case HAL_RTC_MARK_ASLEEP_OFF:
			snprintf(buf, size, "in deep sleep %u of %u frames, GSM %s: %s", number, frames,
			        (mark >> 21 & 7u) == HAL_RTC_MARK_ASLEEP ? "on" : "off",
			        step < sizeof(steps) / sizeof(steps[0]) ? steps[step] : "?");
			break;
		case HAL_RTC_MARK_REPORT:
			snprintf(buf, size, "writing a crash report");
			break;
	}
	return buf;
}

/* The last place in log where text starts, or NULL. */
static const uint8_t *find_last(const uint8_t *log, size_t len, const char *text) {
	size_t n = strlen(text);

	for (size_t i = len >= n ? len - n + 1 : 0; i-- > 0;)
		if (memcmp(log + i, text, n) == 0)
			return log + i;
	return NULL;
}

void exitlog_fault(struct siesexit_exit *e, const struct exitlog_fault *in) {
	static const struct {
		const char *message; /* NuttX's arch/arm/src/arm handlers */
		uint16_t code;
		const char *file;
	} faults[] = {
	        {"Data abort.", SIESEXIT_CODE_DABORT, "Data_Abort!"},
	        {"Prefetch abort.", SIESEXIT_CODE_PABORT, "Prefetch_Abort!"},
	        {"Undefined instruction", SIESEXIT_CODE_UNDEF, "Undefined_Instruction!"},
	};
	const uint8_t *best = NULL;
	int kind = -1;

	memset(e, 0, sizeof(*e));
	for (int i = 0; i < 3 && in->log; i++) {
		const uint8_t *at = find_last(in->log, in->log_len, faults[i].message);
		if (at && at > best) {
			best = at;
			kind = i;
		}
	}
	e->version = 4;
	e->time = in->time;
	e->counter = in->counter;
	e->cep_id = in->pid;
	if (in->regs)
		for (int i = 0; i < 16; i++)
			e->regs[i] = in->regs[i];
	e->cpsr = in->cpsr;
	for (uint32_t i = 0; i < 16 && i < in->stack_words && in->stack; i++)
		for (int b = 0; b < 4; b++)
			e->context[4 * i + (uint32_t)b] = (uint8_t)(in->stack[i] >> (8 * b));
	if (kind >= 0) {
		e->type = SIESEXIT_TYPE_CPU;
		e->code = faults[kind].code;
		e->address = e->regs[15];
		snprintf(e->text, sizeof(e->text), "Address: 0x%08lX", (unsigned long)e->address);
		copy(e->file, sizeof(e->file), faults[kind].file);
	} else {
		e->type = SIESEXIT_TYPE_EXIT;
		copy(e->text, sizeof(e->text), in->where);
		copy(e->file, sizeof(e->file), in->task && in->task[0] ? in->task : "FW89");
	}
}

static bool cpu_fault(const struct siesexit_exit *e) {
	return e->type == SIESEXIT_TYPE_CPU ||
	       (e->type == SIESEXIT_TYPE_EXIT && e->version == EXITLOG_VERSION_SGOLD &&
	               (e->code == SIESEXIT_CODE_UNDEF || e->code == SIESEXIT_CODE_DABORT ||
	                       e->code == SIESEXIT_CODE_PABORT));
}

void exitlog_as_stock(struct siesexit_exit *e, uint8_t version) {
	e->version = version;
	if (version != EXITLOG_VERSION_SGOLD)
		return;
	if (e->type == SIESEXIT_TYPE_CPU)
		e->type = SIESEXIT_TYPE_EXIT;
	else if (e->type == SIESEXIT_TYPE_TURNOFF)
		e->field_0e = 1;
}

int exitlog_crash_begin(struct exitlog_crash *c, siesexit_flash *f,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *e) {
	int ret;

	memset(c, 0, sizeof(*c));
	c->f = f;
	c->max = exitlog_report_max(f);
	c->step = "scan";
	if ((ret = siesexit_scan(f, &c->s)) < 0)
		return c->err = ret;
	c->step = "damaged";
	if (c->s.flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW)
		return c->err = SIESEXIT_ERR_CORRUPT;
	c->step = "header";
	if ((ret = siesexit_prepare(f, &c->s)) < 0)
		return c->err = ret;
	/* The info only with room for the exit record after it: the exit record matters more. */
	c->step = "info";
	if (c->s.free >= exitlog_crash_space(0) + EXITLOG_RESERVE &&
	        (ret = siesexit_write_info(f, &c->s, info, EXITLOG_RESERVE)) < 0)
		return c->err = ret;
	c->step = "exit";
	if ((ret = siesexit_write_exit(f, &c->s, e, EXITLOG_RESERVE, &c->seq)) < 0)
		return c->err = ret;
	c->step = "report";
	return 0;
}

/* The longest payload, len at most, that leaves the reserve and the note's place. */
static uint32_t fitting(const struct exitlog_crash *c, uint32_t len) {
	const uint32_t kept = EXITLOG_RESERVE + siesexit_payload_space(NOTE_MAX);
	const uint32_t left = c->s.free > kept ? c->s.free - kept : 0;

	while (len && siesexit_payload_space(len) > left)
		len -= len % SIESEXIT_PART_DATA ? len % SIESEXIT_PART_DATA : SIESEXIT_PART_DATA;
	return len;
}

static int part_write(struct exitlog_crash *c) {
	uint32_t n = fitting(c, c->n);

	if (n) {
		int ret = siesexit_write_payload_no(c->f, &c->s, EXITLOG_KIND, c->seq, c->no, c->part, n,
		        EXITLOG_RESERVE);
		if (ret < 0)
			return c->err = ret;
		c->no++;
		c->written += n;
	}
	c->cut += c->n - n;
	c->n = 0;
	return 0;
}

int exitlog_crash_put(struct exitlog_crash *c, const void *data, uint32_t len) {
	const uint8_t *p = data;

	while (len && c->seq && !c->err) {
		uint32_t left = c->max - c->written - c->n, n = EXITLOG_PART - c->n;
		if (n > len)
			n = len;
		if (n > left)
			n = left;
		if (!n || c->cut) {
			c->cut += len;
			return 0;
		}
		memcpy(c->part + c->n, p, n);
		c->n += n;
		p += n;
		len -= n;
		if (c->n == EXITLOG_PART)
			part_write(c);
	}
	return c->err;
}

uint32_t exitlog_crash_room(const struct exitlog_crash *c) {
	if (!c->seq || c->err || c->cut)
		return 0;
	uint32_t room = fitting(c, c->max - c->written);
	return room > c->n ? room - c->n : 0;
}

int exitlog_crash_end(struct exitlog_crash *c) {
	char note[NOTE_MAX];

	if (!c->seq || c->err)
		return c->err;
	if (part_write(c) < 0 || !c->cut)
		return c->err;
	int n = snprintf(note, sizeof(note), "[the report was cut: no room in EXIT for its last %lu bytes]\n",
	        (unsigned long)c->cut);
	int ret = siesexit_write_payload_no(c->f, &c->s, EXITLOG_KIND, c->seq, EXITLOG_NOTE, note,
	        (uint32_t)n, EXITLOG_RESERVE);
	return ret < 0 ? c->err = ret : 0;
}

int exitlog_crash_resume(struct exitlog_crash *c) {
	if (!c->seq)
		return c->err ? c->err : (c->err = SIESEXIT_ERR_IO);
	int ret = siesexit_scan(c->f, &c->s);
	c->err = ret < 0 ? ret : 0;
	c->no++;
	return c->err;
}

int exitlog_read_report(siesexit_flash *f, const struct siesexit_scan *s, uint16_t seq, uint8_t *buf,
        int (*emit)(const char *text, uint32_t n, bool note, void *ctx), void *ctx) {
	static const char damaged[] = "\n[a part of the report is damaged]\n";
	uint32_t len;
	bool found = false;
	int ret;

	/* One number may be missing where a fault stopped the writer. */
	for (uint16_t no = 0, missing = 0; missing < 2 && no < EXITLOG_NOTE; no++) {
		ret = siesexit_read_payload_no(f, s, EXITLOG_KIND, seq, no, buf, EXITLOG_PART, &len);
		if (ret == SIESEXIT_ERR_NOTFOUND) {
			missing++;
			continue;
		}
		missing = 0;
		found = true;
		ret = ret < 0 ? emit(damaged, sizeof(damaged) - 1, true, ctx)
		              : emit((const char *)buf, len, false, ctx);
		if (ret < 0)
			return ret;
	}
	if (!found)
		return SIESEXIT_ERR_NOTFOUND;
	ret = siesexit_read_payload_no(f, s, EXITLOG_KIND, seq, EXITLOG_NOTE, buf, EXITLOG_PART, &len);
	return ret < 0 ? 0 : emit((const char *)buf, len, true, ctx);
}

/* Whether a record's body was written whole. */
static bool whole(const struct siesexit_rec *r) {
	return r->status != SIESEXIT_ST_START && r->status != SIESEXIT_ST_BODY;
}

/* In front of the records in the store: magic, struct siesexit_kept, the CRC-32 of all that and them. */
#define SAVED_HEAD  16u
#define SAVED_MAGIC 0x31585346u

static uint32_t saved_crc(const uint8_t *buf, uint32_t len) {
	return siesexit_crc32(siesexit_crc32(0, buf, SAVED_HEAD - 4), buf + SAVED_HEAD, len - SAVED_HEAD);
}

/* The records and blobs that siesexit_collect() left at the two ends of buf + SAVED_HEAD, packed for
 * the store: its length. */
static uint32_t saved_pack(uint8_t *buf, uint32_t buf_size, const struct siesexit_kept *k) {
	const uint32_t len = SAVED_HEAD + k->recs + k->blobs;
	uint32_t head[3] = {SAVED_MAGIC, k->recs, k->blobs};

	memmove(buf + SAVED_HEAD + k->recs, buf + buf_size - k->blobs, k->blobs);
	memcpy(buf, head, sizeof(head));
	head[0] = saved_crc(buf, len);
	memcpy(buf + sizeof(head), head, 4);
	return len;
}

static bool saved_unpack(const uint8_t *buf, uint32_t len, struct siesexit_kept *k) {
	uint32_t head[4];

	if (len <= SAVED_HEAD)
		return false;
	memcpy(head, buf, sizeof(head));
	*k = (struct siesexit_kept){head[1], head[2]};
	return head[0] == SAVED_MAGIC && k->recs <= len && k->blobs <= len &&
	       SAVED_HEAD + k->recs + k->blobs == len && head[3] == saved_crc(buf, len);
}

/* Erases the region and writes what saved_pack() made. */
static int rewrite(siesexit_flash *f, struct siesexit_scan *s, const uint8_t *buf,
        const struct siesexit_kept *k) {
	const uint32_t size = k->recs + k->blobs;
	int ret = siesexit_rewrite(f, s, buf + SAVED_HEAD, size, k);

	if (ret < 0)
		return ret;
	return siesexit_rewritten(f, buf + SAVED_HEAD, size, k) == 1 ? 0 : SIESEXIT_ERR_IO;
}

static bool damaged(const struct siesexit_scan *s) {
	return s->flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW;
}

/* What a cut left of the region, next to the saved records. */
enum left {
	LEFT_PART,  /* a cut erase, or a part of the write-back: nothing that isn't saved */
	LEFT_ALL,   /* the erase never began */
	LEFT_NEWER, /* something was written after the cut, such as a crash before this start got here */
};

/* That, or SIESEXIT_ERR_IO. Until a start has been here what was written since is unchecked, and the
 * erase comes only when nothing is. */
static int what_is_left(siesexit_flash *f, const struct siesexit_scan *s, const uint8_t *recs,
        const struct siesexit_kept *k) {
	struct siesexit_walk w;
	struct siesexit_rec r;
	uint8_t body[SIESEXIT_INFO_MAX];
	uint16_t newest = 0;
	int ret;

	for (uint32_t o = 0; o < k->recs; o += SIESEXIT_HEAD + recs[o + 1])
		if (recs[o + 2] == SIESEXIT_KIND_EXIT && recs[o + 1] == SIESEXIT_EXIT_LEN)
			newest = (uint16_t)(recs[o + SIESEXIT_HEAD] | recs[o + SIESEXIT_HEAD + 1] << 8);
	if (damaged(s))
		return !s->unchecked && s->seq <= newest ? LEFT_PART : LEFT_NEWER;
	const enum left other = !s->unchecked && s->seq == newest ? LEFT_ALL : LEFT_NEWER;
	siesexit_walk_init(&w, s->limit);
	while ((ret = siesexit_walk_next(f, &w, &r)) > 0) {
		const uint8_t *h = recs + r.off;
		if (!whole(&r))
			continue;
		if (r.off >= k->recs || r.len != h[1] || r.kind != h[2])
			return other;
		if (siesexit_read(f, r.off + SIESEXIT_HEAD, body, r.len) < 0)
			return SIESEXIT_ERR_IO;
		if (memcmp(body, h + SIESEXIT_HEAD, r.len))
			return other;
	}
	return ret == SIESEXIT_ERR_IO ? ret : LEFT_PART;
}

/* A rewrite that didn't get to its end: out->saved. 0, or an error of the flash. */
static int finish_rewrite(siesexit_flash *f, struct siesexit_scan *s, const struct exitlog_store *store,
        uint8_t *buf, uint32_t buf_size, struct exitlog_open *out) {
	struct siesexit_kept k;
	int len = store->load(store->ctx, buf, buf_size);

	if (len <= 0) {
		out->saved = len;
		return 0;
	}
	/* One that wasn't written whole: the erase came after it. */
	if (!saved_unpack(buf, (uint32_t)len, &k)) {
		store->done(store->ctx, false);
		return 0;
	}
	int ret = siesexit_rewritten(f, buf + SAVED_HEAD, k.recs + k.blobs, &k);
	if (ret == 0) {
		ret = what_is_left(f, s, buf + SAVED_HEAD, &k);
		if (ret == LEFT_NEWER) {
			ret = store->done(store->ctx, true);
			out->saved = ret < 0 ? ret : 2;
			return 0;
		}
		if (ret == LEFT_PART) {
			ret = rewrite(f, s, buf, &k);
			out->saved = 1;
		}
	}
	if (ret < 0)
		return ret;
	store->done(store->ctx, false);
	return 0;
}

int exitlog_boot_open(siesexit_flash *f, struct siesexit_scan *s, const struct exitlog_store *store,
        uint8_t *buf, uint32_t buf_size, struct exitlog_open *out) {
	int ret = siesexit_scan(f, s);

	memset(out, 0, sizeof(*out));
	if (ret == 0 && store && buf_size >= EXITLOG_BUF_FILE)
		ret = finish_rewrite(f, s, store, buf, buf_size, out);
	if (ret < 0)
		return ret;
	if (damaged(s)) {
		out->damaged = s->flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW;
		return 0;
	}
	return siesexit_prepare(f, s);
}

int exitlog_next_unchecked(siesexit_flash *f, const struct siesexit_scan *s, uint32_t *pos,
        uint32_t *off, uint16_t *seq, struct siesexit_exit *e) {
	struct siesexit_walk w;
	struct siesexit_rec r;
	int ret;

	siesexit_walk_init(&w, s->limit);
	while ((ret = siesexit_walk_next(f, &w, &r)) > 0) {
		if (r.off < *pos || r.kind != SIESEXIT_KIND_EXIT || r.status != SIESEXIT_ST_DONE)
			continue;
		*pos = r.off + 1;
		*off = r.off;
		ret = siesexit_read_exit(f, r.off, e, seq);
		if (ret == SIESEXIT_ERR_IO)
			return ret;
		if (ret == 0)
			return 1;
	}
	return ret == SIESEXIT_ERR_IO ? ret : 0;
}

/* enum exitlog_rewrite, or the error; *erased: the region isn't what it was. */
static int compact(siesexit_flash *f, struct siesexit_scan *s, const struct exitlog_store *store,
        uint8_t *buf, uint32_t buf_size, bool *erased) {
	const uint32_t third = s->capacity / 3, keep = third < EXITLOG_KEEP ? third : EXITLOG_KEEP;
	const uint32_t room = s->capacity - crash_room(f);
	const bool must = damaged(s) || s->free < crash_room(f);
	/* An unread crash in the file would look like one from after the cut. */
	const bool file = store && !s->unchecked && buf_size >= EXITLOG_BUF_FILE;
	struct siesexit_kept k;

	if (!file && !must)
		return EXITLOG_PUT_OFF;
	int ret = siesexit_collect(f, s, EXITLOG_KIND, keep, file ? keep : room < EXITLOG_UNREAD ? room : EXITLOG_UNREAD,
	        buf + SAVED_HEAD, buf_size - SAVED_HEAD, &k);
	if (ret < 0)
		return ret == SIESEXIT_ERR_NOTNEEDED ? EXITLOG_NOT_NEEDED : ret;
	const uint32_t len = saved_pack(buf, buf_size, &k);
	const bool saved = file && store->save(store->ctx, buf, len) == 0;
	if (!saved && !must)
		return EXITLOG_PUT_OFF;
	*erased = true;
	ret = rewrite(f, s, buf, &k);
	if (ret < 0)
		return ret;
	if (saved)
		store->done(store->ctx, false);
	return saved ? EXITLOG_WITH_FILE : EXITLOG_FROM_RAM;
}

int exitlog_boot_finish(siesexit_flash *f, struct siesexit_scan *s,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *turnoff,
        const struct exitlog_store *store, uint8_t *buf, uint32_t buf_size, struct exitlog_boot *out) {
	const uint32_t want = EXITLOG_RESERVE + exitlog_crash_space(exitlog_report_max(f)) * 3 / 2;
	bool erased = false;
	int ret = siesexit_scan(f, s); /* the crashes marked since */

	memset(out, 0, sizeof(*out));
	out->unread = s->unchecked;
	if (ret == 0 && (damaged(s) || s->free < want))
		ret = compact(f, s, store, buf, buf_size, &erased);
	out->rewrite = ret;
	/* Nothing is written behind a half write-back: the next start does it again. */
	if (ret < 0 && (erased || damaged(s))) {
		out->free = s->free;
		return out->info = out->turnoff = ret;
	}
	out->dropped = erased ? (uint16_t)(out->unread - s->unchecked) : 0;
	out->info = siesexit_write_info(f, s, info, EXITLOG_RESERVE);
	out->turnoff = 1;
	if (turnoff)
		out->turnoff = siesexit_write_exit(f, s, turnoff, EXITLOG_RESERVE, &out->turnoff_seq);
	out->free = s->free;
	return out->info < 0 ? out->info : out->turnoff < 0 ? out->turnoff : 0;
}

int exitlog_newest(siesexit_flash *f, uint32_t *offs, unsigned max) {
	struct siesexit_walk w;
	struct siesexit_rec r;
	struct siesexit_exit e;
	uint16_t seq;
	unsigned n = 0;
	int ret;

	siesexit_walk_init(&w, siesexit_capacity(f));
	while ((ret = siesexit_walk_next(f, &w, &r)) > 0) {
		if (r.kind != SIESEXIT_KIND_EXIT || r.len != SIESEXIT_EXIT_LEN || !whole(&r) || !max)
			continue;
		ret = siesexit_read_exit(f, r.off, &e, &seq);
		if (ret == SIESEXIT_ERR_IO)
			return ret;
		if (ret == 0 && e.type == SIESEXIT_TYPE_TURNOFF && !exitlog_turnoff_fault(&e))
			continue;
		if (n < max)
			n++;
		memmove(offs + 1, offs, (n - 1) * sizeof(*offs));
		offs[0] = r.off;
	}
	return ret == SIESEXIT_ERR_IO ? ret : (int)n;
}

/* A record's text field, which may lack its NUL and, in the stock's, hold anything. */
static const char *field(const char *text, size_t size, char out[33]) {
	size_t n = 0;

	for (; n < size && n < 32 && text[n]; n++)
		out[n] = text[n] >= ' ' && text[n] <= '~' ? text[n] : '?';
	out[n] = 0;
	return out;
}

/* g_turnoff[] for a line of 20 characters. */
static const char *const g_turnoff_short[] = {
        "Undefined",
        "No reason",
        "VBATT low",
        "REG 3 low",
        "REG 2a low",
        "REG 1 low",
        "Switch-off",
        "Watchdog min",
        "Watchdog max",
        "VBATT high",
};

static_assert(sizeof(g_turnoff_short) == sizeof(g_turnoff), "a short name for each reason");

void exitlog_name(const struct siesexit_exit *e, char *buf, size_t size) {
	static const char address[] = "Address: 0x";
	char text[33], file[33];

	field(e->text, sizeof(e->text), text);
	field(e->file, sizeof(e->file), file);
	if (e->type == SIESEXIT_TYPE_TURNOFF) {
		const unsigned n = e->code & 0xFFu;
		const bool ours = n < sizeof(g_turnoff) / sizeof(g_turnoff[0]) &&
		                  (!text[0] || !strcmp(text, g_turnoff[n]));
		snprintf(buf, size, "%s", ours ? g_turnoff_short[n] : text[0] ? text : g_turnoff_short[0]);
		return;
	}
	if (cpu_fault(e) && file[0]) {
		for (char *p = file; *p; p++)
			*p = *p == '_' ? ' ' : *p == '!' && !p[1] ? 0 : *p;
		const bool at = !strncmp(text, address, sizeof(address) - 1);
		snprintf(buf, size, "%s%s%s", file, text[0] ? " " : "",
		        at ? text + sizeof(address) - 1 : text);
		return;
	}
	snprintf(buf, size, "%s%s%s", file, file[0] && text[0] ? ": " : "", text);
}

struct text {
	char *buf;
	size_t size, len;
};

__attribute__((format(printf, 2, 3))) static void add(struct text *t, const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(t->buf + t->len, t->size - t->len, fmt, ap);
	va_end(ap);
	if (n > 0)
		t->len += (size_t)n < t->size - t->len ? (size_t)n : t->size - t->len - 1;
}

/* The firmware info in force at off: the last one before it. */
static void add_firmware(siesexit_flash *f, uint32_t off, struct text *t) {
	struct siesexit_walk w;
	struct siesexit_rec r;
	uint32_t at = 0;
	uint8_t len = 0, body[SIESEXIT_INFO_MAX];
	const char *str[SIESEXIT_INFO_STRINGS];

	siesexit_walk_init(&w, siesexit_capacity(f));
	while (siesexit_walk_next(f, &w, &r) > 0 && r.off < off)
		if (r.kind == SIESEXIT_KIND_INFO && whole(&r)) {
			at = r.off;
			len = r.len;
		}
	if (!len || siesexit_read(f, at + SIESEXIT_HEAD, body, len) < 0)
		return;
	siesexit_info_decode(body, len, str);
	bool any = false;
	for (int i = 0; i < SIESEXIT_INFO_STRINGS; i++) {
		char out[33];
		if (field(str[i], strlen(str[i]), out)[0]) {
			add(t, "%s%s", any ? " " : "", out);
			any = true;
		}
	}
	if (any)
		add(t, "\n");
}

int exitlog_text(siesexit_flash *f, uint32_t off, char *buf, size_t size) {
	struct text t = {buf, size, 0};
	struct siesexit_exit e;
	char text[33], file[33];
	uint16_t seq;

	if (!size)
		return SIESEXIT_ERR_PARAM;
	int ret = siesexit_read_exit(f, off, &e, &seq);
	if (ret < 0)
		return ret;
	const bool turnoff = e.type == SIESEXIT_TYPE_TURNOFF;
	const time_t when = (time_t)e.time;
	struct tm tm;
	buf[0] = 0;
	field(e.text, sizeof(e.text), text);
	field(e.file, sizeof(e.file), file);
	add(&t, "%s%s%s\n", file, file[0] && text[0] ? " " : "", text);
	add(&t, "#%u %s", seq,
	        turnoff                           ? "turn-off"
	        : cpu_fault(&e)                   ? "CPU fault"
	        : e.type == SIESEXIT_TYPE_EXIT    ? "exit"
	        : e.type == SIESEXIT_TYPE_SEXIT   ? "exit within an exit"
	        : e.type == SIESEXIT_TYPE_RESTART ? "restart"
	                                          : "unknown");
	add(&t, " 0x%04x counter %lu\n", e.code, (unsigned long)e.counter);
	if (e.time && gmtime_r(&when, &tm))
		add(&t, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		        tm.tm_hour, tm.tm_min, tm.tm_sec);
	else
		add(&t, "no time");
	/* A turn-off is recorded once the phone is on again. */
	add(&t, "%s\n", turnoff ? " (next start)" : "");
	add_firmware(f, off, &t);
	if (turnoff && turnoff_mark(&e)) {
		char words[EXITLOG_MARK_TEXT];
		add(&t, "before it: %s\n", exitlog_mark_text(turnoff_mark(&e), words, sizeof(words)));
	}
	if (!turnoff) {
		add(&t, "addr=%08lx id=%u cpsr=%08lx\n", (unsigned long)e.address, e.cep_id,
		        (unsigned long)e.cpsr);
		for (int i = 0; i < 16; i += 2)
			add(&t, "r%-2d %08lx %08lx\n", i, (unsigned long)e.regs[i],
			        (unsigned long)e.regs[i + 1]);
	}
	return (int)t.len;
}
