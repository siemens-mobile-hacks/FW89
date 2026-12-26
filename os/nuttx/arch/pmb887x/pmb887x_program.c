/* SPDX-License-Identifier: MIT */
/*
 * Console programs (platform/program.h, D111): their tasks, stacks with guard pages, and how a
 * fault or a stop ends one program without the rest of the phone.
 *
 * pmb887x_progfault.S sends every data abort, prefetch abort and undefined instruction here
 * first, in the exception mode with IRQs off, on a stack of its own (so an overflow into a guard
 * page can still be handled). pmb887x_program_fault() claims faults of a program's task in task
 * context (SYS mode, IRQs on, the scheduler unlocked): the task resumes in program_exit_path() at
 * the top of its stack, which restores the task's TLS block (an overflow may have reached it,
 * at the bottom of the stack), writes the reason to the program's stderr and exits. Everything
 * else goes on to NuttX's handlers as before.
 *
 * exit() runs the program's handlers and flushes its streams, on data the program may have damaged,
 * and its other threads run on meanwhile: a fault after the first resumes in program_end_path(),
 * which only leaves. A fault there goes to NuttX's handlers too.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/sched.h>
#include <nuttx/tls.h>

#include <arch/irq.h>

#include <platform/memprot.h>
#include <platform/program.h>

#include "arm.h"
#include "sched/sched.h"

#define GUARD      MEMPROT_PAGE
#define SRAM_START 0x00080000u
#define SRAM_END   0x00098000u
#define STOP_GRACE 2000 /* ms before a stop no longer waits for the program's own code */

enum { WHY_STOP, WHY_DATA, WHY_PREFETCH, WHY_UNDEF };

struct prog {
	int pid; /* 0: a free slot */
	struct task_group_s *group;
	uint8_t *mem; /* the guard page, then the stack */
	size_t stack;
	uintptr_t code_start, code_end;
	int (*entry)(int argc, char **argv);
	uint8_t tls[sizeof(struct tls_info_s)];
	bool started, stopping, faulted, overflowed;
	bool reaped;    /* waitpid() gave the status; the task may still be closing its files */
	int status;     /* its exit status, from the first fault or stop on, or once reaped */
	pid_t exiting;  /* the thread in program_exit_path() */
	pid_t ending;   /* the last one sent to program_end_path() */
	clock_t stop_at;
	int why;
	uint32_t fault_pc, fault_addr;
	bool fault_guard;
	char name[CONFIG_TASK_NAME_SIZE + 1];
};

static struct prog g_progs[PROGRAM_MAX];

/* For pmb887x_progfault.S: its stack, and where a claimed fault resumes (pc, sp, cpsr, r0). */
uint32_t g_program_fault_stack[128] __attribute__((aligned(8)));
uint32_t g_program_resume[4];

static struct prog *by_group(struct task_group_s *group) {
	for (unsigned i = 0; i < PROGRAM_MAX; i++)
		if (group && g_progs[i].pid && g_progs[i].group == group)
			return &g_progs[i];
	return NULL;
}

static struct prog *by_pid(int pid) {
	for (unsigned i = 0; i < PROGRAM_MAX; i++)
		if (pid > 0 && g_progs[i].pid == pid)
			return &g_progs[i];
	return NULL;
}

int program_self(void) {
	struct prog *p = by_group(nxsched_self()->group);
	return p ? p->pid : 0;
}

static uint32_t stack_top(struct tcb_s *tcb) {
	return ((uint32_t)(uintptr_t)tcb->stack_base_ptr + tcb->adj_stack_size) & ~7u;
}

