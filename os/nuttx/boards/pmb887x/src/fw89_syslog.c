/* SPDX-License-Identifier: MIT */
/*
 * The syslog channel (hal_log's lines and NuttX's own) once the console exists: each message, one
 * buffer with CONFIG_SYSLOG_BUFFER, is one write() to /dev/console, the serial driver that stdio
 * writes through too. Its transmit lock keeps every write whole, so no line of one thread lands
 * inside another's, and it puts the CR before each LF (ONLCR) as it does for stdio.
 *
 * NuttX's own channels don't do that: the default one writes a character at a time with up_putc,
 * beside the driver, and the console channel (syslog_device.c) writes a line's text and its
 * CR LF in two writes, with the driver's CR on top. Before this channel is registered, and from
 * interrupt context, the default's up_putc remains (pmb887x_serial.c adds the CR).
 */
#include <nuttx/config.h>

#include <fcntl.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/fs/fs.h>
#include <nuttx/syslog/syslog.h>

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

static ssize_t force_write(FAR syslog_channel_t *channel, FAR const char *buf, size_t len) {
	(void)channel;
	for (size_t i = 0; i < len; i++)
		up_putc(buf[i]);
	return (ssize_t)len;
}

static int force_putc(FAR syslog_channel_t *channel, int ch) {
	(void)channel;
	up_putc(ch);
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
};

static syslog_channel_t g_channel = {.sc_ops = &g_ops};

void fw89_syslog_initialize(void) {
	int ret = file_open(&g_console, CONSOLE_PATH, O_WRONLY);

	if (ret < 0) {
		syslog(LOG_ERR, "syslog: " CONSOLE_PATH " %d, characters stay unlocked\n", ret);
		return;
	}
	syslog_channel_register(&g_channel);
}
