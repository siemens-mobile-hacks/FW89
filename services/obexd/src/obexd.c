/* SPDX-License-Identifier: MIT */
/*
 * obexd: lib/obex's link on the serial port (doc/obex.md). The port is /dev/ttyS0, the same UART
 * as /dev/console; the console is switched to raw input so that the link sees every byte and
 * echoes itself, as the stock firmware's AT interpreter does. Output keeps the console's
 * LF -> CR LF translation in AT mode (the link's CR LF is written as LF) and goes out untouched
 * in OBEX mode.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <sys/stat.h>
#include <syslog.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <obex/link.h>
#include <obex/packet.h>
#include <obex/server.h>
#include <platform/accessory.h>
#include <platform/board.h>
#include <platform/console.h>
#include <platform/cpu.h>
#include <platform/paths.h>
#include <platform/rtc.h>

#include <obexd/obexd.h>

#include "session.h"

#define PORT "/dev/ttyS0"
/* The stock switches about 44 ms after its answer to AT+IPR has left (doc/hw/usart-speed.md). */
#define SWITCH_DELAY_MS 40
/* Check for cable loss during OBEX and at negotiated UART speeds. */
#define CABLE_POLL_MS 500
/* The debug command thread measured 7.8 KiB at its peak serving OBEX (test/emu/obex_test.py). */
#define THREAD_STACK 16384

/* AT+IPR=? on the stock NewSGold firmware without the 0 (doc/hw/usart-speed.md), then the faster
   speeds USB serial adapters make (D129). One list for both families. */
static const uint32_t speed_list[] = {1200,    2400,    4800,    9600,    19200,   38400,
                                      57600,   115200,  200000,  230400,  400000,  460800,
                                      526600,  614400,  737300,  812500,  921600,  1228800,
                                      1500000, 1625000, 2000000, 3000000, 3250000};

static const struct obex_root roots[PLATFORM_DRIVES] = {
        [PLATFORM_DRIVE_DATA] = {"Data", "/data", "W", ""},
        [PLATFORM_DRIVE_CACHE] = {"Cache", "/cache", "W", ""},
        [PLATFORM_DRIVE_CONFIG] = {"Config", "/config", "W", ""},
        [PLATFORM_DRIVE_APPS] = {"Apps", "/app", "R", "R"}, /* the installed packages (D111), to read */
        [PLATFORM_DRIVE_CARD] = {"MMCard", "/card", "RW", "R"},
};
_Static_assert(PLATFORM_DRIVE_DATA == 0, "queries without a partition ask about the first root");

/* The last request that failed on the file system; pending until it is printed, which waits for
   the log to be unmuted after the session. */
static struct {
	pthread_mutex_t lock;
	int have, pending;
	char op[8];
	char path[OBEX_PATH_MAX];
	int err;
	uint8_t rsp;
} last = {.lock = PTHREAD_MUTEX_INITIALIZER};

static struct {
	int fd;
	struct termios cooked, raw;
	char model[8];
	struct obex_server server;
	struct obex_link link;
	atomic_bool ready, serial_detached;
	atomic_uint serial_reads;
#ifdef FW89_DIAGNOSTICS
	atomic_bool binary;
#endif
	int held_cr;
	struct session session;
	bool muted, awake, begun; /* the session's state as apply() left it */
	atomic_bool taken;
	struct {
		uint32_t ms, lines, sleeps;
		struct platform_console_stats port;
	} begin;
	uint32_t at_count;
	char line[OBEX_LINE_MAX + 1];
	uint8_t buf[256]; /* read from the port, from off to len not yet given to the link */
	size_t off, len;
	uint32_t speeds[sizeof(speed_list) / sizeof(speed_list[0])];
	size_t nspeeds;
	uint32_t cable_ms;
	int wake[2]; /* obexd_wake() */
	atomic_bool wake_pending;
} g = {.fd = -1, .wake = {-1, -1}};

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static int space(void *ctx, const char *path, uint64_t *total, uint64_t *avail) {
	struct statfs st;

	(void)ctx;
	if (statfs(path, &st) < 0 || st.f_blocks == 0)
		return -1;
	*total = (uint64_t)st.f_blocks * (uint64_t)st.f_bsize;
	*avail = (uint64_t)st.f_bavail * (uint64_t)st.f_bsize;
	return 0;
}

