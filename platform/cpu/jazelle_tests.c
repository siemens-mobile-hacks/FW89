/* SPDX-License-Identifier: MIT */
/*
 * The Jazelle probe's experiments (platform/jazelle.h, doc/java.md "Jazelle"): what the back
 * end needs settled on the phone. Each prints what it found next to the answer the back end
 * assumes, so a log answers the questions without the code.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <hal/jazelle.h>
#include <hal/jazelle_vm.h>
#include <hal/os.h>
#include <platform/jazelle.h>

/* The stock's JMCR (doc/hw/stock-java.md): JE, elements inline, bits 27-28. */
#define STOCK_JMCR 0x38000001u
#define ARR HAL_JAZELLE_ARRAY_REF

/* Elements chosen so that each load width and sign shows: bytes 01 7f ff 80, 01 80 00 00. */
static const int32_t test_array[4] = {(int32_t)0x80FF7F01, 0x00008001, 0x33, 0x44};

static void setup_init(struct hal_jazelle_setup *su, const uint8_t *code, size_t len) {
	memset(su, 0, sizeof(*su));
	su->code = code;
	su->len = len;
	su->jmcr = STOCK_JMCR;
	static const int32_t locals[4] = {0x10, 0x20, 0x30, 0x40};
	memcpy(su->locals, locals, sizeof(locals));
	memcpy(su->array, test_array, sizeof(test_array));
	su->array_len = 4;
}

static char exit_letter(const struct hal_jazelle_result *r) {
	long off = (long)r->lr - (long)r->code;
	switch (r->exit) {
	case HAL_JAZELLE_FALLBACK: return 'F';
	case HAL_JAZELLE_HANDLER: return off == 0 ? 'S' : 'H';
	case HAL_JAZELLE_SPECIAL + 0: return 'N';
	case HAL_JAZELLE_SPECIAL + 1: return 'B';
	case HAL_JAZELLE_SPECIAL + 3: return 'J';
	case HAL_JAZELLE_SPECIAL + 4: return 'C';
	case HAL_JAZELLE_SPECIAL + 5: return 'P';
	default: return '?';
	}
}

static uint32_t top(const struct hal_jazelle_result *r, unsigned from_top) {
	if (r->stack_words <= from_top || r->stack_words - 1 - from_top >= HAL_JAZELLE_STACK_SHOWN)
		return 0xBAD0BAD0u;
	return r->stack_top[r->stack_words - 1 - from_top];
}

/* One line: the exit, where, the cache state in r5, r4, the stack's top words. */
static void report(const char *name, const struct hal_jazelle_result *r,
        void (*print)(const char *)) {
	char line[200];
	long off = (long)r->lr - (long)r->code;
	unsigned op = off >= 0 && off < HAL_JAZELLE_CODE_MAX ? *(const uint8_t *)(uintptr_t)r->lr
	                                                     : 0x100;
	int n = snprintf(line, sizeof(line),
	        "jazelle: %-10s exit %c op %02x off %ld r5.low %03lx r4 %08lx stack %u:", name,
	        exit_letter(r), op, off, (unsigned long)(r->regs[5] & 0x3ff),
	        (unsigned long)r->regs[4], r->stack_words);
	for (unsigned i = 0; i < 4 && i < r->stack_words && n < (int)sizeof(line) - 10; i++)
		n += snprintf(line + n, sizeof(line) - n, " %08lx", (unsigned long)top(r, i));
	print(line);
}

struct test {
	const char *name;
	uint8_t code[24];
	uint8_t len;
	uint8_t stack_words;
	uint32_t stack[4];
	bool r4_junk;     /* r4 is not local 0 */
	bool local0_arr;  /* local 0 is the test array */
	bool invalidate;  /* JOSCR = 0 first */
	const char *what; /* what to look at, and the back end's assumption */
};

