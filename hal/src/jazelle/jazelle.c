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
};

_Static_assert(offsetof(struct jz_ctx, regs) == 28, "jazelle_entry.S CTX_REGS");
_Static_assert(offsetof(struct jz_ctx, jmcr) == 76, "jazelle_entry.S CTX_JMCR");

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

_Static_assert(OFF_CODE + HAL_JAZELLE_CODE_MAX <= HAL_JAZELLE_MEM_BYTES, "probe memory");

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

void hal_jazelle_regs(struct hal_jazelle_regs *out) {
	out->jidr = jidr();
	out->joscr = joscr();
	out->jmcr = jmcr();
}

int hal_jazelle_run(void *mem, const uint8_t *code, size_t len, const int32_t *locals,
        uint32_t jmcr_value, struct hal_jazelle_result *out) {
	uintptr_t base = (uintptr_t)mem;
	if (!mem || (base & (HAL_JAZELLE_MEM_ALIGN - 1)) || !code || len == 0 ||
	        len > HAL_JAZELLE_CODE_MAX || !out)
		return -1;
	memset(out, 0, sizeof(*out));
	memset(mem, 0, HAL_JAZELLE_MEM_BYTES);

	uint32_t *table = (uint32_t *)(base + OFF_TABLE);
	for (int i = 0; i < 256; i++)
		table[i] = (uint32_t)(uintptr_t)hal_jazelle_handler;
	for (int i = 0; i < 8; i++)
		table[256 + i] = (uint32_t)(uintptr_t)hal_jazelle_special + i * SPECIAL_STUB_BYTES;
	if (locals)
		memcpy((void *)(base + OFF_LOCALS), locals, HAL_JAZELLE_LOCALS * 4);
	memcpy((void *)(base + OFF_CODE), code, len);
	hal_code_sync(mem, HAL_JAZELLE_MEM_BYTES);

	struct jz_ctx ctx = {
	        .table = base + OFF_TABLE,
	        .stack = base + OFF_STACK,
	        .locals = base + OFF_LOCALS,
	        .cpool = base + OFF_CPOOL,
	        .code = base + OFF_CODE,
	        .jmcr = jmcr_value,
	};
	hal_jazelle_regs(&out->before);
	out->jmcr_written = jmcr_value;
	out->code = ctx.code;
	out->stack = ctx.stack;

	hal_irqstate_t irq = hal_irq_save();
	set_jmcr(jmcr_value);
	hal_jazelle_enter(&ctx);
	out->jmcr_after = jmcr();
	set_jmcr(out->before.jmcr);
	hal_irq_restore(irq);

	out->exit = (int)ctx.exit;
	memcpy(out->regs, ctx.regs, sizeof(out->regs));
	out->lr = ctx.lr;
	out->cpsr = ctx.cpsr;
	out->config_calls = ctx.config_calls;
	uint32_t r6 = ctx.regs[6];
	if (r6 >= ctx.stack && r6 <= ctx.stack + STACK_WORDS * 4 && !(r6 & 3)) {
		out->stack_words = (r6 - ctx.stack) / 4;
		unsigned n = out->stack_words < HAL_JAZELLE_STACK_SHOWN ? out->stack_words
		                                                        : HAL_JAZELLE_STACK_SHOWN;
		memcpy(out->stack_top, (void *)(uintptr_t)ctx.stack, n * 4);
	}
	return 0;
}