static const char *errno_name(int err, char *buf, size_t size) {
	static const struct {
		int err;
		const char *name;
	} names[] = {
	        {EPERM, "EPERM"},   {ENOENT, "ENOENT"},   {EIO, "EIO"},         {ENXIO, "ENXIO"},
	        {EBADF, "EBADF"},   {ENOMEM, "ENOMEM"},   {EACCES, "EACCES"},   {EBUSY, "EBUSY"},
	        {EEXIST, "EEXIST"}, {EXDEV, "EXDEV"},     {ENODEV, "ENODEV"},   {ENOTDIR, "ENOTDIR"},
	        {EISDIR, "EISDIR"}, {EINVAL, "EINVAL"},   {EMFILE, "EMFILE"},   {EFBIG, "EFBIG"},
	        {ENOSPC, "ENOSPC"}, {EROFS, "EROFS"},     {ENAMETOOLONG, "ENAMETOOLONG"},
	        {ENOTEMPTY, "ENOTEMPTY"}, {EILSEQ, "EILSEQ"}, {ETIMEDOUT, "ETIMEDOUT"},
	};

	if (err == 0)
		return "no errno";
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (names[i].err == err)
			return names[i].name;
	snprintf(buf, size, "errno %d", err);
	return buf;
}

static void on_failed(void *ctx, const char *op, const char *path, int err, uint8_t rsp) {
	(void)ctx;
	pthread_mutex_lock(&last.lock);
	snprintf(last.op, sizeof(last.op), "%s", op);
	snprintf(last.path, sizeof(last.path), "%s", path);
	last.err = err;
	last.rsp = rsp;
	last.have = last.pending = 1;
	pthread_mutex_unlock(&last.lock);
}

int obexd_last_failure(char *buf, size_t size) {
	char num[16];
	int have;

	pthread_mutex_lock(&last.lock);
	have = last.have;
	if (have)
		snprintf(buf, size, "%s %s failed: %s (%s)", last.op, last.path,
		         errno_name(last.err, num, sizeof(num)), obex_rsp_name(last.rsp));
	last.pending = 0;
	pthread_mutex_unlock(&last.lock);
	return have;
}

/* The failure the muted log couldn't show, once it shows again. */
static void print_failure(void) {
	char line[OBEX_PATH_MAX + 64];

	if (!last.pending || !obexd_last_failure(line, sizeof(line)))
		return;
	printf("obex: %s\n", line);
	fflush(stdout);
}

