/* SPDX-License-Identifier: MIT */
/*
 * The crash report (doc/logs.md "Crash reports"): of a panic, of a thread that hangs, of a watchdog
 * thread that gets no turn, of interrupts masked too long, and of an assertion that ends only its
 * thread. It is made section by section, the most useful first, and each piece goes into the EXIT
 * log as it is made (platform/exitlog.h; flash images) and into SRAM. A fault meanwhile skips to
 * the next section: NuttX calls the panic notifiers again (patch 0036), and the report goes on from
 * the top of its own stack, which is why nothing here lives in the crashed thread's.
 * A panic and a hang end with the phone stopped and the PMIC watchdog unserved (D83, D101).
 */
#include <nuttx/config.h>

#if !defined(CONFIG_FW89_RAMBOOT)
#define CRASH_EXIT 1
#else
#define CRASH_EXIT 0
#endif

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <nuttx/arch.h>
#include <nuttx/init.h>
#include <nuttx/irq.h>
#include <nuttx/panic_notifier.h>
#include <nuttx/sched.h>
#include <nuttx/semaphore.h>
#include <nuttx/syslog/syslog.h>

#include <hal/rtc.h>
#include <hal/sccu.h>
#include <hal/vibra.h>
#include <hal/wdt.h>
#include <platform/logs.h>
#if CRASH_EXIT
#include <board.h>
#include <hal/cfi.h>
#include <platform/exitlog.h>
#include <hal/pmic.h>
#endif

#include "fw89_crash.h"
#include "fw89_crash_stop.h"

#define CRASH_MAGIC   0x32535243u /* "CRS2" */
#define LEASE_US      10000000u   /* the PMIC watchdog is served this long for a report */
#define STACK_WORDS   128u
#define LAST_BYTES    2048u /* of the ring before the crash */
#define CALLS_MAX     40u
#define CALLS_WORDS   4096u /* of the stack searched for them */
#define HOLDERS_MAX   4
#define FAULTS_MAX    8

struct crash_record g_crash __attribute__((section(".sram_noinit"), aligned(4)));

enum section { FACTS, OPEN, HEAD, STACK, CALLS, WAIT, LAST, THREADS, LOG, DUMP, END, STOPPED };
static const char *const g_sections[] = {"the facts", "EXIT", "the registers", "the stack",
        "the calls", "the wait", "the last lines", "the threads", "the log", "the dump", "the end", ""};

static struct {
	volatile uint8_t at; /* enum section */
	bool active, fatal, hang, irq;
	bool starved; /* the watchdog thread's state matters too */
	bool nested;
	volatile bool writing; /* inside exitlog */
	uint8_t faults, write_faults;
	const char *kind;
	struct tcb_s *tcb;
	uint32_t regs[XCPTCONTEXT_REGS];
	uint32_t last_from, written;
} g;

static uint64_t g_stack[768];
static uint8_t g_raw[512];
static char g_line[256];
static char g_fault[48]; /* the last one while the report was made */

extern uint8_t g_intstackalloc[], g_intstacktop[];
extern struct tcb_s *pmb887x_overflowed;
extern uint32_t pmb887x_bad_sp; /* the one a fault came with, when NuttX got another */
extern const uint8_t _stext[], _etext[], _sramfunc[], _eramfunc[];
#if CRASH_EXIT
extern const uint8_t _ssdram_text[], _esdram_text[];
static struct exitflash g_flash;
#ifdef CONFIG_DEBUG_FEATURES
volatile bool fw89_crash_no_exit, fw89_crash_stack_faults;
#endif
static struct exitlog_crash g_exit;
static struct siesexit_exit g_record;
static uint8_t g_last[LAST_BYTES];
#endif

/* --- Where it goes --------------------------------------------------------------------------- */

static void out(const void *data, uint32_t len) {
	if (g.at != LOG) {
		uint32_t n = CRASH_TEXT - g_crash.len;
		n = len < n ? len : n;
		memcpy(g_crash.text + g_crash.len, data, n);
		g_crash.len += n;
	}
#if CRASH_EXIT
	if (g_exit.seq && !g_exit.err) {
		g.writing = true;
		exitlog_crash_put(&g_exit, data, len);
		g.writing = false;
	}
#endif
}

