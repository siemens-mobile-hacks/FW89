/* SPDX-License-Identifier: MIT */
/*
 * /data/logs (doc/decisions.md D101): the system log's RAM ring, its writer thread, and the crash
 * report kept in SRAM across the restart that follows a panic.
 *
 * The ring is filled from every console path (platform_log_feed) with interrupts off for the
 * copy only: no lock that can sleep, usable from interrupts, before the OS runs and in a panic.
 * The writer appends to dmesg.log every 30 s when there is something, at once when 4 KiB wait,
 * and on platform_log_flush() (powerd's switch-off and restart). Nothing is written until /data
 * is a mounted sieffs; until then the ring keeps the lines (the oldest are lost past 16 KiB).
 *
 * The crash report: a panic notifier copies the registers, the stack near sp, the ring's last
 * 2 KiB and then NuttX's dump (up to 6 KiB) into .sram_noinit with a CRC. A fatal panic still
 * stops the phone (D83) and the PMIC switches it off, so that copy is lost with the power; it is
 * the input for a flash crash writer (D101, open). An assertion that only ends its task leaves
 * this kernel thread running, which saves the report as crash-<n>.log within a second.
 */
#include <nuttx/config.h>

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kthread.h>
#include <nuttx/mutex.h>
#include <nuttx/panic_notifier.h>
#include <nuttx/sched.h>
#include <nuttx/signal.h>

#include <platform/logring.h>
#include <platform/logs.h>

#include "fw89_logs.h"

#define DMESG        PLATFORM_LOG_DIR "/dmesg.log"
#define DMESG_OLD    PLATFORM_LOG_DIR "/dmesg.old.log"
#define DMESG_MAX    (128 * 1024L)
#define RING_SIZE    (16 * 1024u)
#define BATCH_BYTES  4096u
#define BATCH_MS     30000u
#define POLL_MS      1000u
#define CRASH_KEEP   4u
#define CRASH_BEFORE 2048u /* ring bytes before the panic */
#define CRASH_DUMP   6144u /* and from it: NuttX's dump */
#define CRASH_STACK  128u  /* words from sp */
#define UNLOGGED_MAX 4

#define CRASH_MAGIC 0x48535243u /* "CRSH" */
/* fs/sieffs (NuttX patch 0005) reports this f_type; it keeps the define private. */
#define DATA_FS_MAGIC 0x53494546u

struct crash_record {
	uint32_t magic;
	uint32_t crc; /* of everything after it */
	uint32_t up_ms, rt_s;
	uint8_t fatal;
	int32_t pid;
	char task[32];
	char where[96];
	uint32_t regs[XCPTCONTEXT_REGS];
	uint32_t stack_base, stack_top, sp;
	uint32_t stack_words;
	uint32_t stack[CRASH_STACK];
	uint32_t mark; /* the ring's head at the panic */
	uint32_t before_len, dump_len;
	uint8_t before[CRASH_BEFORE];
	uint8_t dump[CRASH_DUMP];
};

static struct crash_record g_crash __attribute__((section(".sram_noinit"), aligned(4)));

static uint8_t g_ring_buf[RING_SIZE];
static struct logring g_ring = {.buf = g_ring_buf, .size = RING_SIZE};
static volatile uint32_t g_pos;           /* the writer's position in the ring */
static volatile uint32_t g_pending_since; /* uptime ms of the oldest line not yet written */
static volatile pid_t g_unlogged[UNLOGGED_MAX];
static mutex_t g_lock = NXMUTEX_INITIALIZER;
static bool g_started, g_dir_ok, g_failed_said;
static struct logfmt g_fmt;
static uint8_t g_raw[1024];
static char g_text[2048];

