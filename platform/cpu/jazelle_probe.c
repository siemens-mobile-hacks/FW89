/* SPDX-License-Identifier: MIT */
/* The Jazelle DBX probe's report (platform/jazelle.h, hal/jazelle.h). */
#include <stdio.h>
#include <stdlib.h>

#include <hal/jazelle.h>
#include <platform/jazelle.h>

/* JMCR as the stock VM sets it (doc/hw/stock-java.md fact 5): JE and bits 27-29. */
#define STOCK_JMCR 0x38000001u

static const uint8_t default_code[] = {0x1a, 0x06, 0x60, 0xfe}; /* iload_0 iconst_3 iadd impdep1 */

static const char *exit_name(int exit, char *buf, size_t len) {
	if (exit == HAL_JAZELLE_FALLBACK)
		return "BXJ fell back to ARM (no Jazelle state entered)";
	if (exit == HAL_JAZELLE_HANDLER)
		return "software handler of the bytecode at lr";
	if (exit == HAL_JAZELLE_CONFIG_FALLBACK)
		return "BXJ fell back after a configuration-invalid call";
	if (exit >= HAL_JAZELLE_SPECIAL && exit < HAL_JAZELLE_SPECIAL + 8) {
		static const char *names[] = {"null pointer", "array bounds", "+0x408", "JE clear",
		        "configuration invalid (too many)", "prefetch abort", "+0x418", "+0x41C"};
		snprintf(buf, len, "special handler +0x%03X (%s)", 0x400 + 4 * (exit - HAL_JAZELLE_SPECIAL),
		        names[exit - HAL_JAZELLE_SPECIAL]);
		return buf;
	}
	snprintf(buf, len, "unknown exit %d", exit);
	return buf;
}

int jazelle_probe(const uint8_t *code, size_t len, void (*print)(const char *line)) {
	char line[160], name[64];
	struct hal_jazelle_regs regs;
	hal_jazelle_regs(&regs);
	snprintf(line, sizeof(line), "jazelle: JIDR %08lx JOSCR %08lx JMCR %08lx",
	        (unsigned long)regs.jidr, (unsigned long)regs.joscr, (unsigned long)regs.jmcr);
	print(line);
	if (!code)
		return 0;
	if (jazelle_vm_started()) {
		print("jazelle: a Java run uses Jazelle: try again when it has ended");
		return -1;
	}
	if (len == 0) {
		code = default_code;
		len = sizeof(default_code);
	}
	void *mem = NULL;
	if (posix_memalign(&mem, HAL_JAZELLE_MEM_ALIGN, HAL_JAZELLE_MEM_BYTES) != 0)
		return -1;
	int32_t locals[HAL_JAZELLE_LOCALS] = {0x10, 0x20, 0x30, 0x40};
	struct hal_jazelle_result r;
	int ret = hal_jazelle_run(mem, code, len, locals, STOCK_JMCR, &r);
	free(mem);
	if (ret != 0)
		return -1;

	int n = snprintf(line, sizeof(line), "jazelle: ran %u bytes:", (unsigned)len);
	for (size_t i = 0; i < len && i < 16 && n < (int)sizeof(line) - 4; i++)
		n += snprintf(line + n, sizeof(line) - n, " %02x", code[i]);
	print(line);
	snprintf(line, sizeof(line), "jazelle: JMCR written %08lx, read back %08lx",
	        (unsigned long)r.jmcr_written, (unsigned long)r.jmcr_after);
	print(line);
	snprintf(line, sizeof(line), "jazelle: exit: %s; configuration calls %u",
	        exit_name(r.exit, name, sizeof(name)), r.config_calls);
	print(line);
	long off = (long)r.lr - (long)r.code;
	snprintf(line, sizeof(line), "jazelle: lr %08lx (bytecode offset %ld), cpsr %08lx",
	        (unsigned long)r.lr, off, (unsigned long)r.cpsr);
	print(line);
	snprintf(line, sizeof(line), "jazelle: r0 %08lx r1 %08lx r2 %08lx r3 %08lx r4 %08lx",
	        (unsigned long)r.regs[0], (unsigned long)r.regs[1], (unsigned long)r.regs[2],
	        (unsigned long)r.regs[3], (unsigned long)r.regs[4]);
	print(line);
	snprintf(line, sizeof(line), "jazelle: r5 %08lx r6 %08lx (stack base %08lx) r7 %08lx r8 %08lx",
	        (unsigned long)r.regs[5], (unsigned long)r.regs[6], (unsigned long)r.stack,
	        (unsigned long)r.regs[7], (unsigned long)r.regs[8]);
	print(line);
	n = snprintf(line, sizeof(line), "jazelle: stack %u words:", r.stack_words);
	for (unsigned i = 0;
	        i < r.stack_words && i < HAL_JAZELLE_STACK_SHOWN && n < (int)sizeof(line) - 10; i++)
		n += snprintf(line + n, sizeof(line) - n, " %08lx", (unsigned long)r.stack_top[i]);
	print(line);
	return 0;
}