__attribute__((format(printf, 1, 2))) static void put(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(g_line, sizeof(g_line), fmt, ap);
	va_end(ap);
	if (n > 0)
		out(g_line, (uint32_t)n < sizeof(g_line) ? (uint32_t)n : sizeof(g_line) - 1);
}

/* The console, and through it the ring: no driver, no lock. */
__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(g_line, sizeof(g_line), fmt, ap);
	va_end(ap);
	for (const char *s = g_line; *s; s++)
		up_putc(*s);
}

/* The ring's bytes from..to, from the first whole line on. */
static void put_ring(uint32_t from, uint32_t to) {
	const struct logring *ring = fw89_logs_ring(NULL);
	bool started = false;

	while ((int32_t)(to - from) > 0) {
		uint32_t lost, want = to - from < sizeof(g_raw) ? to - from : sizeof(g_raw);
		uint32_t n = (uint32_t)logring_read(ring, &from, g_raw, want, &lost), at = 0;
		if (!n)
			break;
		while (!started && at < n && g_raw[at] != LOGRING_MARK)
			at++;
		started |= at < n;
		out(g_raw + at, n - at);
	}
}

/* --- What it says ---------------------------------------------------------------------------- */

static const char *task_name(const struct tcb_s *tcb) {
#if CONFIG_TASK_NAME_SIZE > 0
	return tcb->name;
#else
	return "?";
#endif
}

static uint32_t stack_bottom(const struct tcb_s *tcb) {
	return (uint32_t)(uintptr_t)tcb->stack_base_ptr;
}

static uint32_t stack_top(const struct tcb_s *tcb) {
	return stack_bottom(tcb) + (uint32_t)tcb->adj_stack_size;
}

/* The registers a thread runs on or waits with. */
static const uint32_t *regs_of(const struct tcb_s *tcb) {
	static const uint32_t none[XCPTCONTEXT_REGS];

	return tcb == g.tcb ? g.regs : tcb->xcp.regs ? tcb->xcp.regs : none;
}

static bool in(uint32_t a, const void *from, const void *to) {
	return a >= (uint32_t)(uintptr_t)from && a < (uint32_t)(uintptr_t)to;
}

static bool is_code(uint32_t a) {
#if CRASH_EXIT
	if (in(a, _ssdram_text, _esdram_text))
		return true;
#endif
	return in(a, _stext, _etext) || in(a, _sramfunc, _eramfunc);
}

/* Whether a call stands before the address: ARM's BL, BLX; Thumb's (sieffs). */
static bool is_return(uint32_t a) {
	if (!is_code((a & ~1u) - 4))
		return false;
#if CRASH_EXIT
	if (a & 1) {
		const uint16_t *h = (const uint16_t *)(uintptr_t)(a & ~1u);
		return (h[-2] & 0xF800) == 0xF000 || (h[-1] & 0xFF80) == 0x4780;
	}
	if (a & 2)
		return false;
	uint32_t op = *(const uint32_t *)(uintptr_t)(a - 4);
	return (op & 0x0F000000) == 0x0B000000 || (op & 0xFE000000) == 0xFA000000 ||
	       (op & 0x0FFFFFF0) == 0x012FFF30;
#else
	return true; /* a RAM boot's code may be paged out */
#endif
}

/* The bounds of the stack sp is on; false: on none known. */
static bool stack_of(const struct tcb_s *tcb, uint32_t sp, uint32_t *bottom, uint32_t *top) {
	if (in(sp, g_intstackalloc, g_intstacktop)) {
		*bottom = (uint32_t)(uintptr_t)g_intstackalloc;
		*top = (uint32_t)(uintptr_t)g_intstacktop;
		return true;
	}
	*bottom = tcb ? stack_bottom(tcb) : 0;
	*top = tcb ? stack_top(tcb) : 0;
	return tcb && sp < *top && sp + 1024u >= *bottom;
}

static void put_calls(const struct tcb_s *tcb, uint32_t sp, unsigned max) {
	uint32_t bottom, top;
	unsigned n = 0;

	sp &= ~3u;
	if (!stack_of(tcb, sp, &bottom, &top))
		return;
	if (top - sp > CALLS_WORDS * 4)
		top = sp + CALLS_WORDS * 4;
	for (; sp < top && n < max; sp += 4) {
		uint32_t a = *(const volatile uint32_t *)(uintptr_t)sp;
		if (is_return(a))
			put("%s%08lx", n++ % 8 ? " " : n == 1 ? "calls: " : "\n       ", (unsigned long)a);
	}
	if (n)
		put("\n");
}