static void stamps(uint32_t *up_ms, uint32_t *rt_s) {
	struct timespec ts;

	nxclock_gettime(CLOCK_MONOTONIC, &ts);
	*up_ms = (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
	nxclock_gettime(CLOCK_REALTIME, &ts);
	*rt_s = (uint32_t)ts.tv_sec;
}

void platform_log_feed(const char *buf, size_t len) {
	uint32_t up_ms, rt_s;

	if (!len)
		return;
	stamps(&up_ms, &rt_s);
	irqstate_t flags = up_irq_save();
	if (g_ring.head == g_pos)
		g_pending_since = up_ms;
	logring_put(&g_ring, buf, len, up_ms, rt_s);
	up_irq_restore(flags);
}

void platform_log_feed_stdio(const char *buf, size_t len) {
	if (!up_interrupt_context()) {
		pid_t self = nxsched_gettid();
		for (int i = 0; i < UNLOGGED_MAX; i++)
			if (g_unlogged[i] == self)
				return;
	}
	platform_log_feed(buf, len);
}

void platform_log_unlogged(void) {
	pid_t self = nxsched_gettid();
	irqstate_t flags = up_irq_save();

	for (int i = 0; i < UNLOGGED_MAX; i++) {
		if (g_unlogged[i] == self || g_unlogged[i] == 0) {
			g_unlogged[i] = self;
			break;
		}
	}
	up_irq_restore(flags);
}

int platform_log_dir(void) {
	struct statfs sf;
	struct stat st;

	/* Never mkdir on the pseudo file system: an unmounted /data would get a node in the way of
	   its next mount. */
	if (statfs("/data", &sf) < 0)
		return -errno;
	if (sf.f_type != DATA_FS_MAGIC)
		return -ENODEV;
	if (stat(PLATFORM_LOG_DIR, &st) == 0)
		return S_ISDIR(st.st_mode) ? 0 : -ENOTDIR;
	if (mkdir(PLATFORM_LOG_DIR, 0777) < 0 && errno != EEXIST)
		return -errno;
	return 0;
}

/* --- The writer ------------------------------------------------------------------------------ */

static uint32_t uptime_ms(void) {
	uint32_t up_ms, rt_s;
	stamps(&up_ms, &rt_s);
	return up_ms;
}

static int write_all(int fd, const void *buf, size_t n) {
	const char *p = buf;

	while (n) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static int open_dmesg(void) {
	struct stat st;

	if (!g_dir_ok) {
		int ret = platform_log_dir();
		if (ret < 0)
			return ret;
		g_dir_ok = true;
	}
	if (stat(DMESG, &st) == 0 && st.st_size >= DMESG_MAX) {
		unlink(DMESG_OLD);
		rename(DMESG, DMESG_OLD);
	}
	int fd = open(DMESG, O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0) {
		g_dir_ok = false;
		return -errno;
	}
	return fd;
}

/* With g_lock held. */
static int flush_locked(void) {
	if (g_ring.head == g_pos)
		return 0;
	int fd = open_dmesg();
	if (fd < 0)
		return fd;
	int ret = 0;
	for (;;) {
		uint32_t pos = g_pos, lost;
		irqstate_t flags = up_irq_save();
		size_t n = logring_read(&g_ring, &pos, g_raw, sizeof(g_raw), &lost);
		up_irq_restore(flags);
		if (lost) {
			int m = snprintf(
			        g_text, sizeof(g_text), "[logs: %lu bytes lost]\n", (unsigned long)lost);
			ret = write_all(fd, g_text, (size_t)m);
			logfmt_resync(&g_fmt);
		}
		if (!n || ret < 0)
			break;
		for (size_t off = 0; off < n && ret == 0;) {
			size_t used;
			size_t t = logfmt_run(&g_fmt, g_raw + off, n - off, g_text, sizeof(g_text), &used);
			off += used;
			ret = write_all(fd, g_text, t);
		}
		if (ret < 0)
			break;
		g_pos = pos;
	}
	if (close(fd) < 0 && ret == 0)
		ret = -errno;
	return ret;
}

int platform_log_flush(void) {
	if (!g_started || up_interrupt_context())
		return -EAGAIN;
	nxmutex_lock(&g_lock);
	int ret = flush_locked();
	nxmutex_unlock(&g_lock);
	return ret;
}

/* --- Crash reports ------------------------------------------------------------------------- */

static uint32_t crash_crc(void) {
	return logring_crc32(0, (const uint8_t *)&g_crash + 8, sizeof(g_crash) - 8);
}


static void crash_dump(void) {
	uint32_t pos = g_crash.mark, lost;
	g_crash.dump_len = (uint32_t)logring_read(&g_ring, &pos, g_crash.dump, CRASH_DUMP, &lost);
}

static void crash_seal(void) {
	g_crash.magic = CRASH_MAGIC;
	g_crash.crc = crash_crc();
}

static void crash_fill(const struct panic_notifier_s *p, bool fatal) {
	struct tcb_s *tcb = p->rtcb;

	memset(&g_crash, 0, sizeof(g_crash));
	stamps(&g_crash.up_ms, &g_crash.rt_s);
	g_crash.fatal = fatal;
	if (tcb) {
		g_crash.pid = tcb->pid;
#if CONFIG_TASK_NAME_SIZE > 0
		strlcpy(g_crash.task, tcb->name, sizeof(g_crash.task));
#endif
		g_crash.stack_base = (uint32_t)(uintptr_t)tcb->stack_base_ptr;
		g_crash.stack_top = g_crash.stack_base + (uint32_t)tcb->adj_stack_size;
	}
	snprintf(g_crash.where, sizeof(g_crash.where), "%s:%d %s", p->filename ? p->filename : "?",
	        p->linenum, p->msg ? p->msg : "");
	if (p->regs) {
		memcpy(g_crash.regs, p->regs, sizeof(g_crash.regs));
		g_crash.sp = g_crash.regs[REG_SP];
	}
	if (g_crash.sp >= g_crash.stack_base && g_crash.sp < g_crash.stack_top) {
		uint32_t words = (g_crash.stack_top - (g_crash.sp & ~3u)) / 4u;
		g_crash.stack_words = words < CRASH_STACK ? words : CRASH_STACK;
		memcpy(g_crash.stack, (const void *)(uintptr_t)(g_crash.sp & ~3u),
		        g_crash.stack_words * 4u);
	}
	uint32_t pos = g_ring.head - CRASH_BEFORE, lost;
	g_crash.mark = g_ring.head;
	g_crash.before_len = (uint32_t)logring_read(&g_ring, &pos, g_crash.before, CRASH_BEFORE, &lost);
	crash_seal();
}

static int panic_cb(struct notifier_block *nb, unsigned long action, void *data) {
	const struct panic_notifier_s *p = data;
	(void)nb;

	if (action != PANIC_KERNEL_FINAL) {
		crash_fill(p, action == PANIC_KERNEL);
		return 0;
	}
	crash_dump();
	crash_seal();
	/* No restart (D101, owner 2026-12-15): the phone stops as D83 says and the PMIC switches it
	   off, so this report is lost with the power. It is kept for a flash crash writer. */
	syslog(LOG_EMERG, "crash: report kept in SRAM, stopped\n");
	return 0;
}

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb};

static void put_text(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put_text(int fd, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(g_text, sizeof(g_text), fmt, ap);
	va_end(ap);
	if (n > 0)
		write_all(fd, g_text, (size_t)n < sizeof(g_text) ? (size_t)n : sizeof(g_text) - 1);
}

/* The next crash-<n>.log, removing all but the newest CRASH_KEEP - 1 others. */
static unsigned crash_number(void) {
	unsigned max = 0;
	DIR *d = opendir(PLATFORM_LOG_DIR);

	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) != NULL) {
			unsigned n;
			char end;
			if (sscanf(e->d_name, "crash-%u.lo%c", &n, &end) == 2 && end == 'g' && n > max)
				max = n;
		}
		closedir(d);
	}
	for (unsigned n = max >= CRASH_KEEP ? max - CRASH_KEEP + 1 : 1; n + CRASH_KEEP <= max + 1;
	        n++) {
		char path[48];
		snprintf(path, sizeof(path), PLATFORM_LOG_DIR "/crash-%u.log", n);
		unlink(path);
	}
	return max + 1;
}

