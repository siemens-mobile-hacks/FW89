/* SPDX-License-Identifier: MIT */
/* Jazelle DBX probe (hal/include/hal/jazelle.h). */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <hal/jazelle.h>
#include <hal/os.h>

/* The context jazelle_entry.S works with: keep the offsets there in step. */
struct jz_ctx {
	uint32_t table, stack, locals, cpool, code;
	uint32_t sp;
	uint32_t exit;
	uint32_t regs[9];
	uint32_t lr, cpsr;
	uint32_t config_calls;
	uint32_t jmcr;
	uint32_t r4;
};

_Static_assert(offsetof(struct jz_ctx, regs) == 28, "jazelle_entry.S CTX_REGS");
_Static_assert(offsetof(struct jz_ctx, jmcr) == 76, "jazelle_entry.S CTX_JMCR");
_Static_assert(offsetof(struct jz_ctx, r4) == 80, "jazelle_entry.S CTX_R4");

void hal_jazelle_enter(struct jz_ctx *ctx);
void hal_jazelle_handler(void);
void hal_jazelle_special(void);

#define SPECIAL_STUB_BYTES 8

/* Where hal_jazelle_run() puts things in its memory. */
#define OFF_TABLE   0x000 /* 256 software handlers, then 8 special ones at + 0x400 */
#define OFF_STACK   0x420
#define STACK_WORDS 64
#define OFF_LOCALS  (OFF_STACK + STACK_WORDS * 4)
#define OFF_CPOOL   (OFF_LOCALS + HAL_JAZELLE_LOCALS * 4)
#define CPOOL_WORDS 16
#define OFF_CODE    (OFF_CPOOL + CPOOL_WORDS * 4)
/* The test array: a class word, the length, the elements (c3 = 0x1200); room after it for
   accesses past its end by a bytecode the hardware runs with other offsets. */
#define OFF_ARRAY   0x800

_Static_assert(OFF_CODE + HAL_JAZELLE_CODE_MAX <= OFF_ARRAY, "probe memory");
_Static_assert(OFF_ARRAY + (2 + HAL_JAZELLE_ARRAY_MAX) * 4 <= HAL_JAZELLE_MEM_BYTES, "probe memory");

static uint32_t jidr(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c0, c0, 0" : "=r"(v));
	return v;
}

static uint32_t joscr(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c1, c0, 0" : "=r"(v));
	return v;
}

static uint32_t jmcr(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c2, c0, 0" : "=r"(v));
	return v;
}

static void set_jmcr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c2, c0, 0" : : "r"(v) : "memory");
}

void hal_jazelle_write_jmcr(uint32_t v) {
	set_jmcr(v);
}

void hal_jazelle_write_joscr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c1, c0, 0" : : "r"(v) : "memory");
}

uint8_t *hal_jazelle_code(void *mem) {
	return (uint8_t *)mem + OFF_CODE;
}

void hal_jazelle_regs(struct hal_jazelle_regs *out) {
	out->jidr = jidr();
	out->joscr = joscr();
	out->jmcr = jmcr();
}

static uint32_t resolve(uint32_t v, uintptr_t array) {
	return v == HAL_JAZELLE_ARRAY_REF ? (uint32_t)array : v;
}

int hal_jazelle_run_setup(void *mem, const struct hal_jazelle_setup *su,
        struct hal_jazelle_result *out) {
	uintptr_t base = (uintptr_t)mem;
	if (!mem || (base & (HAL_JAZELLE_MEM_ALIGN - 1)) || !su || !su->code || su->len == 0 ||
	        su->len > HAL_JAZELLE_CODE_MAX || su->stack_words > HAL_JAZELLE_STACK_IN ||
	        su->array_len > HAL_JAZELLE_ARRAY_MAX || !out)
		return -1;
	memset(out, 0, sizeof(*out));
	memset(mem, 0, HAL_JAZELLE_MEM_BYTES);

	uint32_t *table = (uint32_t *)(base + OFF_TABLE);
	for (int i = 0; i < 256; i++)
		table[i] = (uint32_t)(uintptr_t)hal_jazelle_handler;
	for (int i = 0; i < 8; i++)
		table[256 + i] = (uint32_t)(uintptr_t)hal_jazelle_special + i * SPECIAL_STUB_BYTES;
	uintptr_t array = base + OFF_ARRAY;
	uint32_t *a = (uint32_t *)array;
	a[1] = su->array_len;
	for (unsigned i = 0; i < su->array_len; i++)
		a[2 + i] = (uint32_t)su->array[i];
	uint32_t *locals = (uint32_t *)(base + OFF_LOCALS);
	for (int i = 0; i < HAL_JAZELLE_LOCALS; i++)
		locals[i] = resolve((uint32_t)su->locals[i], array);
	uint32_t *stack = (uint32_t *)(base + OFF_STACK);
	for (unsigned i = 0; i < su->stack_words; i++)
		stack[i] = resolve(su->stack[i], array);
	memcpy((void *)(base + OFF_CODE), su->code, su->len);
	hal_code_sync(mem, HAL_JAZELLE_MEM_BYTES);

	struct jz_ctx ctx = {
	        .table = base + OFF_TABLE,
	        .stack = base + OFF_STACK + su->stack_words * 4,
	        .locals = base + OFF_LOCALS,
	        .cpool = base + OFF_CPOOL,
	        .code = base + OFF_CODE,
	        .jmcr = su->jmcr,
	        .r4 = su->r4_given ? su->r4 : locals[0],
	};
	hal_jazelle_regs(&out->before);
	out->jmcr_written = su->jmcr;
	out->code = ctx.code;
	out->stack = base + OFF_STACK;
	out->array = array;

	hal_irqstate_t irq = hal_irq_save();
	if (su->invalidate)
		hal_jazelle_write_joscr(0);
	set_jmcr(su->jmcr);
	if (su->interrupts)
		hal_irq_restore(irq);
	hal_jazelle_enter(&ctx);
	if (su->interrupts)
		irq = hal_irq_save();
	out->jmcr_after = jmcr();
	out->joscr_after = joscr();
	set_jmcr(out->before.jmcr);
	hal_irq_restore(irq);

	out->exit = (int)ctx.exit;
	memcpy(out->regs, ctx.regs, sizeof(out->regs));
	out->lr = ctx.lr;
	out->cpsr = ctx.cpsr;
	out->config_calls = ctx.config_calls;
	memcpy(out->locals, locals, sizeof(out->locals));
	for (unsigned i = 0; i < HAL_JAZELLE_ARRAY_MAX; i++)
		out->array_after[i] = (int32_t)a[2 + i];
	uint32_t r6 = ctx.regs[6];
	uint32_t top = base + OFF_STACK + STACK_WORDS * 4;
	if (r6 >= out->stack && r6 <= top && !(r6 & 3)) {
		out->stack_words = (r6 - out->stack) / 4;
		unsigned n = out->stack_words < HAL_JAZELLE_STACK_SHOWN ? out->stack_words
		                                                        : HAL_JAZELLE_STACK_SHOWN;
		memcpy(out->stack_top, (void *)(uintptr_t)out->stack, n * 4);
	}
	return 0;
}

int hal_jazelle_run(void *mem, const uint8_t *code, size_t len, const int32_t *locals,
        uint32_t jmcr_value, struct hal_jazelle_result *out) {
	struct hal_jazelle_setup su = {.code = code, .len = len, .jmcr = jmcr_value};
	if (locals)
		memcpy(su.locals, locals, sizeof(su.locals));
	return hal_jazelle_run_setup(mem, &su, out);
}
