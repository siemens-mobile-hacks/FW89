/* SPDX-License-Identifier: MIT */
/*
 * A thread that ran into the bottom of its stack (NuttX patch 0008, D83): named on the console
 * straight through the UART, as syslog may be what broke, then NuttX's panic. The scheduler
 * calls this at a switch away from the thread, before any other thread runs.
 *   PANIC stack overflow: <name> pid <n> stack <bottom>-<top> sp <sp>
 * A console program's thread (platform/program.h) is stopped instead: its stack has a guard page
 * below it, so the memory under it is not another thread's.
 */
#include <nuttx/config.h>

#include <stdbool.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/sched.h>

#include "arm_internal.h"
#include "chip.h"

bool pmb887x_program_overflow(struct tcb_s *tcb);

struct tcb_s *pmb887x_overflowed; /* for the crash report: the thread, not who runs now */

#ifdef CONFIG_STACK_COLORATION

static void put_hex(uint32_t v) {
	char buf[9];

	for (int i = 7; i >= 0; i--, v >>= 4)
		buf[i] = "0123456789abcdef"[v & 0xF];
	buf[8] = '\0';
	pmb887x_lowputs(buf);
}

void up_stack_overflow(struct tcb_s *tcb) {
	if (pmb887x_program_overflow(tcb))
		return;
	char pid[12];
	unsigned int n = sizeof(pid) - 1;
	uint32_t v = (uint32_t)tcb->pid;

	up_irq_save();
	pid[n] = '\0';
	do {
		pid[--n] = (char)('0' + v % 10);
		v /= 10;
	} while (v && n);

	pmb887x_lowputs("\nPANIC stack overflow: ");
#if CONFIG_TASK_NAME_SIZE > 0
	pmb887x_lowputs(tcb->name);
#endif
	pmb887x_lowputs(" pid ");
	pmb887x_lowputs(&pid[n]);
	pmb887x_lowputs(" stack ");
	put_hex((uint32_t)tcb->stack_base_ptr);
	pmb887x_lowputs("-");
	put_hex((uint32_t)tcb->stack_base_ptr + tcb->adj_stack_size);
	if (tcb->xcp.regs) {
		pmb887x_lowputs(" sp ");
		put_hex(up_getusrsp(tcb->xcp.regs));
	}
	pmb887x_lowputs("\n");
	pmb887x_overflowed = tcb;
	PANIC();
}
#endif