/* tcb is waiting for a lock: its holder. */
static pid_t holder_of(const struct tcb_s *tcb) {
	const sem_t *sem = tcb->waitobj;

	if (tcb->task_state != TSTATE_WAIT_SEM || !sem || !NXSEM_IS_MUTEX(sem) ||
	        !NXSEM_MACQUIRED(sem->val.mholder))
		return -1;
	return (pid_t)(sem->val.mholder & ~NXSEM_MBLOCKING_BIT);
}

static const char *state_of(const struct tcb_s *tcb, char *buf, size_t size) {
	pid_t holder = holder_of(tcb);

	switch (tcb->task_state) {
		case TSTATE_TASK_RUNNING: return "running";
		case TSTATE_TASK_PENDING:
		case TSTATE_TASK_READYTORUN: return "ready";
		case TSTATE_TASK_INACTIVE: return "inactive";
		case TSTATE_WAIT_SIG: return "sleep";
		case TSTATE_WAIT_SEM:
			if (holder >= 0)
				snprintf(buf, size, "lock:%d", (int)holder);
			else
				snprintf(buf, size, "sem");
			return buf;
		default:
			snprintf(buf, size, "wait%d", (int)tcb->task_state);
			return buf;
	}
}

static void put_wait(struct tcb_s *tcb) {
	char state[16];

	if (tcb->task_state == TSTATE_WAIT_SEM)
		put("%s waits for the %s at %08lx\n", task_name(tcb),
		        NXSEM_IS_MUTEX((const sem_t *)tcb->waitobj) ? "lock" : "semaphore",
		        (unsigned long)(uintptr_t)tcb->waitobj);
	else
		put("%s: %s\n", task_name(tcb), state_of(tcb, state, sizeof(state)));
	for (int i = 0; i < HOLDERS_MAX; i++) {
		pid_t pid = holder_of(tcb);
		struct tcb_s *holder = pid >= 0 ? nxsched_get_tcb(pid) : NULL;
		if (pid < 0)
			return;
		if (!holder) {
			put("held by pid %d, which is gone\n", (int)pid);
			return;
		}
		const uint32_t *r = regs_of(holder);
		put("held by %s pid %d, %s, pc %08lx lr %08lx sp %08lx\n", task_name(holder), (int)pid,
		        state_of(holder, state, sizeof(state)), (unsigned long)r[REG_PC],
		        (unsigned long)r[REG_LR], (unsigned long)r[REG_SP]);
		put_calls(holder, r[REG_SP], CALLS_MAX / 2);
		tcb = holder;
	}
}

static void put_watchdog(struct tcb_s *tcb, void *arg) {
	(void)arg;
	if (!strcmp(task_name(tcb), "watchdog"))
		put_wait(tcb);
}

static void put_thread(struct tcb_s *tcb, void *arg) {
	const uint32_t *r = regs_of(tcb);
	char state[16];
	size_t used = 0;

	(void)arg;
#ifdef CONFIG_STACK_COLORATION
	used = up_check_tcbstack(tcb, tcb->adj_stack_size);
#endif
	put("%4d %3d %-8s %08lx %08lx %08lx %5lu/%-5lu %s\n", (int)tcb->pid, tcb->sched_priority,
	        state_of(tcb, state, sizeof(state)), (unsigned long)r[REG_PC], (unsigned long)r[REG_LR],
	        (unsigned long)r[REG_SP], (unsigned long)used, (unsigned long)tcb->adj_stack_size,
	        task_name(tcb));
}

static void put_stack(void) {
	uint32_t sp = g.regs[REG_SP] & ~3u, bottom, top;

	if (!stack_of(g.tcb, sp, &bottom, &top)) {
		put("sp is on no stack of the thread's\n");
		return;
	}
	if (sp < bottom)
		put("sp is below the stack: an overflow\n");
	uint32_t words = (top - sp) / 4;
	if (words > STACK_WORDS)
		words = STACK_WORDS;
	put("stack %08lx-%08lx, %lu words from sp:", (unsigned long)bottom, (unsigned long)top,
	        (unsigned long)words);
	for (uint32_t i = 0; i < words; i++) {
		if (i % 8 == 0)
			put("\n%08lx:", (unsigned long)(sp + i * 4));
		put(" %08lx", (unsigned long)*(const volatile uint32_t *)(uintptr_t)(sp + i * 4));
	}
	put("\n");
}