static void program_exit_path(int why) {
	struct prog *p = by_group(nxsched_self()->group);
	int status = 128 + SIGINT;
	char line[128];
	int n = 0;
	if (p && nxsched_self()->pid == p->pid)
		memcpy(tls_get_info(), p->tls, sizeof(p->tls));
	if (p && why != WHY_STOP) {
		const char *what = why == WHY_UNDEF ? "illegal instruction" : "segmentation fault";
		status = p->status;
		if (p->fault_guard)
			n = snprintf(line, sizeof(line), "%s: stack overflow (pc %08lx)\n", p->name,
			        (unsigned long)p->fault_pc);
		else if (why == WHY_DATA)
			n = snprintf(line, sizeof(line), "%s: %s at %08lx (pc %08lx)\n", p->name, what,
			        (unsigned long)p->fault_addr, (unsigned long)p->fault_pc);
		else
			n = snprintf(line, sizeof(line), "%s: %s (pc %08lx)\n", p->name, what,
			        (unsigned long)p->fault_pc);
		syslog(LOG_WARNING, "program: %s", line);
		if (n > 0)
			write(2, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
	}
	exit(status);
}

/* After a second fault: no handler, no flush, nothing of the program's memory. A thread other than
 * the exiting one waits for that one's _exit() to end it, as it may hold a lock of the core now;
 * only if it doesn't get there does this one end the program. */
static void program_end_path(int why) {
	struct prog *p = by_group(nxsched_self()->group);
	pid_t self = nxsched_self()->pid;
	(void)why;
	if (p && self == p->pid)
		memcpy(tls_get_info(), p->tls, sizeof(p->tls));
	if (p && self != p->exiting)
		nxsched_usleep(STOP_GRACE * 1000);
	_exit(p ? p->status : 128 + SIGSEGV);
}

static int fault_status(uint32_t why) {
	return 128 + (why == WHY_UNDEF ? SIGILL : SIGSEGV);
}

static void resume(struct tcb_s *tcb, void (*path)(int why), uint32_t spsr, uint32_t why) {
	g_program_resume[0] = (uint32_t)(uintptr_t)path;
	g_program_resume[1] = stack_top(tcb);
	g_program_resume[2] = PSR_MODE_SYS | (spsr & PSR_F_BIT);
	g_program_resume[3] = why;
}

uint32_t pmb887x_program_fault(uint32_t spsr, uint32_t pc, uint32_t why) {
	if ((spsr & PSR_MODE_MASK) != PSR_MODE_SYS || (spsr & PSR_I_BIT))
		return 0;
	struct tcb_s *tcb = this_task();
	if (!tcb || tcb->lockcount || !tcb->group)
		return 0;
	struct prog *p = by_group(tcb->group);
	if (!p || !p->started)
		return 0;
	if (p->faulted) {
		if (p->ending == tcb->pid || (tcb->flags & TCB_FLAG_EXIT_PROCESSING))
			return 0;
		p->ending = tcb->pid;
		resume(tcb, program_end_path, spsr, why);
		return 1;
	}
	uint32_t far = 0;
	if (why == WHY_DATA)
		__asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(far));
	else if (why == WHY_PREFETCH)
		far = pc;
	p->faulted = true;
	p->exiting = tcb->pid;
	p->status = fault_status(why);
	p->why = (int)why;
	p->fault_pc = pc;
	p->fault_addr = far;
	p->fault_guard = memprot_is_guard((const void *)(uintptr_t)far) ||
	                 (why == WHY_DATA && (uintptr_t)far >= (uintptr_t)p->mem &&
	                         (uintptr_t)far < (uintptr_t)p->mem + GUARD);
	resume(tcb, program_exit_path, spsr, why);
	return 1;
}

/* The stack NuttX's handlers of a fault get: the thread's, if its pointer can be pushed to. */
uint32_t pmb887x_bad_sp;

uint32_t pmb887x_fault_stack(uint32_t sp) {
	static uint64_t spare[512];
	const uint32_t low = sp - 256;

	if (sp % 4 == 0 && ((low >= SRAM_START && sp <= SRAM_END) ||
	                           (low >= CONFIG_RAM_START && sp <= CONFIG_RAM_START + CONFIG_RAM_SIZE)) &&
	        !memprot_is_guard((const void *)(uintptr_t)low))
		return sp;
	pmb887x_bad_sp = sp;
	return (uint32_t)(uintptr_t)&spare[sizeof(spare) / sizeof(spare[0])];
}

/* pmb887x_stack.c: a program's thread ran into the bottom of its stack. It is stopped at the next
 * poll, where its saved registers are valid; until then the check finds it again at each switch. */
bool pmb887x_program_overflow(struct tcb_s *tcb) {
	if (!tcb)
		return false;
	/* By pid too: an exiting task's last switch comes after it left its group. */
	struct prog *p = by_pid(tcb->pid);
	if (!p && tcb->group)
		p = by_group(tcb->group);
	if (!p)
		return false;
	p->overflowed = true;
	return true;
}

/* The SGOLD shell and NSH images have no programs; their vectors still come here. */
#if defined(CONFIG_SCHED_WAITPID) && defined(CONFIG_SCHED_HAVE_PARENT)

static void sigint(int signo) {
	(void)signo;
}

static int program_main(int argc, char **argv) {
	sched_lock();
	struct prog *p = by_group(nxsched_self()->group);
	sched_unlock();
	if (!p)
		return 127;
	memcpy(p->tls, tls_get_info(), sizeof(p->tls));
	struct sigaction sa = {.sa_handler = sigint};
	sigaction(SIGINT, &sa, NULL);
	/* A pipe is not a tty: without this, what a program prints shows only when it ends. */
	setvbuf(stdout, NULL, _IOLBF, 0);
	p->started = true;
	return p->entry(argc, argv);
}