static const struct test tests[] = {
        {"config", {0x1a, 0x06, 0x60, 0xfe}, 4, 0, {0}, false, false, true,
         "config calls 1 after CV cleared, result 13: the back end's +0x410 answer"},
        {"r4-load", {0x1a, 0xfe}, 2, 0, {0}, true, false, false,
         "iload_0 with r4 junk: top 00000010 = memory (assumed); deadbeef = r4 trusted"},
        {"r4-store", {0x10, 0x05, 0x3b, 0xfe}, 4, 0, {0}, false, false, false,
         "istore_0: local0 in memory must be 00000005 (assumed)"},
        {"r4-trip", {0x10, 0x05, 0x3b, 0x1a, 0xfe}, 5, 0, {0}, true, false, false,
         "istore_0, iload_0 with r4 junk: top 00000005"},
        {"lconst", {0x0a, 0xfe}, 2, 0, {0}, false, false, false,
         "lconst_1: phoneME's order is low word first: stack 00000000 00000001 (top first)"},
        {"lload", {0x1e, 0xfe}, 2, 0, {0}, false, false, false,
         "lload_0 of locals 10,20: phoneME's order: top 00000020 00000010"},
        {"lstore", {0x0a, 0x3f, 0xfe}, 3, 0, {0}, false, false, false,
         "lconst_1, lstore_0: phoneME's locals: local0 1, local1 0"},
        {"ladd", {0x0a, 0x0a, 0x61, 0xfe}, 4, 0, {0}, false, false, false,
         "lconst_1 x2, ladd: top 00000000 00000002 if run in hardware"},
        {"iaload", {0x2a, 0x04, 0x2e, 0xfe}, 4, 0, {0}, false, true, false,
         "a[1]: top 00008001 (c3 0x1200: length at +4, elements at +8)"},
        {"baload", {0x2a, 0x06, 0x33, 0xfe}, 4, 0, {0}, false, true, false,
         "byte 3: top ffffff80 (signed)"},
        {"caload", {0x2a, 0x04, 0x34, 0xfe}, 4, 0, {0}, false, true, false,
         "char 1: top 000080ff (unsigned)"},
        {"saload", {0x2a, 0x04, 0x35, 0xfe}, 4, 0, {0}, false, true, false,
         "short 1: top ffff80ff (signed)"},
        {"laload", {0x2a, 0x03, 0x2f, 0xfe}, 4, 0, {0}, false, true, false,
         "long 0: top 00008001 80ff7f01 (low word first)"},
        {"length", {0x2a, 0xbe, 0xfe}, 3, 0, {0}, false, true, false, "arraylength: top 00000004"},
        {"iastore", {0x2a, 0x05, 0x10, 0x63, 0x4f, 0xfe}, 6, 0, {0}, false, true, false,
         "a[2] = 99: array[2] 00000063"},
        {"aastore", {0x2a, 0x04, 0x2a, 0x53, 0xfe}, 5, 0, {0}, false, true, false,
         "aastore needs a type check: software handler at off 3 expected"},
        {"null", {0x01, 0x03, 0x2e, 0xfe}, 4, 0, {0}, false, false, false,
         "iaload of null: exit N (+0x400); r5.low says whether the stack is in memory"},
        {"bounds", {0x2a, 0x08, 0x2e, 0xfe}, 4, 0, {0}, false, true, false,
         "a[5] of 4: exit B (+0x404) at off 2"},
        {"negative", {0x2a, 0x02, 0x2e, 0xfe}, 4, 0, {0}, false, true, false,
         "a[-1]: exit B (+0x404)"},
        {"cached", {0x04, 0x05, 0x06, 0x07, 0x08, 0x01, 0x03, 0x2e, 0xfe}, 9, 0, {0}, false, false,
         false, "five ints then null[0]: exit N at off 7, r5.low shows cache state"},
        {"idiv", {0x10, 0x07, 0x05, 0x6c, 0xfe}, 5, 0, {0}, false, false, false,
         "idiv: software handler at off 3 expected (no divide in ARMv5)"},
        {"getfield", {0x2a, 0xb4, 0x00, 0x01, 0xfe}, 5, 0, {0}, false, true, false,
         "getfield: software handler at off 1 expected"},
        {"invoke", {0x2a, 0xb6, 0x00, 0x01, 0xfe}, 5, 0, {0}, false, true, false,
         "invokevirtual: software handler at off 1 expected"},
        {"ireturn", {0x04, 0xac, 0xfe}, 3, 0, {0}, false, false, false,
         "ireturn: software handler at off 1 expected"},
        {"jsr", {0xa8, 0x00, 0x05, 0xfe, 0xfe, 0xfe}, 6, 0, {0}, false, false, false,
         "jsr +5: top is the return address (absolute: code+3?)"},
        {"wide-iinc", {0xc4, 0x84, 0x00, 0x01, 0x01, 0x00, 0xfe}, 7, 0, {0}, false, false, false,
         "wide iinc 1 256: local1 00000120"},
        {"fast", {0x2a, 0xcb, 0x00, 0x01, 0xfe}, 5, 0, {0}, false, true, false,
         "0xcb (phoneME's first fast bytecode): software handler at off 1 expected"},
};