static void put(const uint8_t *p, size_t n) {
	while (n > 0) {
		ssize_t w = write(g.fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		p += w;
		n -= (size_t)w;
	}
}

static void flush_cr(void) {
	if (g.held_cr) {
		g.held_cr = 0;
		put((const uint8_t *)"\r", 1);
	}
}

static void port_write(void *ctx, const uint8_t *p, size_t n) {
	size_t start = 0;

	(void)ctx;
	if (g.link.mode != OBEX_LINK_AT) {
		flush_cr();
		put(p, n);
		return;
	}
	/* With a USB plug the UART hears its own terminal echo. The session
	 * takes its own mute before an AT reply and must still send it. */
	if (!g.session.muted && platform_console_muted()) {
		g.held_cr = false;
		return;
	}
	/* ONLCR turns LF into CR LF: a CR in front of an LF is left out, also across writes. */
	if (n > 0 && g.held_cr) {
		g.held_cr = 0;
		if (p[0] != '\n')
			put((const uint8_t *)"\r", 1);
	}
	for (size_t i = 0; i < n; i++) {
		if (p[i] != '\r')
			continue;
		if (i + 1 == n) {
			put(p + start, i - start);
			g.held_cr = 1;
			return;
		}
		if (p[i + 1] == '\n') {
			put(p + start, i - start);
			start = i + 1;
		}
	}
	put(p + start, n - start);
}

static void port_data_mode(void *ctx, int on) {
	(void)ctx;
	flush_cr();
	tcsetattr(g.fd, TCSADRAIN, on ? &g.raw : &g.cooked);
}

/* After the answer: the port to the new speed once it has left, as the stock does. The termios
   of both modes carry it, so a later mode change keeps it. */
static void port_speed(void *ctx, uint32_t baud) {
	(void)ctx;
	flush_cr();
	tcdrain(g.fd);
	usleep(SWITCH_DELAY_MS * 1000);
	cfsetspeed(&g.cooked, baud);
	cfsetspeed(&g.raw, baud);
	tcsetattr(g.fd, TCSANOW, g.link.mode == OBEX_LINK_AT ? &g.cooked : &g.raw);
}

/* The listed speeds that the UART makes within 1 % at this clock. */
static void pick_speeds(void) {
	g.nspeeds = 0;
	for (size_t i = 0; i < sizeof(speed_list) / sizeof(speed_list[0]); i++) {
		uint32_t want = speed_list[i];
		uint32_t rate = platform_console_rate(want);

		if (rate >= want - want / 100 && rate <= want + want / 100)
			g.speeds[g.nspeeds++] = want;
	}
}

/* Two readings in a row without a cable end the session (D128). */
static int check_cable(uint32_t now) {
	if (g.link.speed == g.link.cfg.baud && g.link.mode == OBEX_LINK_AT) {
		session_cable(&g.session, false);
		return -1;
	}
	if (now - g.cable_ms >= CABLE_POLL_MS) {
		g.cable_ms = now;
		if (session_cable(&g.session, accessory_detect() == ACCESSORY_NONE)) {
			obex_link_unplugged(&g.link);
			return -1;
		}
	}
	return (int)(CABLE_POLL_MS - (now - g.cable_ms));
}

/* The count of deep sleeps, which RAM images and the SGOLD phones' don't have. */
static uint32_t sleeps(void) {
	struct cpu_sleep_stats z = {0};
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_stats(&z);
#endif
	return z.sleeps + z.early;
}

/* One line for the log when a dialogue is over: what the port saw, for a report from a phone. */
static void log_session(uint32_t now) {
	struct platform_console_stats c;

	platform_console_stats(&c);
	/* Not printf(): the debug command thread's own lines stay out of the log. */
	syslog(LOG_INFO,
	        "obex: port free after %lu ms, lines=%02x/%02x rx=%lu tx=%lu overrun=%lu framing=%lu "
	        "sleeps=%lu\n",
	        (unsigned long)(now - g.begin.ms), (unsigned)g.begin.lines, (unsigned)accessory_lines(),
	        (unsigned long)(c.rx - g.begin.port.rx), (unsigned long)(c.tx - g.begin.port.tx),
	        (unsigned long)(c.overrun - g.begin.port.overrun),
	        (unsigned long)(c.framing - g.begin.port.framing),
	        (unsigned long)(sleeps() - g.begin.sleeps));
}

/* Brings the console, the clock and the USB side in line with the session. The clock's log lines
   fall within the mute. */
static void apply(uint32_t now) {
	bool taken = g.session.awake && !g.awake;

	if (g.session.muted && !g.muted) {
		g.muted = true;
		platform_console_mute(1);
	}
	if (g.session.awake != g.awake) {
		g.awake = g.session.awake;
		atomic_store(&g.taken, g.awake);
		cpu_request(CPU_CLIENT_SERIAL, g.awake ? CPU_LEVEL_52M : CPU_LEVEL_6M5);
	}
	if (taken && !g.begun) {
		platform_console_flush();
		g.begun = true;
		g.begin.ms = now;
		g.begin.lines = accessory_lines();
		g.begin.sleeps = sleeps();
		platform_console_stats(&g.begin.port);
	}
	if (!g.session.muted && g.muted) {
		g.muted = false;
		platform_console_mute(0);
		if (g.begun)
			log_session(now);
		g.begun = false;
		print_failure();
	}
}

static uint16_t max_packet(const char *board) {
	/* What the stock firmware offers in CONNECT: S75 0x2010, EL71 0x200B. The
	 * C81's isn't read: the smaller (doc/hw/board-c81.md, "Not proven"). */
	return strcmp(board, "s75") == 0 ? 0x2010 : 0x200B;
}

int obexd_init(const char *board) {
	static struct obex_server_config scfg;
	struct obex_link_config lcfg;
	struct termios t;
	size_t i;

	if (g.ready)
		return 0;
	g.fd = open(PORT, O_RDWR | O_CLOEXEC);
	if (g.fd < 0)
		return -errno;
	if (tcgetattr(g.fd, &t) < 0) {
		int err = -errno;
		close(g.fd);
		g.fd = -1;
		return err;
	}
	t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ECHOE | ECHOK | ECHONL | ISIG | IEXTEN);
	t.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IGNCR | IXON | IXOFF);
	t.c_oflag |= OPOST | ONLCR;
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	g.cooked = t;
	g.raw = t;
	g.raw.c_oflag &= ~(tcflag_t)OPOST;
	tcsetattr(g.fd, TCSANOW, &g.cooked);

	for (i = 0; board[i] && i + 1 < sizeof(g.model); i++)
		g.model[i] = (char)(board[i] >= 'a' && board[i] <= 'z' ? board[i] - 'a' + 'A' : board[i]);
	g.model[i] = 0;

	pick_speeds();
	scfg = (struct obex_server_config){
	        .roots = roots,
	        .nroots = sizeof(roots) / sizeof(roots[0]),
	        .max_packet = max_packet(board),
	        .body_chunk = 8192,
	        .listing_max = 64 * 1024,
	        .ops = {.space = space, .failed = on_failed, .local_time = rtc_local},
	};
	obex_server_init(&g.server, &scfg);
	lcfg = (struct obex_link_config){
	        .ident = {"SIEMENS", g.model, "FW89", NULL},
	        .server = &g.server,
	        .ops = {.write = port_write, .data_mode = port_data_mode, .speed = port_speed},
	        .baud = cfgetospeed(&t) ? (uint32_t)cfgetospeed(&t) : 115200,
	        .speeds = g.speeds,
	        .nspeeds = g.nspeeds,
	};
	if (obex_link_init(&g.link, &lcfg) < 0) {
		obex_server_free(&g.server);
		tcsetattr(g.fd, TCSANOW, &t);
		close(g.fd);
		g.fd = -1;
		return -ENOMEM;
	}
	if (pipe(g.wake) == 0) {
		fcntl(g.wake[0], F_SETFL, O_NONBLOCK);
		fcntl(g.wake[1], F_SETFL, O_NONBLOCK);
	}
	g.ready = 1;
	return 0;
}

