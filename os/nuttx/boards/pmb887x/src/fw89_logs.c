/* SPDX-License-Identifier: MIT */
/*
 * /data/fw89var/logs (doc/decisions.md D101, D113): the system log's RAM ring, its writer thread,
 * and the crash report kept in SRAM across the restart that follows a panic. Every flash and RAM
 * image with /data, the SGOLD ones included.
 *
 * The ring is filled from every console path (platform_log_feed) with interrupts off for the
 * copy only: no lock that can sleep, usable from interrupts, before the OS runs and in a panic.
 * The writer appends to dmesg.log every 30 s when there is something, at once when 4 KiB wait
 * (while media holds it, platform_log_quiet(), only once 12 KiB wait),
 * and on platform_log_flush() (powerd's switch-off and restart). Nothing is written until /data
 * is a mounted sieffs; until then the ring keeps the lines (the oldest are lost past 16 KiB).
 *
 * The crash report: a panic notifier copies the registers, the stack near sp, the ring's last
 * 2 KiB and then NuttX's dump (up to 6 KiB) into .sram_noinit with a CRC. A fatal panic still
 * stops the phone (D83) and the PMIC switches it off; a flash image first writes an exit record and
 * the report into the stock's EXIT log (platform/exitlog.h, siesexit), and this thread copies it to
 * crash-<n>.log at the next start and marks it checked, as the stock does; it also logs the last
 * turn-off there. The SGOLD flash images write the same records into the crash log sector their
 * storage arms (D117, doc/hw/sgold-flash.md), without the turn-off record (no turn-off reason
 * read on SGOLD yet) or the crash beep. A RAM boot has no crash writer. An assertion that only
 * ends its task leaves this kernel thread running, which saves the report within a second.
 */
#include <nuttx/config.h>

/* The crash writer and the turn-off record in the EXIT log: every flash image. */
#if !defined(CONFIG_FW89_RAMBOOT)
#define LOGS_EXIT 1
#else
#define LOGS_EXIT 0
#endif
#if LOGS_EXIT && defined(CONFIG_PMB887X_SGOLD_FULL)
#define LOGS_SGOLD 1
#else
#define LOGS_SGOLD 0
#endif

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
#include <nuttx/semaphore.h>
#include <nuttx/signal.h>

#include <platform/logring.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/rtc.h>
#if LOGS_EXIT
#include <board.h>
#include <hal/cfi.h>
#include <platform/exitlog.h>
#if !LOGS_SGOLD
#include <hal/pmic.h>
#include <platform/pmic.h>
#endif
#endif

#include "fw89_data.h"
#include "fw89_logs.h"
#if LOGS_SGOLD
#include "fw89_sgold_storage.h"
#endif

#define DMESG_NAME   "/dmesg.log"
#define DMESG_OLD    "/dmesg.old.log"
#define OFF_FILE     PLATFORM_LOG_DIR "/off"
#define DMESG_MAX    (128 * 1024L)
#define RING_SIZE    (16 * 1024u)
#define BATCH_BYTES  4096u
#define BATCH_MS     30000u
#define POLL_MS      1000u
#define KEYS_MS      3000u /* no write so soon after a key: on a full /data it holds up the UI for seconds */
#define CRASH_KEEP   4u
#define CRASH_BEFORE 2048u /* ring bytes before the panic */
#define CRASH_DUMP   6144u /* and from it: NuttX's dump */
#define CRASH_STACK  128u  /* words from sp */
#define CRASH_TRIES  3u
#define TAIL_BYTES   2048 /* of the last run's log: from its "powerd: sync" on, and more */
#define CRASH_SETTLE 500u  /* ms for the dump of a thread that asserted */
#define UNLOGGED_MAX 4
#define LAST_WORDS_PRIO 219 /* above powerd, below the watchdog */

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
static volatile bool g_last_words;        /* platform_log_last_words(): no waiting for a batch */
static pid_t g_writer;
static volatile uint32_t g_key_ms;        /* uptime of the last key, 0: none yet */
static volatile int g_quiet;              /* platform_log_quiet() holds */
static volatile pid_t g_unlogged[UNLOGGED_MAX];
static mutex_t g_lock = NXMUTEX_INITIALIZER;
#if LOGS_EXIT
static mutex_t g_exit_lock = NXMUTEX_INITIALIZER; /* the start's work on EXIT, which can erase it, and its readers */
#endif
/* Posted by the feed when the writer has something new to decide: the first line pending (its
   batch deadline starts), a batch's worth, or a held ring nearly full; when a hold ends; and by
   an assertion in a thread, for its report. */