static void report_test(const struct test *t, const struct hal_jazelle_result *r,
        void (*print)(const char *)) {
	char line[200];
	report(t->name, r, print);
	snprintf(line, sizeof(line),
	        "jazelle: %-10s local0 %08lx local1 %08lx array %08lx %08lx %08lx config %u "
	        "joscr %08lx",
	        t->name, (unsigned long)r->locals[0], (unsigned long)r->locals[1],
	        (unsigned long)r->array_after[0], (unsigned long)r->array_after[1],
	        (unsigned long)r->array_after[2], r->config_calls, (unsigned long)r->joscr_after);
	print(line);
	snprintf(line, sizeof(line), "jazelle: %-10s want: %s", t->name, t->what);
	print(line);
}

int jazelle_probe_tests(void (*print)(const char *line)) {
	if (jazelle_vm_started()) {
		print("jazelle: a Java run uses Jazelle: try again when it has ended");
		return -1;
	}
	void *mem = NULL;
	if (posix_memalign(&mem, HAL_JAZELLE_MEM_ALIGN, HAL_JAZELLE_MEM_BYTES) != 0)
		return -1;
	struct hal_jazelle_result *r = malloc(sizeof(*r));
	if (!r) {
		free(mem);
		return -1;
	}
	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		const struct test *t = &tests[i];
		struct hal_jazelle_setup su;
		setup_init(&su, t->code, t->len);
		su.stack_words = t->stack_words;
		memcpy(su.stack, t->stack, sizeof(t->stack));
		if (t->local0_arr)
			su.locals[0] = (int32_t)ARR;
		if (t->r4_junk) {
			su.r4_given = true;
			su.r4 = 0xDEADBEEF;
		}
		su.invalidate = t->invalidate;
		/* BXJ falls back immediately in the emulator. Expose the operands it cannot run. */
		char line[128];
		int n = snprintf(line, sizeof(line), "jazelle: %s code", t->name);
		for (size_t j = 0; j < su.len && n < (int)sizeof(line) - 3; j++)
			n += snprintf(line + n, sizeof(line) - n, " %02x", su.code[j]);
		print(line);
		if (hal_jazelle_run_setup(mem, &su, r) == 0)
			report_test(t, r, print);
	}
	free(r);
	free(mem);
	return 0;
}

/* The code and stack for one opcode of the scan: forward branches only, every operand that
   could be a reference the test array, so whatever the hardware does stays in the probe's
   memory. */