static void put_head(void) {
	uint32_t mark = LOGRING_MARK;
	uint8_t stamp[LOGRING_STAMP];

	put("FW89 crash report\ntime: ");
	stamp[0] = (uint8_t)mark;
	for (int i = 0; i < 4; i++) {
		stamp[1 + i] = (uint8_t)(g_crash.up_ms >> (8 * i));
		stamp[5 + i] = (uint8_t)(g_crash.rt_s >> (8 * i));
	}
	out(stamp, sizeof(stamp));
	put("\nkind: %s\ntask: %s pid %ld%s\nwhere: %s\n", g.kind, g_crash.task, (long)g_crash.pid,
	        g.irq ? ", in an interrupt" : "", g_crash.where);
	put("pc %08lx lr %08lx sp %08lx cpsr %08lx\n", (unsigned long)g.regs[REG_PC],
	        (unsigned long)g.regs[REG_LR], (unsigned long)g.regs[REG_SP],
	        (unsigned long)g.regs[REG_CPSR]);
	for (int i = 0; i < 16; i += 4)
		put("r%-2d %08lx %08lx %08lx %08lx\n", i, (unsigned long)g.regs[i],
		        (unsigned long)g.regs[i + 1], (unsigned long)g.regs[i + 2],
		        (unsigned long)g.regs[i + 3]);
}

/* What dmesg.log doesn't have and "last lines" didn't show; the newest of it if not all fits. */
static void put_log(void) {
#if CRASH_EXIT
	uint32_t from = g.written, room = exitlog_crash_room(&g_exit);

	if ((int32_t)(g.last_from - from) <= 0 || room < 256)
		return;
	if (g.last_from - from > room - 64)
		from = g.last_from - (room - 64);
	put("\nnot in dmesg.log before them:\n");
	put_ring(from, g.last_from);
#endif
}

/* --- EXIT ------------------------------------------------------------------------------------ */

#if CRASH_EXIT
/* The image header (tools/fw89img/README.md): version, git id, flags. */
extern const uint8_t _fw89_header[];