static sem_t g_wake = SEM_INITIALIZER(0);
static bool g_started, g_dir_ok, g_failed_said;
static bool g_tail_read;          /* last_run() has looked */
static bool g_switch_read;        /* OFF_FILE looked for, /data being mounted */
static volatile bool g_off;       /* platform_log_set() */
static volatile bool g_crash_feed; /* off, but a crash's dump goes through the ring */
static unsigned g_crash_tries;    /* failed writes of the report in g_crash */
static int g_put_err;             /* of put_text() and put_ring() since crash_write() cleared it */
/* Where dmesg.log went last: none yet, /data, or the card while /data is not mounted. */
static enum { TO_NONE, TO_DATA, TO_CARD } g_target;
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

	if (!len || (g_off && !g_crash_feed))
		return;
	stamps(&up_ms, &rt_s);
	irqstate_t flags = up_irq_save();
	uint32_t was = g_ring.head - g_pos;
	if (was == 0)
		g_pending_since = up_ms;
	logring_put(&g_ring, buf, len, up_ms, rt_s);
	uint32_t now = g_ring.head - g_pos;
	bool wake = was == 0 || (was < BATCH_BYTES && now >= BATCH_BYTES) ||
	            (was < RING_SIZE - BATCH_BYTES && now >= RING_SIZE - BATCH_BYTES);
	int value = 1;
	if (wake && g_started && nxsem_get_value(&g_wake, &value) == 0 && value <= 0)
		nxsem_post(&g_wake);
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
	if (sf.f_fsid.val[1])
		return -EROFS;
	if (stat(PLATFORM_LOG_DIR, &st) == 0)
		return S_ISDIR(st.st_mode) ? 0 : -ENOTDIR;
	if ((mkdir(FW89_VAR, 0777) < 0 && errno != EEXIST) ||
	    (mkdir(PLATFORM_LOG_DIR, 0777) < 0 && errno != EEXIST))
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

/* The card, when it is mounted (not the pseudo file system's /card), with FW89_CARD_LOGS. */
static int card_log_dir(void) {
	struct statfs root, card;
	struct stat st;

	if (statfs("/", &root) < 0 || statfs("/card", &card) < 0 || card.f_type == root.f_type)
		return -ENODEV;
	if (stat(FW89_CARD_LOGS, &st) == 0)
		return S_ISDIR(st.st_mode) ? 0 : -ENOTDIR;
	if ((mkdir(FW89_CARD_VAR, 0777) < 0 && errno != EEXIST) ||
	    (mkdir(FW89_CARD_LOGS, 0777) < 0 && errno != EEXIST))
		return -errno;
	return 0;
}

/* Once a start, before its first line is written: says so when the log of the run before ends
   without a switch-off. A crash that can't reach EXIT, the watchdog and a lost battery leave
   nothing else. */
static void last_run(const char *path) {
	int fd = open(path, O_RDONLY);
	uint32_t up_ms;

	if (fd < 0)
		return;
	if (lseek(fd, -TAIL_BYTES, SEEK_END) < 0)
		lseek(fd, 0, SEEK_SET);
	ssize_t n = read(fd, g_text, sizeof(g_text));
	close(fd);
	if (n > 0 && logtail_read(g_text, (size_t)n, &up_ms) == LOGTAIL_CUT)
		syslog(LOG_WARNING,
		        "logs: the last run ended without a switch-off, its last line is from up=%lu.%03lu "
		        "and up to %lu s after it are lost\n",
		        (unsigned long)(up_ms / 1000), (unsigned long)(up_ms % 1000),
		        (unsigned long)(BATCH_MS / 1000));
}

/* dmesg.log on /data, or on the card while /data is not a mounted sieffs (D113's amendment):
   asked at every append, so the log goes back to /data as soon as it mounts. */