/* Serves the port until a console line arrives (1, in g.line), timeout_ms passes (0; -1 waits
   for ever) or the port fails (-1). */
static int serve(int timeout_ms) {
	uint32_t start = now_ms();

	if (!g.ready)
		return -1;
	for (;;) {
		struct pollfd pfd[2] = {{.fd = g.fd, .events = POLLIN},
		                        {.fd = g.wake[0], .events = POLLIN}};
		uint32_t now = now_ms();
		int wait, ret;

		if (atomic_exchange(&g.serial_detached, false)) {
			g.off = g.len = 0;
			session_cable(&g.session, false);
			obex_link_unplugged(&g.link);
			session_end(&g.session);
			apply(now);
		}
		while (g.off < g.len) {
			const char *line;
			/* Muted before the link echoes and answers: a log line written between them
			   would break the tool's dialogue. */
			session_at(&g.session, obex_link_at_coming(&g.link, g.buf + g.off, g.len - g.off), now);
			apply(now);
			g.off += obex_link_input(&g.link, g.buf + g.off, g.len - g.off, now_ms(), &line);
			flush_cr();
			g.session.input_ms = now_ms(); /* a long request isn't a silent PC */
			if (line) {
				snprintf(g.line, sizeof(g.line), "%s", line);
				session_end(&g.session);
				apply(now_ms());
				return 1;
			}
		}
		now = now_ms();
		wait = obex_link_poll(&g.link, now);
		{
			int cable = check_cable(now);
			wait = cable >= 0 && (wait < 0 || cable < wait) ? cable : wait;
		}
		if (g.link.at_count != g.at_count) {
			g.at_count = g.link.at_count;
			session_command(&g.session, now);
		}
		{
			int quiet = session_poll(&g.session, g.link.mode != OBEX_LINK_AT, now);
			wait = quiet >= 0 && (wait < 0 || quiet < wait) ? quiet : wait;
		}
		apply(now);
		if (timeout_ms >= 0) {
			int left = timeout_ms - (int)(now - start);
			if (left <= 0)
				return 0;
			wait = wait < 0 || left < wait ? left : wait;
		}
		ret = poll(pfd, 2, wait);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (ret == 0)
			continue;
		if (pfd[1].revents) {
			char drain[16];
			/* Drained before the flag clears (as telephony's status thread). */
			while (read(g.wake[0], drain, sizeof(drain)) > 0)
				;
			atomic_store(&g.wake_pending, false);
			return 0;
		}
		ssize_t n = read(g.fd, g.buf, sizeof(g.buf));
		if (n < 0) {
			if (errno == EINTR || errno == EAGAIN)
				continue;
			return -1;
		}
		if (n > 0) {
			atomic_fetch_add_explicit(&g.serial_reads, 1, memory_order_relaxed);
			session_input(&g.session, now_ms());
		}
		g.off = 0;
		g.len = (size_t)n;
	}
}

