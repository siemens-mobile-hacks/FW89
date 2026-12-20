/* SPDX-License-Identifier: MIT */
/* qemu TCG plugin: counts guest instructions and prints the count each time the guest enters
   the function named bench_mark (its first argument, r0, is printed too). */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <glib.h>
#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static struct qemu_plugin_scoreboard *counts;
static qemu_plugin_u64 count;
static struct qemu_plugin_register *r0;

static void mark(unsigned int cpu, void *udata) {
	(void)udata;
	GByteArray *buf = g_byte_array_new();
	uint32_t v = 0;
	if (r0 && qemu_plugin_read_register(r0, buf) >= 4)
		memcpy(&v, buf->data, 4);
	g_byte_array_free(buf, TRUE);
	fprintf(stderr, "MARK %" PRIu32 " %" PRIu64 "\n", v, qemu_plugin_u64_get(count, cpu));
}

static void tb_trans(qemu_plugin_id_t id, struct qemu_plugin_tb *tb) {
	(void)id;
	size_t n = qemu_plugin_tb_n_insns(tb);
	for (size_t i = 0; i < n; i++) {
		struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
		const char *sym = qemu_plugin_insn_symbol(insn);
		if (sym && !strcmp(sym, "bench_mark"))
			qemu_plugin_register_vcpu_insn_exec_cb(
			        insn, mark, QEMU_PLUGIN_CB_R_REGS, NULL);
		qemu_plugin_register_vcpu_insn_exec_inline_per_vcpu(
		        insn, QEMU_PLUGIN_INLINE_ADD_U64, count, 1);
	}
}

static void vcpu_init(qemu_plugin_id_t id, unsigned int cpu) {
	(void)id;
	(void)cpu;
	GArray *regs = qemu_plugin_get_registers();
	for (guint i = 0; i < regs->len; i++) {
		qemu_plugin_reg_descriptor *d = &g_array_index(regs, qemu_plugin_reg_descriptor, i);
		if (!strcmp(d->name, "r0"))
			r0 = d->handle;
	}
	g_array_free(regs, TRUE);
}

static void at_exit(qemu_plugin_id_t id, void *p) {
	(void)id;
	(void)p;
	fprintf(stderr, "TOTAL %" PRIu64 "\n", qemu_plugin_u64_sum(count));
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(
        qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv) {
	(void)info;
	(void)argc;
	(void)argv;
	counts = qemu_plugin_scoreboard_new(sizeof(uint64_t));
	count = qemu_plugin_scoreboard_u64(counts);
	qemu_plugin_register_vcpu_init_cb(id, vcpu_init);
	qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans);
	qemu_plugin_register_atexit_cb(id, at_exit, NULL);
	return 0;
}