static uint32_t header32(unsigned off) {
	const uint8_t *p = _fw89_header + off;
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint32_t platform_build_id(void) {
	return header32(0x4C);
}

void fw89_crash_info(const char *info[]) {
	static char version[24], git[24], built[24];
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	/* In the image's first block with ui/sdk/build.c's. */
	static const char date[] __attribute__((section(".fw89.build"))) = __DATE__;
	static const char time[] __attribute__((section(".fw89.build"))) = __TIME__;
	uint32_t v = header32(0x48), flags = _fw89_header[0x50];
	int month = 0;

	snprintf(version, sizeof(version), "FW89 %lu.%lu.%lu", (unsigned long)(v >> 24),
	        (unsigned long)((v >> 16) & 0xFF), (unsigned long)(v & 0xFFFF));
	snprintf(git, sizeof(git), "%08lx%s%s", (unsigned long)platform_build_id(),
	        flags & 1 ? "-dirty" : "", flags & 2 ? "-debug" : "");
	for (int i = 0; i < 12; i++)
		if (!strncmp(date, months + 3 * i, 3))
			month = i + 1;
	/* "Dec 15 2026" and "12:34:56" as the stock writes its build time: 20261215T123456 */
	snprintf(built, sizeof(built), "%.4s%02d%02dT%.2s%.2s%.2s", date + 7, month, atoi(date + 4), time,
	        time + 3, time + 6);
	info[0] = version;
	info[1] = git;
	info[2] = built;
	info[3] = EXITLOG_PROJECT;
	info[4] = fw89_board()->name;
}

static void open_exit(void) {
	const char *info[SIESEXIT_INFO_STRINGS];
	uint32_t bottom, top, words = 0, sp = g.regs[REG_SP] & ~3u, pos = g.last_from, lost;
	struct exitlog_fault f = {
	        .regs = g.regs,
	        .cpsr = g.regs[REG_CPSR],
	        .time = g_crash.rt_s,
	        .counter = g_crash.up_ms,
	        .task = g_crash.task,
	        .where = g_crash.where,
	        .pid = (uint16_t)g_crash.pid,
	};

	/* The fault's own message tells its kind. */
	if (!g.hang) {
		f.log = g_last;
		f.log_len = logring_read(fw89_logs_ring(NULL), &pos, g_last, sizeof(g_last), &lost);
	}
	if (!g.faults && stack_of(g.tcb, sp, &bottom, &top)) {
		words = (top - sp) / 4;
		f.stack = (const uint32_t *)(uintptr_t)sp;
		f.stack_words = words < 16 ? words : 16;
	}
	fw89_crash_info(info);
	exitlog_fault(&g_record, &f);
	exitlog_as_stock(&g_record, fw89_board()->exit_version);
#ifdef CONFIG_DEBUG_FEATURES
	if (fw89_crash_no_exit) {
		fw89_crash_no_exit = false;
		g_exit.step = "test";
		return;
	}
#endif
	g_exit.step = "flash";
	if (exitflash_open(&g_flash, true) == 0)
		exitlog_crash_begin(&g_exit, &g_flash.f, info, &g_record);
}

static void close_exit(void) {
	exitlog_crash_end(&g_exit);
	if (g_exit.seq)
		say("crash: report written to EXIT, seq %u, %lu bytes in %lu us (waited %lu us, %lu wdt "
		    "toggles, %lu programs)%s, stopped\n",
		        g_exit.seq, (unsigned long)g_exit.written, (unsigned long)g_flash.write_us,
		        (unsigned long)g_flash.wait_us, (unsigned long)g_flash.toggles,
		        (unsigned long)g_flash.programs, g_exit.cut ? ", cut" : "");
	if (!g_exit.seq || g_exit.err)
		say("crash: %s not written to EXIT: %s %d (flash: %s %s at 0x%08lx sr 0x%04x) after %lu "
		    "us, stopped\n",
		        g_exit.seq ? "the rest" : "report", g_exit.step, g_exit.err, g_flash.step,
		        g_flash.err ? hal_cfi_strerror(g_flash.err) : "ok", (unsigned long)g_flash.addr,
		        g_flash.sr, (unsigned long)g_flash.write_us);
}
#endif

/* --- Section by section ---------------------------------------------------------------------- */

static uint32_t crash_crc(void) {
	return logring_crc32(0, (const uint8_t *)&g_crash + 8, sizeof(g_crash) - 8);
}

static void seal(void) {
	g_crash.magic = CRASH_MAGIC;
	g_crash.crc = crash_crc();
}

bool fw89_crash_valid(void) {
	return g_crash.magic == CRASH_MAGIC && g_crash.len <= CRASH_TEXT && g_crash.crc == crash_crc();
}

static void section(void) {
	switch (g.at) {
		case FACTS:
			if (g.tcb) {
				g_crash.pid = g.tcb->pid;
				strlcpy(g_crash.task, task_name(g.tcb), sizeof(g_crash.task));
			}
			break;
#if CRASH_EXIT
		case OPEN:
			if (g.fatal)
				open_exit();
			break;
#endif
		case HEAD: put_head(); break;
		case STACK:
#if CRASH_EXIT && defined(CONFIG_DEBUG_FEATURES)
			if (fw89_crash_stack_faults)
				*(volatile uint32_t *)0xDEAD0000u = 1;
#endif
			put_stack();
			break;
		case CALLS: put_calls(g.tcb, g.regs[REG_SP], CALLS_MAX); break;
		case WAIT:
			if (g.starved)
				nxsched_foreach(put_watchdog, NULL);
			else if (g.hang && g.tcb)
				put_wait(g.tcb);
			break;
		case LAST:
			put("last lines:\n");
			put_ring(g.last_from, g_crash.mark);
			break;
		case THREADS:
			if (!g.fatal)
				break;
			put("\nthreads:\n pid pri state    pc       lr       sp       stack used  name\n");
			nxsched_foreach(put_thread, NULL);
			break;
		case LOG: put_log(); break;
		case DUMP:
			if (!g.fatal || fw89_logs_ring(NULL)->head == g_crash.mark)
				break;
			put("\ndump:\n");
			put_ring(g_crash.mark, fw89_logs_ring(NULL)->head);
			break;
		case END:
#if CRASH_EXIT
			close_exit();
#else
			say("crash: report kept in SRAM (no crash writer in a RAM boot), stopped\n");
#endif
			break;
		default: break;
	}
}

static void go_to(void *end) {
	for (; g.at < (uint8_t)(uintptr_t)end; g.at++)
		section();
}

static void go_on(void *arg) {
	const uint8_t at = g.at;

	(void)arg;
#if CRASH_EXIT
	if (g.writing) {
		g.writing = false;
		/* The place it faulted at may do so again: then without EXIT. */
		if (g.write_faults++ == 0)
			exitlog_crash_resume(&g_exit);
		else
			g_exit.err = SIESEXIT_ERR_IO;
	}
	if (!g_crash.fatal) {
		/* The assertion was to end only its thread, so the report isn't in EXIT. Now the phone
		 * stops: once more from there, and a second fault goes on behind its section. */
		g_crash.fatal = true;
		g_crash.len = 0;
		g.at = OPEN;
		hal_vibra_panic_off();
		hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_REPORT, 0, 0));
	}
	if (g.at < HEAD && !g_exit.seq) {
		g.at = OPEN;
		if (g.faults < 3)
			section();
	}