static void put_ring(int fd, const uint8_t *raw, uint32_t n) {
	struct logfmt f;

	logfmt_resync(&f);
	for (size_t off = 0; off < n;) {
		size_t used;
		size_t t = logfmt_run(&f, raw + off, n - off, g_text, sizeof(g_text), &used);
		off += used;
		write_all(fd, g_text, t);
	}
}

/* With g_lock held and the directory there. */
static void crash_write(void) {
	char path[48], stamp[LOGFMT_STAMP_MAX];
	unsigned n = crash_number();
	const struct crash_record *c = &g_crash;

	snprintf(path, sizeof(path), PLATFORM_LOG_DIR "/crash-%u.log", n);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		syslog(LOG_ERR, "logs: %s failed %d\n", path, -errno);
		return;
	}
	stamp[logfmt_stamp(c->up_ms, c->rt_s, stamp) - 1] = '\0';
	put_text(fd, "FW89 crash report\ntime: %s\nkind: %s\ntask: %s pid %ld\nwhere: %s\n", stamp,
	        c->fatal ? "panic (restarted)" : "assertion in a thread", c->task, (long)c->pid,
	        c->where);
	put_text(fd, "pc %08lx lr %08lx sp %08lx cpsr %08lx\n", (unsigned long)c->regs[REG_PC],
	        (unsigned long)c->regs[REG_LR], (unsigned long)c->regs[REG_SP],
	        (unsigned long)c->regs[REG_CPSR]);
	for (int i = 0; i < 16; i += 4)
		put_text(fd, "r%-2d %08lx %08lx %08lx %08lx\n", i, (unsigned long)c->regs[i],
		        (unsigned long)c->regs[i + 1], (unsigned long)c->regs[i + 2],
		        (unsigned long)c->regs[i + 3]);
	put_text(fd, "stack %08lx-%08lx, %lu words from sp:\n", (unsigned long)c->stack_base,
	        (unsigned long)c->stack_top, (unsigned long)c->stack_words);
	for (uint32_t i = 0; i < c->stack_words; i += 8) {
		char line[100];
		int m = snprintf(line, sizeof(line), "%08lx:", (unsigned long)((c->sp & ~3u) + i * 4));
		for (uint32_t k = i; k < i + 8 && k < c->stack_words; k++)
			m += snprintf(line + m, sizeof(line) - m, " %08lx", (unsigned long)c->stack[k]);
		put_text(fd, "%s\n", line);
	}
	put_text(fd, "last lines:\n");
	put_ring(fd, c->before, c->before_len);
	put_text(fd, "\ndump:\n");
	put_ring(fd, c->dump, c->dump_len);
	close(fd);
	syslog(LOG_WARNING, "logs: crash report %s: %s pc %08lx %s\n", path, c->task,
	        (unsigned long)c->regs[REG_PC], c->where);
}

