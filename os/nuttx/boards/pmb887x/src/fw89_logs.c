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
 * The crash report is fw89_crash.c's: a flash image has it in the stock's EXIT log
 * (platform/exitlog.h, siesexit), and this thread copies it to crash-<n>.log at the next start and
 * marks it checked, as the stock does; it also logs the last turn-off there. An assertion that only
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
#include <hal/rtc.h>
#include <platform/exitlog.h>
#include <platform/pmic.h>
#include <platform/power.h>
#endif

#include "fw89_crash.h"
#include "fw89_data.h"
#include "fw89_logs.h"
#if LOGS_SGOLD
#include "fw89_sgold_storage.h"
#endif

#define DMESG_NAME   "/dmesg.log"
#define DMESG_OLD    "/dmesg.old.log"
#define OFF_FILE     PLATFORM_LOG_DIR "/off"
#define EXIT_SAVED   PLATFORM_LOG_DIR "/exit.sav" /* EXIT's records while it is rewritten */
#define EXIT_OLD     PLATFORM_LOG_DIR "/exit-old.sav"
#define DMESG_MAX    (128 * 1024L)
#define RING_SIZE    (16 * 1024u)
#define BATCH_BYTES  4096u
#define BATCH_MS     30000u
#define POLL_MS      1000u
#define KEYS_MS      3000u /* no write so soon after a key: on a full /data it holds up the UI for seconds */
#define CRASH_KEEP   4u
#define CRASH_TRIES  3u
#define TAIL_BYTES   2048 /* of the last run's log: from its "powerd: sync" on, and more */
#define CRASH_SETTLE 500u  /* ms for the dump of a thread that asserted */
#define UNLOGGED_MAX 4
#define LAST_WORDS_PRIO 219 /* above powerd, below the watchdog */

/* fs/sieffs (NuttX patch 0005) reports this f_type; it keeps the define private. */
#define DATA_FS_MAGIC 0x53494546u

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
static volatile bool g_mounts_done;   /* /data is there or stays away */
static bool g_switch_read;        /* OFF_FILE looked for, /data being mounted */
static volatile bool g_off;       /* platform_log_set() */
static bool g_crash_added;        /* the dump is in g_crash */
static volatile bool g_crash_feed; /* off, but a crash's dump goes through the ring */
static unsigned g_crash_tries;    /* failed writes of the report in g_crash */
static int g_put_err;             /* of put() and put_ring() since crash_write() cleared it */
/* Where dmesg.log went last: none yet, /data, or the card while /data is not mounted. */
static enum { TO_NONE, TO_DATA, TO_CARD } g_target;
static struct logfmt g_fmt;
static uint8_t g_raw[1024];
static char g_text[2048];

void fw89_logs_stamps(uint32_t *up_ms, uint32_t *rt_s) {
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
	fw89_logs_stamps(&up_ms, &rt_s);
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
	fw89_logs_stamps(&up_ms, &rt_s);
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

/* dmesg.log on /data, or on the card while /data is not a mounted sieffs (D113):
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

const struct logring *fw89_logs_ring(uint32_t *written) {
	if (written)
		*written = g_pos;
	return &g_ring;
}

void fw89_logs_crashed(bool thread) {
	g_crash_feed = true;
	g_crash_tries = 0;
	g_crash_added = false;
	if (thread && g_started)
		nxsem_post(&g_wake);
}

static void put(int fd, size_t n) {
	int ret = write_all(fd, g_text, n);
	if (ret < 0 && !g_put_err)
		g_put_err = ret;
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

/* A report's text goes into fd through this. */
struct put_report {
	struct logfmt f;
	int fd;
};

static int put_report(const char *text, uint32_t n, bool note, void *ctx) {
	struct put_report *r = ctx;

	/* A note stands where the text was damaged or cut, which may be inside a stamp. */
	if (note)
		memset(&r->f, 0, sizeof(r->f));
	for (size_t off = 0; off < n;) {
		size_t used;
		size_t t = logfmt_run(&r->f, (const uint8_t *)text + off, n - off, g_text, sizeof(g_text), &used);
		off += used;
		put(r->fd, t);
	}
	return 0;
}

/* The next crash-<n>.log, open; its path in path. */
static int crash_open(char *path, size_t path_size) {
	snprintf(path, path_size, PLATFORM_LOG_DIR "/crash-%u.log", crash_number());
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		fd = -errno;
		syslog(LOG_ERR, "logs: %s failed %d\n", path, fd);
	}
	g_put_err = 0;
	return fd;
}