#endif
	put("\n[a fault in %s: %s]\n", g_sections[at], g_fault);
	g.at++;
	go_to((void *)STOPPED);
	hal_pmic_wdt_stop();
	for (;;)
		;
}

static void __attribute__((naked, noinline)) on_stack(void (*fn)(void *), void *arg, void *top) {
	__asm__ volatile("push {r4, lr}\n"
	                 "mov r4, sp\n"
	                 "mov sp, r2\n"
	                 "mov r3, r0\n"
	                 "mov r0, r1\n"
	                 "blx r3\n"
	                 "mov sp, r4\n"
	                 "pop {r4, pc}\n");
}

#define STACK_TOP (&g_stack[sizeof(g_stack) / sizeof(g_stack[0])])

static void mask_all(void) {
	uint32_t cpsr;

	__asm__ volatile("mrs %0, cpsr\n\torr %0, %0, #0xC0\n\tmsr cpsr_c, %0" : "=r"(cpsr) : : "memory");
}

static void start(struct tcb_s *tcb, const uint32_t *regs, const char *kind) {
	memset(&g, 0, sizeof(g));
	memset(&g_crash, 0, sizeof(g_crash));
#if CRASH_EXIT
	memset(&g_exit, 0, sizeof(g_exit));
#endif
	g.active = true;
	g.kind = kind;
	g.tcb = tcb;
	if (regs)
		memcpy(g.regs, regs, sizeof(g.regs));
	if (pmb887x_bad_sp)
		g.regs[REG_SP] = pmb887x_bad_sp;
	fw89_logs_stamps(&g_crash.up_ms, &g_crash.rt_s);
	g_crash.pc = g.regs[REG_PC];
	g_crash.mark = fw89_logs_ring(&g.written)->head;
	g.last_from = logring_tail(fw89_logs_ring(NULL), LAST_BYTES);
}

/* A fault while the report was made: from its stack's top on, never back. */
static void nested(const struct panic_notifier_s *p) {
	mask_all();
	hal_pmic_wdt_last_lease(LEASE_US);
	g_nx_initstate = OSINIT_PANIC;
	g.fatal = true;
	if (++g.faults > FAULTS_MAX || g.at >= STOPPED) {
		hal_pmic_wdt_stop();
		for (;;)
			;
	}
	const uint32_t *r = p->regs;
	snprintf(g_fault, sizeof(g_fault), "pc %08lx lr %08lx",
	        r ? (unsigned long)r[REG_PC] : 0ul, r ? (unsigned long)r[REG_LR] : 0ul);
	on_stack(go_on, NULL, STACK_TOP);
}