static void crash_check(void) {
	if (g_crash.magic != CRASH_MAGIC)
		return;
	if (g_crash.crc != crash_crc() || g_crash.before_len > CRASH_BEFORE ||
	        g_crash.dump_len > CRASH_DUMP || g_crash.stack_words > CRASH_STACK) {
		g_crash.magic = 0;
		syslog(LOG_WARNING, "logs: a crash report in SRAM failed its check, dropped\n");
		return;
	}
	if (!g_dir_ok) {
		if (platform_log_dir() < 0)
			return;
		g_dir_ok = true;
	}
	/* An assertion that only ended its thread: the dump followed in this run's ring. */
	if (!g_crash.fatal && !g_crash.dump_len) {
		irqstate_t flags = up_irq_save();
		crash_dump();
		up_irq_restore(flags);
	}
	crash_write();
	g_crash.magic = 0;
}

static int writer(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	for (;;) {
		nxmutex_lock(&g_lock);
		crash_check();
		uint32_t now = uptime_ms();
		uint32_t pending = g_ring.head - g_pos;
		if (pending && (pending >= BATCH_BYTES || now - g_pending_since >= BATCH_MS)) {
			int ret = flush_locked();
			if (ret < 0 && ret != -ENODEV && !g_failed_said)
				syslog(LOG_ERR, "logs: " DMESG " failed %d\n", ret);
			g_failed_said = ret < 0;
		}
		nxmutex_unlock(&g_lock);
		nxsig_usleep(POLL_MS * 1000u);
	}
	return 0;
}

void fw89_logs_initialize(void) {
	logfmt_resync(&g_fmt);
	panic_notifier_chain_register(&g_panic_nb);
	int ret = kthread_create("logs", 60, 8192, writer, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "logs: thread failed %d\n", ret);
		return;
	}
	g_started = true;
}
