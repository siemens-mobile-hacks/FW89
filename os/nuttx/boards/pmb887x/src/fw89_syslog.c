/* SPDX-License-Identifier: MIT */
/*
 * The syslog channel (hal_log's lines and NuttX's own) once the console exists: each message, one
 * buffer with CONFIG_SYSLOG_BUFFER, is one write() to /dev/console, the serial driver that stdio
 * writes through too. Its transmit lock keeps every write whole, so no line of one thread lands
 * inside another's, and it puts the CR before each LF (ONLCR) as it does for stdio.
 *
 * NuttX's own channels don't do that: the default one writes a character at a time with up_putc,
 * beside the driver, and the console channel (syslog_device.c) writes a line's text and its
 * CR LF in two writes, with the driver's CR on top. Before this channel is registered, the
 * default's up_putc remains (pmb887x_serial.c adds the CR).
 *
 * Lines from interrupt context or the idle loop (syslog's "force" path: they can't wait for the
 * driver) are queued and written by the low-priority work queue: written with up_putc they landed
 * inside the line the driver was sending (the CPU governor's "cpu: run=..." in a test's output).
 * After a panic, and in syslog_flush() on the way to one, they go out directly; first of all the
 * panic notifiers, so the crash record (fw89_logs.c) has the handler's "Data abort." line.
 */
#include <nuttx/config.h>

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/fs/fs.h>
#include <nuttx/init.h>
#include <nuttx/irq.h>
#include <nuttx/panic_notifier.h>
#include <nuttx/syslog/syslog.h>
#include <nuttx/wqueue.h>

#ifdef CONFIG_PMB887X_CONSOLE_GATE
#include <platform/console.h>
#endif

#if defined(CONFIG_FS_SIEFFS) && \
    (!defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL))
#define FW89_LOGS
#include <platform/logs.h>
#endif

#include "fw89_syslog.h"

/* With the console gate (pmb887x_serial.c) the channel writes the UART itself and honours the
   mute here: a second file layer under every line would overflow the small kernel threads that
   log (the watchdog's 1 KiB stack). */
#ifdef CONFIG_PMB887X_CONSOLE_GATE
#define CONSOLE_PATH "/dev/ttyS0"
#else
#define CONSOLE_PATH "/dev/console"
#endif

static struct file g_console;

static void put_direct(const char *buf, size_t len) {
	for (size_t i = 0; i < len; i++)
		up_putc(buf[i]);
}

#ifdef CONFIG_SCHED_LPWORK
static char g_pending[1024];
static size_t g_pending_len;
static size_t g_lost;
static struct work_s g_drain_work;

/* Takes the pending bytes up to the last whole line that fits in buf. */
static size_t take_pending(char *buf, size_t size, size_t *lost) {
	irqstate_t flags = enter_critical_section();
	size_t len = g_pending_len < size ? g_pending_len : size;

	if (len < g_pending_len) {
		size_t line = len;
		while (line > 0 && g_pending[line - 1] != '\n')
			line--;
		if (line > 0)
			len = line;
	}
	memcpy(buf, g_pending, len);
	memmove(g_pending, g_pending + len, g_pending_len - len);
	g_pending_len -= len;
	*lost = g_lost;
	g_lost = 0;
	leave_critical_section(flags);
	return len;
}

static ssize_t console_write(FAR syslog_channel_t *channel, FAR const char *buf, size_t len);

static void drain(FAR void *arg) {
	static char chunk[256];
	size_t len, lost;

	(void)arg;
	while ((len = take_pending(chunk, sizeof(chunk), &lost)) > 0 || lost > 0) {
		if (lost > 0) {
			char line[48];
			int n = snprintf(line, sizeof(line), "syslog: %zu bytes from interrupts lost\n", lost);
			console_write(NULL, line, (size_t)n);
		}
		if (len > 0)
			console_write(NULL, chunk, len);
	}
}

static ssize_t force_write(FAR syslog_channel_t *channel, FAR const char *buf, size_t len) {
	(void)channel;
	if (OSINIT_IS_PANIC()) {
		put_direct(buf, len);
		return (ssize_t)len;
	}
	irqstate_t flags = enter_critical_section();
	if (len <= sizeof(g_pending) - g_pending_len) {
		memcpy(g_pending + g_pending_len, buf, len);
		g_pending_len += len;
	} else {
		g_lost += len;
	}
	if (work_available(&g_drain_work))
		work_queue(LPWORK, &g_drain_work, drain, NULL, 0);
	leave_critical_section(flags);
	return (ssize_t)len;
}

static int flush(FAR syslog_channel_t *channel) {
	char chunk[64];
	size_t len, lost;

	(void)channel;
	while ((len = take_pending(chunk, sizeof(chunk), &lost)) > 0)
		put_direct(chunk, len);
	return 0;
}

static int panic_cb(FAR struct notifier_block *nb, unsigned long action, FAR void *data) {
	(void)nb;
	(void)action;
	(void)data;
	flush(NULL);
	return 0;
}

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb, .priority = 1};
#else
static ssize_t force_write(FAR syslog_channel_t *channel, FAR const char *buf, size_t len) {
	(void)channel;
	put_direct(buf, len);
	return (ssize_t)len;
}
#endif

static int force_putc(FAR syslog_channel_t *channel, int ch) {
	char c = (char)ch;
	force_write(channel, &c, 1);
	return ch;
}

static ssize_t console_write(FAR syslog_channel_t *channel, FAR const char *buf, size_t len) {
	if (up_interrupt_context())
		return force_write(channel, buf, len);
#ifdef FW89_LOGS
	platform_log_feed(buf, len);
#endif
#ifdef CONFIG_PMB887X_CONSOLE_GATE
	if (platform_console_muted())
		return (ssize_t)len;
#endif
	return file_write(&g_console, buf, len);
}

static int console_putc(FAR syslog_channel_t *channel, int ch) {
	char c = (char)ch;
	return console_write(channel, &c, 1) == 1 ? ch : -EIO;
}

static const struct syslog_channel_ops_s g_ops = {
	.sc_putc = console_putc,
	.sc_force = force_putc,
	.sc_write = console_write,
	.sc_write_force = force_write,
#ifdef CONFIG_SCHED_LPWORK
	.sc_flush = flush,
#endif
};

static syslog_channel_t g_channel = {.sc_ops = &g_ops};

void fw89_syslog_initialize(void) {
	int ret = file_open(&g_console, CONSOLE_PATH, O_WRONLY);

	if (ret < 0) {
		syslog(LOG_ERR, "syslog: " CONSOLE_PATH " %d, characters stay unlocked\n", ret);
		return;
	}
	syslog_channel_register(&g_channel);
#ifdef CONFIG_SCHED_LPWORK
	panic_notifier_chain_register(&g_panic_nb);
#endif
}

void fw89_syslog_line(int priority, const char *fmt, ...) {
	char line[256];
	va_list ap;
	int len;

	if (!(setlogmask(0) & LOG_MASK(priority)))
		return;
	va_start(ap, fmt);
	len = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (len < 0)
		return;
	if ((size_t)len >= sizeof(line)) {
		len = sizeof(line) - 1;
		line[len - 1] = '\n';
	}
	syslog_write(line, (size_t)len);
}