static int panic_cb(struct notifier_block *nb, unsigned long action, void *data) {
	const struct panic_notifier_s *p = data;
	(void)nb;

	if (action == PANIC_KERNEL_FINAL) {
		mask_all();
		on_stack(go_to, (void *)STOPPED, STACK_TOP);
		seal();
#if CRASH_EXIT
		hal_pmic_crash_beep(true);
#endif
		hal_pmic_wdt_stop();
		return 0;
	}
	if (g.active) {
		nested(p);
		return 0;
	}
	irqstate_t flags = up_irq_save();
	const bool fatal = action == PANIC_KERNEL;
	if (fatal) {
		mask_all();
		hal_pmic_wdt_last_lease(LEASE_US);
		hal_vibra_panic_off();
	}
	if (fatal)
		hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_REPORT, 0, 0));
	struct tcb_s *over = fatal ? pmb887x_overflowed : NULL;
	start(over ? over : p->rtcb, over && over->xcp.regs ? over->xcp.regs : p->regs,
	        fatal ? "panic (the phone stopped)" : "assertion in a thread");
	g.fatal = fatal;
	g_crash.fatal = fatal;
	/* Not up_interrupt_context(): NuttX's fault handlers count as one. */
	g.irq = in(g.regs[REG_SP], g_intstackalloc, g_intstacktop + 1);
	snprintf(g_crash.where, sizeof(g_crash.where), "%s:%d %s", p->filename ? p->filename : "?", p->linenum,
	        p->msg ? p->msg : "");
	if (over)
		strlcpy(g_crash.where, "stack overflow", sizeof(g_crash.where));
	fw89_logs_crashed(!fatal);
	on_stack(go_to, (void *)DUMP, STACK_TOP);
	if (!fatal) {
		g.active = false;
		seal();
		up_irq_restore(flags);
	}
	return 0;
}

void fw89_crash_add_dump(void) {
	irqstate_t flags = up_irq_save();

	/* Its bytes end where a report's text does; nothing else writes g_crash now. */
	g.at = DUMP;
	put("\ndump:\n");
	put_ring(g_crash.mark, fw89_logs_ring(NULL)->head);
	seal();
	up_irq_restore(flags);
}

#if CRASH_EXIT
void platform_hang_report(enum platform_hang how, const char *what, int tid, const uint32_t *regs) {
	static const char *const kinds[] = {
	        [PLATFORM_HANG_CLIENT] = "hang (a thread stopped answering)",
	        [PLATFORM_HANG_STARVED] = "hang (the watchdog thread did not run)",
	        [PLATFORM_HANG_MASKED] = "hang (interrupts masked)",
	};
	static bool tried;
	struct tcb_s *tcb = tid >= 0 ? nxsched_get_tcb(tid) : nxsched_self();
	irqstate_t flags = up_irq_save();

	if (tried || g.active) {
		up_irq_restore(flags);
		return;
	}
	tried = true;
	mask_all();
	hal_pmic_wdt_last_lease(LEASE_US);
	hal_vibra_panic_off();
	const int stopped = fw89_crash_stop();
	fw89_logs_crashed(false);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_REPORT, 0, 0));
	start(tcb, regs ? regs : tcb ? tcb->xcp.regs : NULL, kinds[how]);
	g.fatal = g.hang = true;
	g_crash.fatal = true;
	g.starved = how != PLATFORM_HANG_CLIENT;
	strlcpy(g_crash.where, what, sizeof(g_crash.where));
	on_stack(go_to, (void *)HEAD, STACK_TOP);
	if (!g_exit.seq) {
		/* No EXIT: the log's last words may still reach /data. */
		g.active = false;
		hal_pmic_wdt_stop();
		fw89_crash_stop_again();
		up_irq_restore(flags);
		return;
	}
	g_nx_initstate = OSINIT_PANIC;
	syslog_flush();
	say("wdt: %s, switching off\n", what);
	if (stopped >= 0) {
		char text[48];
		fw89_crash_stop_text(text, sizeof(text), stopped);
		say("%s\n", text);
	}
	on_stack(go_to, (void *)STOPPED, STACK_TOP);
	hal_pmic_wdt_stop();
	for (;;)
		;
}
#endif

#if CRASH_EXIT && defined(CONFIG_DEBUG_FEATURES)
#ifndef CONFIG_PMB887X_SGOLD_FULL
int platform_hang_test(const char *way) {
	return fw89_hang_test(way);
}
#elif !defined(CONFIG_FW89_RAMBOOT)
/* Of fw89_hang_test.c's ways only the one that touches no charge gate, lock or flash. */
int platform_hang_test(const char *way) {
	if (strcmp(way, "sleep"))
		return -ENOSYS;
	hal_sccu_sleep_stick();
	return 0;
}
#endif
#endif

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb};

void fw89_crash_initialize(void) {
	panic_notifier_chain_register(&g_panic_nb);
}
