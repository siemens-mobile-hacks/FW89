/* SPDX-License-Identifier: MIT */
/* FW89's EXIT log policy (platform/exitlog.h, doc/decisions.md D101). No allocation: the crash
 * path runs in a panic. */
#include <stdio.h>
#include <string.h>

#include <platform/exitlog.h>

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

uint32_t exitlog_crash_space(uint32_t len) {
	return SIESEXIT_HEAD + SIESEXIT_INFO_MAX + SIESEXIT_HEAD + SIESEXIT_EXIT_LEN +
	       siesexit_payload_space(len);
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

int exitlog_write_crash(siesexit_flash *f, const char *const info[SIESEXIT_INFO_STRINGS],
        const struct siesexit_exit *e, const void *report, uint32_t len, struct exitlog_crash *out) {
	struct siesexit_scan s;
	int ret;

	memset(out, 0, sizeof(*out));
	out->step = "scan";
	if ((ret = siesexit_scan(f, &s)) < 0)
		return out->err = ret;
	out->step = "damaged";
	if (s.flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW)
		return out->err = SIESEXIT_ERR_CORRUPT;
	out->step = "header";
	if ((ret = siesexit_prepare(f, &s)) < 0)
		return out->err = ret;
	/* The info only with room for the exit record after it: the exit record matters more. */
	out->step = "info";
	if (s.free >= exitlog_crash_space(0) + EXITLOG_RESERVE &&
	        (ret = siesexit_write_info(f, &s, info, EXITLOG_RESERVE)) < 0)
		return out->err = ret;
	out->step = "exit";
	if ((ret = siesexit_write_exit(f, &s, e, EXITLOG_RESERVE, &out->seq)) < 0)
		return out->err = ret;
	out->free = s.free;
	out->step = "report";
	if (s.free < siesexit_payload_space(len) + EXITLOG_RESERVE)
		return 0;
	ret = siesexit_write_payload(f, &s, EXITLOG_KIND, out->seq, report, len, EXITLOG_RESERVE);
	out->free = s.free;
	if (ret < 0)
		return out->err = ret;
	out->report = true;
	out->step = "";
	return 0;
}

int exitlog_boot_open(siesexit_flash *f, struct siesexit_scan *s, bool *formatted) {
	int ret = siesexit_scan(f, s);

	*formatted = false;
	if (ret < 0)
		return ret;
	if (s->flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW) {
		*formatted = true;
		return siesexit_format(f, s);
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
		return siesexit_read_exit(f, r.off, e, seq) < 0 ? SIESEXIT_ERR_IO : 1;
	}
	return ret == SIESEXIT_ERR_IO ? ret : 0;
}

int exitlog_boot_finish(siesexit_flash *f, struct siesexit_scan *s,
        const char *const info[SIESEXIT_INFO_STRINGS], const struct siesexit_exit *turnoff,
        uint32_t report_len, uint8_t *buf, uint32_t buf_size, struct exitlog_boot *out) {
	memset(out, 0, sizeof(*out));
	if (s->free < EXITLOG_RESERVE + exitlog_crash_space(report_len) + SIESEXIT_HEAD +
	                      SIESEXIT_EXIT_LEN) {
		int ret = siesexit_compact(f, s, buf, buf_size);
		out->compacted = ret == 0 ? 1 : ret == SIESEXIT_ERR_NOTNEEDED ? 0 : ret;
		if (ret < 0 && ret != SIESEXIT_ERR_NOTNEEDED) {
			/* Whatever is left: a failed write-back leaves only interrupted records. */
			if (siesexit_scan(f, s) < 0 || (s->flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW))
				return ret;
		}
	}
	out->info = siesexit_write_info(f, s, info, EXITLOG_RESERVE);
	out->turnoff = 1;
	if (turnoff)
		out->turnoff = siesexit_write_exit(f, s, turnoff, EXITLOG_RESERVE, &out->turnoff_seq);
	out->free = s->free;
	return out->info < 0 ? out->info : out->turnoff < 0 ? out->turnoff : 0;
}