static void scan_setup(struct hal_jazelle_setup *su, uint8_t *code, unsigned op,
        uint32_t code_addr) {
	memset(code, 0xfe, 24);
	code[0] = (uint8_t)op;
	code[1] = 0x00;
	code[2] = 0x05; /* a branch offset of 5: the impdep1 at 5 */
	setup_init(su, code, 24);
	for (unsigned i = 0; i < 8; i++)
		su->stack[i] = ARR;
	su->stack_words = 8;
	if ((op >= 0x2e && op <= 0x35) || op == 0x84) { /* array loads: index 1 on top */
		su->stack[7] = 1;
	} else if (op >= 0x4f && op <= 0x56) { /* array stores: array, index 1, value(s) */
		bool wide = op == 0x50 || op == 0x52;
		su->stack[4 + !wide] = ARR;
		su->stack[5 + !wide] = 1;
		su->stack[6 + !wide] = 0x55;
		if (wide)
			su->stack[7] = 0x66;
		if (op == 0x53)
			su->stack[7] = ARR;
	}
	switch (op) {
	case 0x10: /* bipush 0 */
	case 0x12: /* ldc #0 */
	case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: /* xload 0 */
	case 0x36: case 0x37: case 0x38: case 0x39: case 0x3a: /* xstore 0 */
	case 0xbc: /* newarray (type 0) */
		code[1] = 0x00;
		code[2] = 0x00; /* nop, then impdep1 at 3 */
		break;
	case 0x84: /* iinc 0 1 */
		code[1] = 0x00;
		code[2] = 0x01;
		break;
	case 0xa9: /* ret 0: local 0 is impdep1's address */
		code[1] = 0x00;
		su->locals[0] = (int32_t)(code_addr + 5);
		break;
	case 0xaa: { /* tableswitch: default, low 0, high 0, offset 0 all go to 20 */
		static const uint8_t ts[] = {0xaa, 0, 0, 0, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0,
		                             0, 0, 0, 20};
		memcpy(code, ts, sizeof(ts));
		break;
	}
	case 0xab: { /* lookupswitch: default 20, one pair (0, 20) */
		static const uint8_t ls[] = {0xab, 0, 0, 0, 0, 0, 0, 20, 0, 0, 0, 1, 0, 0, 0, 0,
		                             0, 0, 0, 20};
		memcpy(code, ls, sizeof(ls));
		break;
	}
	case 0xc4: { /* wide iload 0 */
		static const uint8_t w[] = {0xc4, 0x15, 0x00, 0x00};
		memcpy(code, w, sizeof(w));
		break;
	}
	case 0xc8: case 0xc9: { /* goto_w, jsr_w +8 */
		const uint8_t w[] = {(uint8_t)op, 0, 0, 0, 8};
		memcpy(code, w, sizeof(w));
		break;
	}
	default:
		break;
	}
}

int jazelle_probe_scan(bool verbose, void (*print)(const char *line)) {
	if (jazelle_vm_started()) {
		print("jazelle: a Java run uses Jazelle: try again when it has ended");
		return -1;
	}
	void *mem = NULL;
	if (posix_memalign(&mem, HAL_JAZELLE_MEM_ALIGN, HAL_JAZELLE_MEM_BYTES) != 0)
		return -1;
	struct hal_jazelle_result *r = malloc(sizeof(*r));
	if (!r) {
		free(mem);
		return -1;
	}
	char map[256 + 1];
	uint8_t code[24];
	uint32_t code_addr = (uint32_t)(uintptr_t)hal_jazelle_code(mem);
	for (unsigned op = 0; op < 256; op++) {
		struct hal_jazelle_setup su;
		scan_setup(&su, code, op, code_addr);
		map[op] = '-';
		if (op == 0xfe)
			continue; /* the end of every run */
		if (verbose) {
			char line[32];
			snprintf(line, sizeof(line), "jazelle: op %02x next", op);
			print(line);
		}
		if (hal_jazelle_run_setup(mem, &su, r) != 0)
			continue;
		map[op] = exit_letter(r);
		if (verbose || map[op] == 'H' || map[op] == '?') {
			char name[12];
			snprintf(name, sizeof(name), "op %02x", op);
			report(name, r, print);
		}
	}
	map[256] = 0;
	print("jazelle: scan: H hardware, S software handler, N null, B bounds, J JE clear,"
	      " C configuration, P prefetch abort, F fallback, ? other");
	for (unsigned row = 0; row < 8; row++) {
		char line[80];
		snprintf(line, sizeof(line), "jazelle: scan %02x-%02x %.32s", row * 32, row * 32 + 31,
		        map + row * 32);
		print(line);
	}
	free(r);
	free(mem);
	return 0;
}