/* In flash when this returns: the caller then marks the crash in EXIT as copied. */
static int crash_close(int fd, const char *path) {
	if (fsync(fd) < 0 && !g_put_err)
		g_put_err = -errno;
	if (close(fd) < 0 && !g_put_err)
		g_put_err = -errno;
	if (g_put_err) {
		syslog(LOG_ERR, "logs: %s failed %d\n", path, g_put_err);
		unlink(path);
	}
	return g_put_err;
}

/* With g_lock held and the directory there; the file's path in path. 0 or a negative errno. */
static int crash_write(char *path, size_t path_size) {
	struct put_report r = {.fd = crash_open(path, path_size)};

	if (r.fd < 0)
		return r.fd;
	put_report((const char *)g_crash.text, g_crash.len, false, &r);
	return crash_close(r.fd, path);
}

#if LOGS_EXIT
static void put_text(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put_text(int fd, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(g_text, sizeof(g_text), fmt, ap);
	va_end(ap);
	if (n > 0)
		put(fd, (size_t)n < sizeof(g_text) ? (size_t)n : sizeof(g_text) - 1);
}

/* Without a report (one that didn't fit, or the stock's own record): what the record holds. */
static int exit_write(siesexit_flash *f, uint32_t off, char *path, size_t path_size) {
	int fd = crash_open(path, path_size);

	if (fd < 0)
		return fd;
	put_text(fd, "FW89 crash report\nfrom: the EXIT record only\n");
	int n = exitlog_text(f, off, g_text, sizeof(g_text));
	if (n > 0)
		put(fd, (size_t)n);
	return crash_close(fd, path);
}

/* The report behind the exit record seq. 0, 1: it has none, or a negative errno. */
static int report_write(siesexit_flash *f, const struct siesexit_scan *s, uint16_t seq, char *path,
        size_t path_size) {
	uint8_t *part = malloc(EXITLOG_PART);
	uint32_t len;

	if (!part)
		return -ENOMEM;
	if (siesexit_read_payload_no(f, s, EXITLOG_KIND, seq, 0, part, EXITLOG_PART, &len) ==
	        SIESEXIT_ERR_NOTFOUND) {
		free(part);
		return 1;
	}
	struct put_report r = {.fd = crash_open(path, path_size)};
	int ret = r.fd;
	if (r.fd >= 0) {
		exitlog_read_report(f, s, seq, part, put_report, &r);
		ret = crash_close(r.fd, path);
	}
	free(part);
	return ret;
}

/* struct exitlog_store in EXIT_SAVED. */
static int saved_save(void *ctx, const void *data, uint32_t len) {
	(void)ctx;
	int fd = open(EXIT_SAVED, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0)
		return -errno;
	int ret = write_all(fd, data, len);
	if (ret == 0 && fsync(fd) < 0)
		ret = -errno;
	if (close(fd) < 0 && ret == 0)
		ret = -errno;
	if (ret < 0) {
		syslog(LOG_ERR, "logs: %s failed %d\n", EXIT_SAVED, ret);
		unlink(EXIT_SAVED);
	}
	return ret;
}

static int saved_load(void *ctx, void *buf, uint32_t size) {
	(void)ctx;
	int fd = open(EXIT_SAVED, O_RDONLY);
	if (fd < 0)
		return errno == ENOENT ? 0 : -errno;
	uint32_t at = 0;
	ssize_t n;
	while ((n = read(fd, (char *)buf + at, size - at)) != 0) {
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			break;
		at += (uint32_t)n;
	}
	int ret = n < 0 ? -errno : (int)at;
	close(fd);
	return ret;
}

static int saved_done(void *ctx, bool keep) {
	(void)ctx;
	if (keep)
		unlink(EXIT_OLD);
	return (keep ? rename(EXIT_SAVED, EXIT_OLD) : unlink(EXIT_SAVED)) < 0 ? -errno : 0;
}

/*
 * Once per start, with g_lock held and /data mounted if it ever will be (platform/exitlog.h): every unchecked
 * crash in EXIT becomes crash-<n>.log (from its report, else from SRAM, else from the record) and
 * is marked checked; then the rewrite if needed, FW89's firmware info and the turn-off record. All but
 * the copies goes on with little memory and without the directory (data false: no path in it may be
 * opened, /data may not be mounted).
 */
static void exit_boot(bool data) {
	static struct exitflash x;
	static const struct exitlog_store store = {NULL, saved_save, saved_load, saved_done};
	static uint8_t least[EXITLOG_BUF_LEAST];
	static const char *const ways[] = {"not compacted", "compacted", "compacted from RAM",
	        "not compacted without its file yet"};
	struct siesexit_scan s;
	struct siesexit_exit e;
	struct exitlog_open o;
	uint32_t pos = 0, off, copied = 0;
	uint16_t seq;
	char path[48];

	if (exitflash_open(&x, false) < 0) {
		syslog(LOG_WARNING, "logs: EXIT: no crash log on this flash\n");
		return;
	}
#if LOGS_SGOLD
	x.hold = fw89_sgold_storage_hold;
#else
	x.hold = fw89_data_hold;
#endif
	uint32_t size = EXITLOG_BUF;
	uint8_t *heap = malloc(size);
	if (!heap)
		heap = malloc(size = EXITLOG_BUF / 2);
	if (!heap) {
		size = sizeof(least);
		syslog(LOG_ERR, "logs: EXIT: no memory, a rewrite keeps only the newest crash's record\n");
	}
	uint8_t *const buf = heap ? heap : least;
	int ret = exitlog_boot_open(&x.f, &s, data ? &store : NULL, buf, size, &o);
	if (o.saved)
		syslog(LOG_WARNING, "logs: EXIT: the power went while it was rewritten, its records %s (%d)\n",
		        o.saved == 1 && ret == 0 ? "are back" : o.saved == 2 ? "are in " EXIT_OLD
		                                                    : "stay in " EXIT_SAVED,
		        o.saved);
	if (o.damaged)
		syslog(LOG_WARNING, "logs: EXIT damaged (flags 0x%lx)\n", (unsigned long)o.damaged);
	if (ret < 0) {
		free(heap);
		syslog(LOG_ERR, "logs: EXIT unusable: %d (flash: %s %s at 0x%08lx)\n", ret, x.step,
		        x.err ? hal_cfi_strerror(x.err) : "ok", (unsigned long)x.addr);
		return;
	}
	while ((ret = exitlog_next_unchecked(&x.f, &s, &pos, &off, &seq, &e)) > 0) {
		if (e.type != SIESEXIT_TYPE_TURNOFF) {
			if (!data)
				continue;
			const bool sram = fw89_crash_valid() && g_crash.fatal;
			const char *from = "";
			ret = report_write(&x.f, &s, seq, path, sizeof(path));
			if (ret == 1 && sram) {
				ret = crash_write(path, sizeof(path));
				from = " (from SRAM)";
			} else if (ret == 1) {
				ret = exit_write(&x.f, off, path, sizeof(path));
				from = " (the record only)";
			}
			if (ret < 0)
				continue;
			syslog(LOG_WARNING, "logs: crash report %s from EXIT seq %u%s: %.32s pc %08lx %.32s\n",
			        path, seq, from, e.file, (unsigned long)e.regs[15], e.text);
			if (sram)
				g_crash.magic = 0;
			copied++;
		}
		ret = siesexit_mark(&x.f, &s, seq, EXITLOG_KIND, SIESEXIT_ST_CHECKED);
		if (ret < 0)
			syslog(LOG_ERR, "logs: EXIT seq %u not marked checked: %d (flash: %s %s)\n", seq, ret,
			        x.step, x.err ? hal_cfi_strerror(x.err) : "ok");
	}

	struct siesexit_exit turnoff;
	uint32_t up_ms, rt_s;
	const char *info[SIESEXIT_INFO_STRINGS];
	struct exitlog_boot b;

	fw89_logs_stamps(&up_ms, &rt_s);
	const struct pmic_boot *pb = pmic_boot_info();
	const bool turnoff_read = pb->turnoff_read;
	exitlog_turnoff(&turnoff, pmic_turnoff_decode(pb->turnoff), rt_s);
	exitlog_as_stock(&turnoff, fw89_board()->exit_version);
	turnoff.counter = up_ms;
	const uint32_t mark = rtc_last_mark();
	char words[EXITLOG_MARK_TEXT];
	exitlog_turnoff_mark(&turnoff, mark);
	if (mark && (mark >> 21 & 7u) != HAL_RTC_MARK_OFF)
		syslog(LOG_WARNING, "logs: the phone went off %s (mark %08lx)\n",
		        exitlog_mark_text(mark, words, sizeof(words)), (unsigned long)mark);
	fw89_crash_info(info);
	/* The PMIC runs on through a restart and keeps the reason of the turn-off before it. */
	uint32_t reset;
	const bool went_off = !power_was_reset(&reset);
	/* A crash that was just copied has said more. */
	const bool fault = turnoff_read && went_off && !copied && exitlog_turnoff_fault(&turnoff);
	ret = exitlog_boot_finish(&x.f, &s, info, fault ? &turnoff : NULL, data && o.saved >= 0 ? &store : NULL,
	        buf, size, &b);
	free(heap);
	if (b.unread)
		syslog(LOG_WARNING, "logs: EXIT: %u crash%s not copied to /data, %u dropped for room\n", b.unread,
		        b.unread == 1 ? "" : "es", b.dropped);
	if (b.rewrite < 0)
		syslog(LOG_ERR, "logs: EXIT not compacted: %d (flash: %s %s)\n", b.rewrite, x.step,
		        x.err ? hal_cfi_strerror(x.err) : "ok");
	syslog(ret < 0 ? LOG_ERR : LOG_INFO,
	        "logs: EXIT %u crash%s copied, turn-off %s %s (%d), firmware info %s (%d), %s, "
	        "%lu bytes free\n",
	        (unsigned)copied, copied == 1 ? "" : "es", turnoff_read ? turnoff.text : "unknown",
	        !went_off ? "not recorded after a restart" : !fault ? "not recorded" : b.turnoff ? "failed" : "recorded", b.turnoff,
	        b.info == 0 ? "written" : b.info == 1 ? "unchanged" : "failed", b.info,
	        b.rewrite < 0 ? "compaction failed" : ways[b.rewrite], (unsigned long)b.free);
}

int platform_exit_newest(uint32_t *ids, unsigned max) {
	struct exitflash x;

	nxmutex_lock(&g_exit_lock);
	int ret = exitflash_open(&x, false) < 0 ? -ENODEV : exitlog_newest(&x.f, ids, max);
	nxmutex_unlock(&g_exit_lock);
	return ret == SIESEXIT_ERR_IO ? -EIO : ret;
}

struct text_report {
	struct logfmt f;
	char *text;
	size_t at, size;
};

static int text_report(const char *text, uint32_t n, bool note, void *ctx) {
	struct text_report *r = ctx;

	if (note)
		memset(&r->f, 0, sizeof(r->f));
	for (size_t off = 0; off < n; ) {
		size_t used;
		if (r->size - r->at <= LOGFMT_STAMP_MAX + 2)
			return -ENOSPC;
		r->at += logfmt_run(&r->f, (const uint8_t *)text + off, n - off, r->text + r->at,
		        r->size - r->at - 1, &used);
		off += used;
	}
	return 0;
}

/* A FW89 crash's report, which its part records after the exit record hold, as crash-<n>.log. */
static void report_text(siesexit_flash *f, uint16_t seq, char *text, size_t size) {
	struct text_report r = {.text = text, .size = size, .at = 1};
	uint8_t *part = malloc(EXITLOG_PART);
	struct siesexit_scan s;

	if (size < 2) {
		free(part);
		return;
	}
	text[0] = '\n';
	if (!part || siesexit_scan(f, &s) < 0 ||
	        exitlog_read_report(f, &s, seq, part, text_report, &r) == SIESEXIT_ERR_NOTFOUND)
		r.at += (size_t)snprintf(text + 1, size - 1, "no report\n");
	if (r.at < size)
		text[r.at] = 0;
	free(part);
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

	if (!g_crash.magic)
		return;
	if (!fw89_crash_valid()) {
		g_crash.magic = 0; /* the RAM's contents after a cold start, too */
		return;
	}
	if (!g_dir_ok) {
		if (platform_log_dir() < 0)
			return;
		g_dir_ok = true;
	}
	/* An assertion that only ended its thread: the dump followed in this run's ring. */
	if (!g_crash.fatal && !g_crash_added) {
		g_crash_added = true;
		fw89_crash_add_dump();
	}
	if (crash_write(path, sizeof(path)) == 0)
		syslog(LOG_WARNING, "logs: crash report %s: %s pc %08lx %s\n", path, g_crash.task,
		        (unsigned long)g_crash.pc, g_crash.where);
	else if (++g_crash_tries < CRASH_TRIES)
		return;
	g_crash.magic = 0;
	g_crash_feed = false;
}

/* The thread that asserted is still there: its dump follows the report. */
static bool crash_settling(void) {
	return g_crash_feed && g_crash.magic && !g_crash.fatal &&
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

	/* clock_restore() reads the time of the last write: nothing may be written before it. */
	while (!g_mounts_done)
		nxsem_wait_uninterruptible(&g_wake);
	for (;;) {
		nxmutex_lock(&g_lock);
		read_switch();
#if LOGS_EXIT
		if (!flash_done) {
			int dir = platform_log_dir();
			g_dir_ok = dir == 0;
			flash_done = true;
			nxmutex_lock(&g_exit_lock);
			exit_boot(dir == 0 || dir == -EROFS);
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
		else if (g_crash_tries && g_crash.magic)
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
#ifndef CONFIG_PMB887X_SGOLD_FULL
	fw89_logs_mounts_done();
#endif
	fw89_crash_initialize();
	int ret = kthread_create("logs", 60, 8192, writer, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "logs: thread failed %d\n", ret);
		return;
	}
	g_writer = ret;
	g_started = true;
}

void fw89_logs_mounts_done(void) {
#ifdef CONFIG_RTC
	clock_restore();
#endif
	g_mounts_done = true;
	nxsem_post(&g_wake);
}

size_t platform_log_read(uint32_t *cursor, uint8_t *buf, size_t size, uint32_t *lost) {
	irqstate_t flags = up_irq_save();
	size_t n = 0;
	if (buf)
		n = logring_read(&g_ring, cursor, buf, size, lost);
	else
		*cursor = logring_tail(&g_ring, RING_SIZE);
	up_irq_restore(flags);
	return n;
}