void obexd_wake(void) {
	if (g.wake[1] >= 0 && !atomic_exchange(&g.wake_pending, true))
		(void)!write(g.wake[1], "", 1);
}

unsigned obexd_serial_reads(void) {
	return atomic_load_explicit(&g.serial_reads, memory_order_relaxed);
}

bool obexd_session(void) {
	return atomic_load(&g.taken);
}

void obexd_serial_detached(void) {
	if (g.ready) {
		atomic_store(&g.serial_detached, true);
		obexd_wake();
	}
}

int obexd_readline(char *buf, size_t size, int timeout_ms) {
	int ret = serve(timeout_ms);
	if (ret > 0)
		snprintf(buf, size, "%s", g.line);
	return ret;
}

int obexd_wait_line(int timeout_ms) {
	return serve(timeout_ms) > 0;
}

static void *thread_main(void *arg) {
	(void)arg;
	while (serve(-1) >= 0) {
	}
	return NULL;
}

int obexd_start_thread(void) {
	pthread_attr_t attr;
	pthread_t thread;
	int ret;

	if (!g.ready)
		return -ENODEV;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, THREAD_STACK);
	ret = pthread_create(&thread, &attr, thread_main, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0)
		return -ret;
	pthread_detach(thread);
	return 0;
}

#ifdef FW89_DIAGNOSTICS
bool obexd_binary_active(void) {
	return atomic_load(&g.binary);
}

void obexd_binary(void (*serve_port)(int,const uint32_t*,size_t),bool negotiate) {
	if (!g.ready)
		return;
	session_command(&g.session, now_ms());
	apply(now_ms());
	port_data_mode(NULL, 1);
	atomic_store(&g.binary, true);
	serve_port(g.fd,negotiate ? g.speeds : NULL,g.nspeeds);
	tcflush(g.fd,TCIFLUSH);
	atomic_store(&g.binary, false);
	g.off = g.len = 0;
	port_data_mode(NULL, 0);
	obex_link_unplugged(&g.link);
	session_end(&g.session);
	apply(now_ms());
}
#endif