int jazelle_vm_selftest(void (*print)(const char *line)) {
	if (jazelle_vm_started()) {
		print("jazelle: a Java run uses Jazelle: try again when it has ended");
		return -1;
	}
	void *mem = NULL;
	if (posix_memalign(&mem, HAL_JAZELLE_MEM_ALIGN, HAL_JAZELLE_MEM_BYTES) != 0)
		return -1;
	int failures = hal_jazelle_vm_selftest(mem, print);
	free(mem);
	return failures;
}

/* The preempt experiment: iinc 1 1; goto -3, local 1 counting, interrupts on. */
static const uint8_t loop_code[] = {0x84, 0x01, 0x01, 0xa7, 0xff, 0xfd, 0xfe, 0xfe};

struct jazelle_loop {
	void *mem;
	struct hal_jazelle_result r;
	uint64_t start_us, end_us;
	volatile bool done;
	int pokes;
};

struct jazelle_loop *jazelle_loop_new(void) {
	if (jazelle_vm_started())
		return NULL;
	struct jazelle_loop *l = calloc(1, sizeof(*l));
	if (!l)
		return NULL;
	if (posix_memalign(&l->mem, HAL_JAZELLE_MEM_ALIGN, HAL_JAZELLE_MEM_BYTES) != 0) {
		free(l);
		return NULL;
	}
	return l;
}

void jazelle_loop_run(struct jazelle_loop *l) {
	struct hal_jazelle_setup su;
	setup_init(&su, loop_code, sizeof(loop_code));
	su.locals[1] = 0;
	su.interrupts = true;
	l->start_us = hal_time_us();
	hal_jazelle_run_setup(l->mem, &su, &l->r);
	l->end_us = hal_time_us();
	l->done = true;
}

bool jazelle_loop_done(const struct jazelle_loop *l) {
	return l->done;
}

void jazelle_loop_poke(struct jazelle_loop *l, enum jazelle_poke how) {
	l->pokes++;
	switch (how) {
	case JAZELLE_POKE_JE:
		hal_jazelle_write_jmcr(STOCK_JMCR & ~1u);
		break;
	case JAZELLE_POKE_CV:
		hal_jazelle_write_jmcr(STOCK_JMCR);
		hal_jazelle_write_joscr(0);
		break;
	case JAZELLE_POKE_CODE: {
		uint8_t *code = hal_jazelle_code(l->mem);
		code[3] = 0xfe; /* goto -> impdep1 */
		hal_code_sync(code, 8);
		break;
	}
	}
}

void jazelle_loop_report(struct jazelle_loop *l, void (*print)(const char *line)) {
	char line[200];
	if (!l->done) {
		print("jazelle: preempt: the loop never left Jazelle state: it keeps running at low "
		      "priority until the phone restarts");
		return;
	}
	report("preempt", &l->r, print);
	uint32_t us = (uint32_t)(l->end_us - l->start_us);
	uint32_t n = (uint32_t)l->r.locals[1];
	snprintf(line, sizeof(line),
	        "jazelle: preempt: %lu iterations (iinc, goto) in %lu us after %d pokes, cpsr %08lx, "
	        "config %u, joscr %08lx", (unsigned long)n, (unsigned long)us, l->pokes,
	        (unsigned long)l->r.cpsr, l->r.config_calls, (unsigned long)l->r.joscr_after);
	print(line);
	free(l->mem);
	free(l);
}