static int open_dmesg(void) {
	char path[48], old[48];
	struct stat st;
	const char *dir = PLATFORM_LOG_DIR;
	int ret = platform_log_dir();

	g_dir_ok = ret == 0;
	if (ret < 0) {
		if (card_log_dir() < 0)
			return ret;
		dir = FW89_CARD_LOGS;
	}
	int target = ret < 0 ? TO_CARD : TO_DATA;
	if (target != g_target) {
		if (target == TO_CARD)
			syslog(LOG_WARNING, "logs: /data is %s: dmesg.log goes to " FW89_CARD_LOGS "\n",
			        ret == -EROFS ? "read-only" : "not mounted");
		else if (g_target == TO_CARD)
			syslog(LOG_INFO, "logs: /data mounted: dmesg.log back in " PLATFORM_LOG_DIR
			        " (the lines before are in " FW89_CARD_LOGS ")\n");
		g_target = target;
	}
	snprintf(path, sizeof(path), "%s" DMESG_NAME, dir);
	if (target == TO_DATA && !g_tail_read) {
		g_tail_read = true;
		last_run(path);
	}
	if (stat(path, &st) == 0 && st.st_size >= DMESG_MAX) {
		snprintf(old, sizeof(old), "%s" DMESG_OLD, dir);
		unlink(old);
		rename(path, old);
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
	return fd < 0 ? -errno : fd;
}

static void drop_pending(void) {
	irqstate_t flags = up_irq_save();
	g_pos = g_ring.head;
	up_irq_restore(flags);
}

/* Before anything is written: whether the log was switched off. */
static void read_switch(void) {
	struct stat st;

	if (g_switch_read)
		return;
	int dir = platform_log_dir();
	if (dir < 0 && dir != -EROFS)
		return;
	g_switch_read = true;
	if (stat(OFF_FILE, &st) == 0)
		g_off = true;
}

/* With g_lock held. */
static int flush_locked(void) {
	read_switch();
	if (g_off)
		drop_pending();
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

int platform_log_text(void (*emit)(const char *text, size_t n, void *ctx), void *ctx) {
	uint8_t *raw = malloc(RING_SIZE);
	char *text = malloc(sizeof(g_text));
	struct logfmt fmt;
	int total = 0;

	if (!raw || !text) {
		free(raw);
		free(text);
		return -ENOMEM;
	}
	irqstate_t flags = up_irq_save();
	uint32_t pos = g_ring.head - (g_ring.head < RING_SIZE ? g_ring.head : RING_SIZE), lost;
	size_t n = logring_read(&g_ring, &pos, raw, RING_SIZE, &lost);
	up_irq_restore(flags);
	logfmt_resync(&fmt);
	for (size_t off = 0; off < n;) {
		size_t used;
		size_t t = logfmt_run(&fmt, raw + off, n - off, text, sizeof(g_text), &used);
		if (t) {
			emit(text, t, ctx);
			total += (int)t;
		}
		if (!used)
			break;
		off += used;
	}
	free(raw);
	free(text);
	return total;
}

bool platform_log_enabled(void) {
	read_switch();
	return !g_off;
}

int platform_log_set(bool on) {
	int ret = platform_log_dir();

	if (ret < 0)
		return ret;
	nxmutex_lock(&g_lock);
	g_switch_read = true;
	if (on) {
		if (unlink(OFF_FILE) < 0 && errno != ENOENT)
			ret = -errno;
	} else {
		int fd = open(OFF_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
		if (fd < 0 || close(fd) < 0)
			ret = -errno;
	}
	if (ret == 0 && on == g_off) {
		if (!on) {
			syslog(LOG_INFO, "logs: switched off\n");
			flush_locked();
		}
		g_off = !on;
		if (on)
			syslog(LOG_INFO, "logs: switched on\n");
	}
	nxmutex_unlock(&g_lock);
	return ret;
}

static void crash_check(void);

int platform_log_flush(void) {
	if (!g_started || up_interrupt_context())
		return -EAGAIN;
	nxmutex_lock(&g_lock);
	crash_check();
	int ret = flush_locked();
	nxmutex_unlock(&g_lock);
	return ret;
}

/* --- Crash reports ------------------------------------------------------------------------- */

static uint32_t crash_crc(const struct crash_record *c) {
	return logring_crc32(0, (const uint8_t *)c + 8, sizeof(*c) - 8);
}

static bool crash_valid(const struct crash_record *c) {
	return c->magic == CRASH_MAGIC && c->crc == crash_crc(c) && c->before_len <= CRASH_BEFORE &&
	       c->dump_len <= CRASH_DUMP && c->stack_words <= CRASH_STACK;
}


static void crash_dump(void) {
	uint32_t pos = g_crash.mark, lost;
	g_crash.dump_len = (uint32_t)logring_read(&g_ring, &pos, g_crash.dump, CRASH_DUMP, &lost);
}

static void crash_seal(void) {
	g_crash.magic = CRASH_MAGIC;
	g_crash.crc = crash_crc(&g_crash);
}

static void crash_fill(const struct panic_notifier_s *p, bool fatal) {
	struct tcb_s *tcb = p->rtcb;

	g_crash_feed = true;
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
	uint32_t pos = logring_tail(&g_ring, CRASH_BEFORE), lost;
	g_crash.mark = g_ring.head;
	g_crash.before_len = (uint32_t)logring_read(&g_ring, &pos, g_crash.before, CRASH_BEFORE, &lost);
	crash_seal();
	g_crash_tries = 0;
}

#if LOGS_EXIT
/* --- EXIT (platform/exitlog.h) --------------------------------------------------------------- */

/* The image header (tools/fw89img/README.md): version, git id, flags. */
extern const uint8_t _fw89_header[];

static uint32_t header32(unsigned off) {
	const uint8_t *p = _fw89_header + off;
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* FW89's firmware info (exitlog.h): version, git id, build time, project, board. */
static void exit_info(const char *info[SIESEXIT_INFO_STRINGS]) {
	static char version[24], git[24], built[24];
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	/* In the image's first block with ui/sdk/build.c's. */
	static const char date[] __attribute__((section(".fw89.build"))) = __DATE__;
	static const char time[] __attribute__((section(".fw89.build"))) = __TIME__;
	uint32_t v = header32(0x48), flags = _fw89_header[0x50];
	int month = 0;

	snprintf(version, sizeof(version), "FW89 %lu.%lu.%lu", (unsigned long)(v >> 24),
	        (unsigned long)((v >> 16) & 0xFF), (unsigned long)(v & 0xFFFF));
	snprintf(git, sizeof(git), "%08lx%s%s", (unsigned long)header32(0x4C),
	        flags & 1 ? "-dirty" : "", flags & 2 ? "-debug" : "");
	for (int i = 0; i < 12; i++)
		if (!strncmp(date, months + 3 * i, 3))
			month = i + 1;
	/* "Dec 15 2026" and "12:34:56" as the stock writes its build time: 20261215T123456 */
	snprintf(built, sizeof(built), "%.4s%02d%02dT%.2s%.2s%.2s", date + 7, month,
	        atoi(date + 4), time, time + 3, time + 6);
	info[0] = version;
	info[1] = git;
	info[2] = built;
	info[3] = EXITLOG_PROJECT;
	info[4] = fw89_board()->name;
}

/* At the panic, after the report is sealed: everything static, the stack may be short. */
static void exit_crash(void) {
	static struct exitflash x;
	static struct siesexit_exit e;
	static struct exitlog_crash out;
	const char *info[SIESEXIT_INFO_STRINGS];
	const struct exitlog_fault f = {
	        .log = g_crash.before,
	        .log_len = g_crash.before_len,
	        .regs = g_crash.regs,
	        .cpsr = g_crash.regs[REG_CPSR],
	        .time = g_crash.rt_s,
	        .counter = g_crash.up_ms,
	        .task = g_crash.task,
	        .where = g_crash.where,
	        .pid = (uint16_t)g_crash.pid,
	        .stack = g_crash.stack,
	        .stack_words = g_crash.stack_words,
	};

	exit_info(info);
	exitlog_fault(&e, &f);
	int err = exitflash_open(&x, true);
	if (err == 0)
		err = exitlog_write_crash(&x.f, info, &e, &g_crash, sizeof(g_crash), &out);
	else
		out.step = "flash";
	if (err == 0 && out.report)
		syslog(LOG_EMERG,
		        "crash: report written to EXIT, seq %u, %lu bytes in %lu us (waited %lu us, %lu "
		        "wdt toggles, %lu programs), stopped\n",
		        out.seq, (unsigned long)sizeof(g_crash), (unsigned long)x.write_us,
		        (unsigned long)x.wait_us, (unsigned long)x.toggles, (unsigned long)x.programs);
	else if (err == 0)
		syslog(LOG_EMERG,
		        "crash: exit record written to EXIT, seq %u, no room for the report (%lu bytes "
		        "free) in %lu us, stopped\n",
		        out.seq, (unsigned long)out.free, (unsigned long)x.write_us);
	else
		syslog(LOG_EMERG,
		        "crash: report not written to EXIT: %s %d (flash: %s %s at 0x%08lx sr 0x%04x) "
		        "after %lu us, stopped\n",
		        out.step, err, x.step, x.err ? hal_cfi_strerror(x.err) : "ok",
		        (unsigned long)x.addr, x.sr, (unsigned long)x.write_us);
}
#endif

static int panic_cb(struct notifier_block *nb, unsigned long action, void *data) {
	const struct panic_notifier_s *p = data;
	(void)nb;

	if (action != PANIC_KERNEL_FINAL) {
		crash_fill(p, action == PANIC_KERNEL);
		if (action != PANIC_KERNEL && g_started)
			nxsem_post(&g_wake);
		return 0;
	}
	crash_dump();
	crash_seal();
	/* No restart (D101, owner 2026-12-15): the phone stops as D83 says and the PMIC switches it
	   off. The crash writer keeps the report in EXIT for the next start. */
#if !LOGS_EXIT
	syslog(LOG_EMERG, "crash: report kept in SRAM (no crash writer in a RAM boot), stopped\n");
#else
	exit_crash();
#if !LOGS_SGOLD
	hal_pmic_crash_beep(true);
#endif
#endif
	return 0;
}

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb};

static void put(int fd, size_t n) {
	int ret = write_all(fd, g_text, n);
	if (ret < 0 && !g_put_err)
		g_put_err = ret;
}

static void put_text(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put_text(int fd, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(g_text, sizeof(g_text), fmt, ap);
	va_end(ap);
	if (n > 0)
		put(fd, (size_t)n < sizeof(g_text) ? (size_t)n : sizeof(g_text) - 1);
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
		put(fd, t);
	}
}

/* With g_lock held and the directory there; the file's path in path. 0 or a negative errno. */
static int crash_write(const struct crash_record *c, char *path, size_t path_size) {
	char stamp[LOGFMT_STAMP_MAX];
	unsigned n = crash_number();

	snprintf(path, path_size, PLATFORM_LOG_DIR "/crash-%u.log", n);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		int err = -errno;
		syslog(LOG_ERR, "logs: %s failed %d\n", path, err);
		return err;
	}
	g_put_err = 0;
	stamp[logfmt_stamp(c->up_ms, c->rt_s, stamp) - 1] = '\0';
	put_text(fd, "FW89 crash report\ntime: %s\nkind: %s\ntask: %s pid %ld\nwhere: %s\n", stamp,
	        c->fatal ? "panic (the phone stopped)" : "assertion in a thread", c->task, (long)c->pid,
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
	if (close(fd) < 0 && !g_put_err)
		g_put_err = -errno;
	if (g_put_err) {
		syslog(LOG_ERR, "logs: %s failed %d\n", path, g_put_err);
		unlink(path);
	}
	return g_put_err;
}

#if LOGS_EXIT
/* An exit record without a usable report (one that didn't fit, or the stock's own): crash-<n>.log
 * with what the record holds. */
static int exit_write(const struct siesexit_exit *e, uint16_t seq, const char *why, char *path,
        size_t path_size) {
	unsigned n = crash_number();

	snprintf(path, path_size, PLATFORM_LOG_DIR "/crash-%u.log", n);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		int err = -errno;
		syslog(LOG_ERR, "logs: %s failed %d\n", path, err);
		return err;
	}
	put_text(fd, "FW89 crash report\nfrom: the EXIT record seq %u only (%s)\n", seq, why);
	put_text(fd, "type: %u code 0x%04x time %lu counter %lu\nfile: %.32s\ntext: %.32s\n", e->type,
	        e->code, (unsigned long)e->time, (unsigned long)e->counter, e->file, e->text);
	put_text(fd, "pc %08lx cpsr %08lx\n", (unsigned long)e->regs[15], (unsigned long)e->cpsr);
	for (int i = 0; i < 16; i += 4)
		put_text(fd, "r%-2d %08lx %08lx %08lx %08lx\n", i, (unsigned long)e->regs[i],
		        (unsigned long)e->regs[i + 1], (unsigned long)e->regs[i + 2],
		        (unsigned long)e->regs[i + 3]);
	return close(fd) < 0 ? -errno : 0;
}

static const char *exit_why(int err) {
	switch (err) {
		case SIESEXIT_ERR_NOTFOUND:
			return "no report";
		case SIESEXIT_ERR_PARTIAL:
			return "report incomplete";
		case SIESEXIT_ERR_CRC:
			return "report damaged";
		default:
			return "report unreadable";
	}
}

/*
 * Once per start, with g_lock held and the directory there (platform/exitlog.h): every unchecked
 * crash in EXIT becomes crash-<n>.log (from its report, else from SRAM, else from the record) and
 * is marked checked; then compaction if needed, FW89's firmware info and the turn-off record.
 */
static void exit_boot(void) {
	static struct exitflash x;
	struct siesexit_scan s;
	struct siesexit_exit e;
	uint32_t pos = 0, off, damaged = 0, copied = 0;
	uint16_t seq;
	char path[48];
	bool formatted;

	if (exitflash_open(&x, false) < 0) {
		syslog(LOG_WARNING, "logs: EXIT: no crash log on this flash\n");
		return;
	}
#if LOGS_SGOLD
	x.hold = fw89_sgold_storage_hold;
#else
	x.hold = fw89_data_hold;
#endif
	if (siesexit_scan(&x.f, &s) == 0)
		damaged = s.flags & SIESEXIT_F_UNSAFE & ~SIESEXIT_F_CRASH_LOW;
	int ret = exitlog_boot_open(&x.f, &s, &formatted);
	if (formatted)
		syslog(LOG_WARNING, "logs: EXIT damaged (flags 0x%lx), %s\n", (unsigned long)damaged,
		        ret < 0 ? "erase failed" : "erased");
	if (ret < 0) {
		syslog(LOG_ERR, "logs: EXIT unusable: %d (flash: %s %s at 0x%08lx)\n", ret, x.step,
		        x.err ? hal_cfi_strerror(x.err) : "ok", (unsigned long)x.addr);
		return;
	}
	struct crash_record *c = malloc(sizeof(*c));
	while (exitlog_next_unchecked(&x.f, &s, &pos, &off, &seq, &e) > 0) {
		if (e.type != SIESEXIT_TYPE_TURNOFF) {
			uint32_t len = 0;
			int pr = c ? siesexit_read_payload(&x.f, &s, EXITLOG_KIND, seq, c, sizeof(*c), &len)
			           : SIESEXIT_ERR_NOSPC;
			if (pr == 0 && (len != sizeof(*c) || !crash_valid(c)))
				pr = SIESEXIT_ERR_CRC;
			bool sram = g_crash.magic == CRASH_MAGIC && crash_valid(&g_crash) && g_crash.fatal;
			if (pr == 0) {
				if (crash_write(c, path, sizeof(path)) < 0)
					continue;
				syslog(LOG_WARNING, "logs: crash report %s from EXIT seq %u: %s pc %08lx %s\n",
				        path, seq, c->task, (unsigned long)c->regs[REG_PC], c->where);
				if (sram && g_crash.crc == c->crc)
					g_crash.magic = 0;
			} else if (sram) {
				if (crash_write(&g_crash, path, sizeof(path)) < 0)
					continue;
				syslog(LOG_WARNING, "logs: crash report %s from SRAM (EXIT seq %u: %s): %s pc %08lx\n",
				        path, seq, exit_why(pr), g_crash.task, (unsigned long)g_crash.regs[REG_PC]);
				g_crash.magic = 0;
			} else {
				if (exit_write(&e, seq, exit_why(pr), path, sizeof(path)) < 0)
					continue;
				syslog(LOG_WARNING, "logs: crash report %s from the EXIT record seq %u (%s): %.32s %.32s\n",
				        path, seq, exit_why(pr), e.file, e.text);
			}
			copied++;
		}
		ret = siesexit_mark(&x.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
		if (ret < 0)
			syslog(LOG_ERR, "logs: EXIT seq %u not marked checked: %d (flash: %s %s)\n", seq, ret,
			        x.step, x.err ? hal_cfi_strerror(x.err) : "ok");
	}
	free(c);

	struct siesexit_exit turnoff;
	uint32_t up_ms, rt_s;
	const char *info[SIESEXIT_INFO_STRINGS];
	struct exitlog_boot b;
	uint8_t *buf = malloc(SIESEXIT_COMPACT_BUF);

	stamps(&up_ms, &rt_s);
#if LOGS_SGOLD
	/* No turn-off reason read on SGOLD yet (doc/sgold-parity.md): no turn-off record. */
	const bool turnoff_read = false;
	memset(&turnoff, 0, sizeof(turnoff));
#else
	const struct pmic_boot *pb = pmic_boot_info();
	const bool turnoff_read = pb->turnoff_read;
	exitlog_turnoff(&turnoff, pmic_turnoff_decode(pb->turnoff), rt_s);
#endif
	turnoff.counter = up_ms;
	exit_info(info);
	ret = buf ? exitlog_boot_finish(&x.f, &s, info, turnoff_read ? &turnoff : NULL,
	                    sizeof(struct crash_record), buf, SIESEXIT_COMPACT_BUF, &b)
	          : -ENOMEM;
	free(buf);
	if (ret == -ENOMEM) {
		syslog(LOG_ERR, "logs: EXIT: no memory for the turn-off record\n");
		return;
	}
	syslog(ret < 0 ? LOG_ERR : LOG_INFO,
	        "logs: EXIT %u crash%s copied, turn-off seq %u %s (%d), firmware info %s (%d), %s, "
	        "%lu bytes free\n",
	        (unsigned)copied, copied == 1 ? "" : "es", b.turnoff_seq,
	        turnoff_read ? turnoff.text : "unknown", b.turnoff,
	        b.info == 0 ? "written" : b.info == 1 ? "unchanged" : "failed", b.info,
	        b.compacted == 1 ? "compacted" : b.compacted == 0 ? "not compacted" : "compaction failed",
	        (unsigned long)b.free);
}

int platform_exit_newest(uint32_t *ids, unsigned max) {
	struct exitflash x;

	nxmutex_lock(&g_exit_lock);
	int ret = exitflash_open(&x, false) < 0 ? -ENODEV : exitlog_newest(&x.f, ids, max);
	nxmutex_unlock(&g_exit_lock);
	return ret == SIESEXIT_ERR_IO ? -EIO : ret;
}

static size_t raw_text(const uint8_t *raw, uint32_t n, char *text, size_t size) {
	struct logfmt f;
	size_t at = 0;

	logfmt_resync(&f);
	for (size_t off = 0; off < n && size - at > LOGFMT_STAMP_MAX + 1;) {
		size_t used;
		at += logfmt_run(&f, raw + off, n - off, text + at, size - at - 1, &used);
		if (!used)
			break;
		off += used;
	}
	text[at] = 0;
	return at;
}

/* A FW89 crash's report, which its part records after the exit record hold: where, the lines
   before and NuttX's dump, as in crash-<n>.log. */
static void report_text(siesexit_flash *f, uint16_t seq, char *text, size_t size) {
	struct crash_record *c = malloc(sizeof(*c));
	struct siesexit_scan s;
	uint32_t len = 0;
	int ret = !c ? SIESEXIT_ERR_NOSPC : siesexit_scan(f, &s);

	if (ret == 0)
		ret = siesexit_read_payload(f, &s, EXITLOG_KIND, seq, c, sizeof(*c), &len);
	if (ret == 0 && (len != sizeof(*c) || !crash_valid(c)))
		ret = SIESEXIT_ERR_CRC;
	if (ret < 0) {
		snprintf(text, size, "\n%s\n", exit_why(ret));
	} else {
		int n = snprintf(text, size, "\ntask: %.*s\nwhere: %.*s\n\nlast lines:\n",
		        (int)sizeof(c->task), c->task, (int)sizeof(c->where), c->where);
		size_t at = (size_t)n < size ? (size_t)n : size - 1;
		at += raw_text(c->before, c->before_len, text + at, size - at);
		n = snprintf(text + at, size - at, "\ndump:\n");
		at += (size_t)n < size - at ? (size_t)n : size - at - 1;
		raw_text(c->dump, c->dump_len, text + at, size - at);
	}
	free(c);
}

int platform_exit_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size) {
	struct exitflash x;
	struct siesexit_exit e;
	uint16_t seq;
	int ret = -ENODEV;

	nxmutex_lock(&g_exit_lock);
	if (exitflash_open(&x, false) == 0) {
		int n = siesexit_read_exit(&x.f, id, &e, &seq);
		ret = n < 0 ? -EIO : e.type != SIESEXIT_TYPE_TURNOFF;
		if (n == 0 && time)
			*time = e.time;
		if (n == 0 && name)
			exitlog_name(&e, name, name_size);
		if (n == 0 && text) {
			n = exitlog_text(&x.f, id, text, text_size);
			if (n < 0)
				ret = -EIO;
			else if (ret == 1)
				report_text(&x.f, seq, text + n, text_size - (size_t)n);
		}
	}
	nxmutex_unlock(&g_exit_lock);
	return ret;
}

#endif

static void crash_check(void) {
	char path[48];

	if (g_crash.magic != CRASH_MAGIC)
		return;
	if (!crash_valid(&g_crash)) {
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
		crash_seal();
	}
	if (crash_write(&g_crash, path, sizeof(path)) == 0)
		syslog(LOG_WARNING, "logs: crash report %s: %s pc %08lx %s\n", path, g_crash.task,
		        (unsigned long)g_crash.regs[REG_PC], g_crash.where);
	else if (++g_crash_tries < CRASH_TRIES)
		return;
	g_crash.magic = 0;
	g_crash_feed = false;
}

/* The thread that asserted is still there: its dump follows the report. */
static bool crash_settling(void) {
	return g_crash.magic == CRASH_MAGIC && !g_crash.fatal &&
	       uptime_ms() - g_crash.up_ms < CRASH_SETTLE && nxsched_get_tcb(g_crash.pid);
}

void fw89_logs_key(void) {
	g_key_ms = uptime_ms() | 1u;
}

/* How long until KEYS_MS after the last key. */
static uint32_t keys_rest(uint32_t now) {
	uint32_t key = g_key_ms, since = now - (key & ~1u);
	return key && since < KEYS_MS ? KEYS_MS - since : 0;
}

static int writer(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	bool flash_done = false;

	for (;;) {
		nxmutex_lock(&g_lock);
		read_switch();
#if LOGS_EXIT
		int dir = flash_done || g_dir_ok ? 0 : platform_log_dir();
		if (!flash_done && (dir == 0 || dir == -EROFS)) {
			g_dir_ok = dir == 0;
			flash_done = true;
			nxmutex_lock(&g_exit_lock);
			exit_boot();
			nxmutex_unlock(&g_exit_lock);
		}
#else
		(void)flash_done;
#endif
		bool settling = crash_settling();
		if (!settling)
			crash_check();
		uint32_t now = uptime_ms();
		uint32_t pending = g_ring.head - g_pos;
		/* Held: write only before the ring would overwrite unwritten lines. */
		uint32_t keys = keys_rest(now);
		bool due = g_quiet > 0 || keys ? pending >= RING_SIZE - BATCH_BYTES
		                       : pending >= BATCH_BYTES || now - g_pending_since >= BATCH_MS;
		due |= g_last_words;
		int ret = 0;
		if (pending && due) {
			ret = flush_locked();
			/* A USB host holding /data is no failure: the lines wait in the ring. */
			if (ret < 0 && ret != -ENODEV && ret != -EBUSY && !g_failed_said)
				syslog(LOG_ERR, "logs: dmesg.log failed %d\n", ret);
			g_failed_said = ret < 0;
		}
		pending = g_ring.head - g_pos;
		nxmutex_unlock(&g_lock);
		/* Woken by the feed (g_wake); a timeout only for a batch's age, a failed write's retry
		   and, at the start, the log directory's mount. */
		uint32_t wait = UINT32_MAX;
		if (settling)
			wait = CRASH_SETTLE / 5;
		else if (LOGS_EXIT && !flash_done)
			wait = POLL_MS;
		else if (g_crash_tries && g_crash.magic == CRASH_MAGIC)
			wait = BATCH_MS;
		else if (pending && ret < 0)
			wait = BATCH_MS;
		else if (pending && g_quiet <= 0) {
			uint32_t age = uptime_ms() - g_pending_since;
			wait = keys ? keys : age >= BATCH_MS ? POLL_MS : BATCH_MS - age;
		}
		if (wait == UINT32_MAX)
			nxsem_wait_uninterruptible(&g_wake);
		else
			nxsem_tickwait_uninterruptible(&g_wake, MSEC2TICK(wait));
	}
	return 0;
}

/* Not under g_lock: the writer holds it while it programs the flash. */
void platform_log_quiet(bool on) {
	if (__atomic_add_fetch(&g_quiet, on ? 1 : -1, __ATOMIC_RELAXED) == 0 && g_started)
		nxsem_post(&g_wake);
}

void platform_log_last_words(void) {
	if (!g_started)
		return;
	g_last_words = true;
	nxsched_set_param(g_writer, &(struct sched_param){.sched_priority = LAST_WORDS_PRIO});
	nxsem_post(&g_wake);
}

#ifdef CONFIG_RTC
/* After the battery was out the clock goes on from the log's last write. It still counts as never
 * set (rtc_state()). */
static void clock_restore(void) {
	struct stat st;

	if (rtc_state() != RTC_STATE_RESET || stat(PLATFORM_LOG_DIR DMESG_NAME, &st) < 0 ||
	        st.st_mtime <= time(NULL))
		return;
	rtc_next_is_guess();
	clock_settime(CLOCK_REALTIME, &(struct timespec){.tv_sec = st.st_mtime});
	syslog(LOG_WARNING, "rtc: the time was lost, on from the log's last write\n");
}
#endif

void fw89_logs_initialize(void) {
	logfmt_resync(&g_fmt);
#ifdef CONFIG_RTC
	clock_restore();
#endif
	panic_notifier_chain_register(&g_panic_nb);
	int ret = kthread_create("logs", 60, 8192, writer, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "logs: thread failed %d\n", ret);
		return;
	}
	g_writer = ret;
	g_started = true;
}