int program_spawn(const struct program_spawn *s) {
	if (s->stack < PROGRAM_STACK_MIN || s->stack > PROGRAM_STACK_MAX)
		return -EINVAL;
	struct prog *p = NULL;
	for (unsigned i = 0; i < PROGRAM_MAX && !p; i++)
		if (!g_progs[i].pid && !g_progs[i].mem)
			p = &g_progs[i];
	if (!p)
		return -EAGAIN;
	size_t stack = (s->stack + MEMPROT_PAGE - 1) & ~(size_t)(MEMPROT_PAGE - 1);
	uint8_t *mem = memalign(MEMPROT_PAGE, GUARD + stack);
	if (!mem)
		return -ENOMEM;
	int ret = memprot_set(mem, GUARD, MEMPROT_NONE);
	if (ret < 0) {
		free(mem);
		return ret;
	}
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t attr;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, s->fd_in, 0);
	posix_spawn_file_actions_adddup2(&fa, s->fd_out, 1);
	posix_spawn_file_actions_adddup2(&fa, s->fd_out, 2);
	posix_spawnattr_init(&attr);
	struct sched_param prio = {.sched_priority = PROGRAM_PRIORITY};
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER);
	posix_spawnattr_setschedpolicy(&attr, SCHED_FIFO);
	posix_spawnattr_setschedparam(&attr, &prio);
	posix_spawnattr_setstacksize(&attr, stack);
	posix_spawnattr_setstackaddr(&attr, mem + GUARD);

	memset(p, 0, sizeof(*p));
	p->mem = mem;
	p->stack = stack;
	p->entry = s->entry;
	p->code_start = s->code_start;
	p->code_end = s->code_end;
	strlcpy(p->name, s->name, sizeof(p->name));
	sched_lock();
	int pid = task_spawn(s->name, program_main, &fa, &attr, &s->argv[1], NULL);
	if (pid > 0) {
		struct tcb_s *tcb = nxsched_get_tcb(pid);
		p->pid = pid;
		p->group = tcb ? tcb->group : NULL;
	}
	sched_unlock();
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&attr);
	if (pid <= 0 || !p->group) {
		memprot_set(mem, GUARD, MEMPROT_RW);
		free(mem);
		memset(p, 0, sizeof(*p));
		return pid < 0 ? pid : -ESRCH;
	}
	return pid;
}

/* Sends the task to program_exit_path() where it stands; the scheduler is locked and the task
 * is not running. */
static void redirect(struct tcb_s *tcb, int why) {
	uint32_t *regs = tcb->xcp.regs;
	regs[REG_PC] = (uint32_t)(uintptr_t)program_exit_path;
	regs[REG_SP] = stack_top(tcb);
	regs[REG_LR] = 0;
	regs[REG_R0] = (uint32_t)why;
	regs[REG_CPSR] = PSR_MODE_SYS | (regs[REG_CPSR] & PSR_F_BIT);
}

static void try_stop(struct prog *p) {
	sched_lock();
	struct tcb_s *tcb = nxsched_get_tcb(p->pid);
	if (tcb && tcb != this_task() && tcb->xcp.regs && !tcb->sigdeliver && !p->faulted) {
		uint32_t *regs = tcb->xcp.regs;
		bool own = regs[REG_PC] >= p->code_start && regs[REG_PC] < p->code_end &&
		           (regs[REG_CPSR] & PSR_MODE_MASK) == PSR_MODE_SYS;
		bool late = TICK2MSEC(clock_systime_ticks() - p->stop_at) >= STOP_GRACE;
		if (own || late || p->overflowed) {
			if (!own && !p->overflowed)
				syslog(LOG_WARNING, "program: %s did not reach its own code; stopping it in "
				                    "the core\n", p->name);
			if (p->overflowed) {
				p->fault_guard = true;
				p->fault_pc = regs[REG_PC];
			}
			redirect(tcb, p->overflowed ? WHY_DATA : WHY_STOP);
			p->faulted = true;
			p->exiting = p->pid;
			p->status = p->overflowed ? fault_status(WHY_DATA) : 128 + SIGINT;
			if (tcb->task_state != TSTATE_TASK_READYTORUN)
				kill(p->pid, SIGINT); /* out of its wait, into the exit path */
		}
	}
	sched_unlock();
}

int program_stop(int pid) {
	struct prog *p = by_pid(pid);
	if (!p)
		return -ESRCH;
	if (!p->stopping && !p->reaped) {
		p->stopping = true;
		p->stop_at = clock_systime_ticks();
		kill(pid, SIGINT);
	}
	return 0;
}

/* Whether the task still exists. NuttX tells the parent of an exit before the task closes the files
 * still open, which can wait for the card; its TCB leaves the pid table after that, with interrupts
 * off until the switch away from its stack. */
static bool on_stack(struct prog *p) {
	sched_lock();
	struct tcb_s *tcb = nxsched_get_tcb(p->pid);
	bool on = tcb && tcb->stack_alloc_ptr == p->mem + GUARD;
	/* The group goes before the TCB, and another task's can take its place. */
	if (on && !tcb->group)
		p->group = NULL;
	sched_unlock();
	return on;
}

int program_poll(int pid, int *status) {
	struct prog *p = by_pid(pid);
	if (!p)
		return -ESRCH;
	if (!p->reaped) {
		int st = 0;
		int ret = waitpid(pid, &st, WNOHANG);
		if (ret == 0) {
			if (p->overflowed && !p->faulted)
				p->stopping = true;
			if (p->stopping)
				try_stop(p);
			return 0;
		}
		if (ret < 0 && errno != ECHILD)
			return -errno;
		p->status = ret > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : 128 + SIGKILL;
		p->reaped = true;
	}
	if (on_stack(p))
		return 0;
	*status = p->status;
	memprot_set(p->mem, GUARD, MEMPROT_RW);
	free(p->mem);
	memset(p, 0, sizeof(*p));
	return 1;
}

#endif
