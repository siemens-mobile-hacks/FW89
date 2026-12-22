/* SPDX-License-Identifier: MIT */
/*
 * fw89 httpd start [PORT] | start --tls [PORT] | stop | status: a test HTTP server on the
 * loopback address, serving one built-in page (httpd_page.h) for the browser's tests without a
 * network (doc/browser.md). It is what the emulator test (test/emu/browser_test.py) and the host
 * walk (test/host/ui) fetch:
 *   / and /index.html   the page
 *   /redirect           302 to /index.html
 *   anything else       404
 * A TLS record at the plain server (an https:// to its port) closes the connection at once.
 * Requests are read until the end of the headers (1 KiB at most) and answered with HTTP/1.0 and
 * Content-Length, then the connection is closed. With --tls every connection is TLS
 * (httpd_tls.c: debug images), for the browser's https:// to the phone itself. Serial lines
 * ("fw89 httpd ..."):
 *   httpd: listening 127.0.0.1:<port> [tls]
 *   httpd: running 127.0.0.1:<port> [tls] served <n>
 *   httpd: stopped (<n> served)
 * The server thread has its own stack and answers one connection at a time.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "httpd.h"
#include "httpd_page.h"

#define STACK_SIZE (16 * 1024)
#define TLS_STACK_SIZE (32 * 1024)
#define REQUEST_MAX 1024
#define IDLE_MS     5000

enum state { HTTPD_IDLE, HTTPD_STARTING, HTTPD_RUNNING };

struct conn {
	int fd;
	struct httpd_tls *tls; /* NULL for a plain connection */
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static enum state state;
static pthread_t thread;
static int listen_fd = -1;
static bool tls_mode;
static unsigned served;
static atomic_bool stop_flag;

/* The idle timeout exceeds the stop command's deadline. Check for stop between
   shorter waits, including during a TLS handshake. */
int httpd_wait_fd(int fd, short events) {
	struct pollfd pfd = {.fd = fd, .events = events};
	for (int left = IDLE_MS; left > 0 && !stop_flag; left -= 250) {
		int ret = poll(&pfd, 1, 250);
		if (ret)
			return ret;
	}
	return 0;
}

/* recv() and send() on the connection: through the TLS session when there is one. */
static ssize_t conn_recv(struct conn *c, void *buf, size_t len) {
	return c->tls ? httpd_tls_recv(c->tls, buf, len) : recv(c->fd, buf, len, 0);
}

static ssize_t conn_send(struct conn *c, const void *buf, size_t len) {
	return c->tls ? httpd_tls_send(c->tls, buf, len) : send(c->fd, buf, len, 0);
}

static void conn_close(struct conn *c) {
	if (c->tls)
		httpd_tls_close(c->tls);
	close(c->fd);
}

static const char NOT_FOUND[] = "<html><head><title>Not found</title></head>"
				"<body><h1>404 Not found</h1><p>No such page on this phone.</p></body></html>\n";

/* Reads the request's head: stops at the empty line, at REQUEST_MAX bytes, when the client
   closes or after IDLE_MS without its next byte. */
static void read_head(struct conn *c, char *buf) {
	size_t n = 0;

	/* A TLS session keeps the last record: the socket isn't readable while its bytes are
	   still unread, so the session's own wait (httpd_tls_recv) replaces the poll. */
	while (!stop_flag && n < REQUEST_MAX - 1 && (c->tls || httpd_wait_fd(c->fd, POLLIN) > 0)) {
		ssize_t r = conn_recv(c, buf + n, 1);

		if (r <= 0)
			break;
		/* A TLS record (0x16, its first byte) at the plain server: an https:// to this port.
		   Closed without a word, so the client fails its handshake at once. */
		if (n == 0 && (unsigned char)buf[0] == 0x16) {
			buf[0] = '\0';
			return;
		}
		n += (size_t)r;
		if (n >= 4 && !memcmp(buf + n - 4, "\r\n\r\n", 4))
			break;
	}
	buf[n] = '\0';
}

static void reply(struct conn *c, int status, const char *reason, const char *body,
                 const char *location) {
	char head[256];
	int hl, bl = (int)strlen(body);

	hl = snprintf(head, sizeof(head),
	              "HTTP/1.0 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
	              "Content-Length: %d\r\n%s%s%sConnection: close\r\n\r\n",
	              status, reason, bl, location ? "Location: " : "", location ? location : "",
	              location ? "\r\n" : "");
	if (conn_send(c, head, (size_t)hl) == hl)
		conn_send(c, body, (size_t)bl);
}

static void serve(struct conn *c) {
	char req[REQUEST_MAX], method[8], path[128];
	int status = 404;
	const char *body = NOT_FOUND, *reason = "Not Found", *location = NULL;

	read_head(c, req);
	if (stop_flag)
		return;
	if (sscanf(req, "%7s %127s", method, path) != 2 || strcmp(method, "GET")) {
		if (*req)
			reply(c, 400, "Bad Request", "<html><body>400</body></html>", NULL);
		return;
	}
	if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
		status = 200;
		reason = "OK";
		body = HTTPD_PAGE;
	} else if (!strcmp(path, "/redirect")) {
		status = 302;
		reason = "Found";
		location = "/index.html";
		body = "<html><body>Moved to /index.html</body></html>";
	}
	reply(c, status, reason, body, location);
	pthread_mutex_lock(&lock);
	served++;
	pthread_mutex_unlock(&lock);
}

static void *httpd_thread(void *arg) {
	struct sockaddr_in sa;
	struct pollfd pfd;
	socklen_t sl;
	struct conn c;
	int one = 1, flags;
	unsigned port = (unsigned)(uintptr_t)arg;

	c.fd = socket(AF_INET, SOCK_STREAM, 0);
	if (c.fd < 0)
		goto fail;
	setsockopt(c.fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = htons((uint16_t)port);
	if (bind(c.fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(c.fd, 1) < 0) {
		printf("httpd: FAIL bind 127.0.0.1:%u %d\n", port, errno);
		close(c.fd);
		goto fail;
	}
	flags = fcntl(c.fd, F_GETFL);
	fcntl(c.fd, F_SETFL, flags | O_NONBLOCK);
	sl = sizeof(sa);
	getsockname(c.fd, (struct sockaddr *)&sa, &sl);
	port = (unsigned)ntohs(sa.sin_port);
	pthread_mutex_lock(&lock);
	listen_fd = c.fd;
	served = 0;
	state = HTTPD_RUNNING;
	pthread_mutex_unlock(&lock);
	printf("httpd: listening 127.0.0.1:%u%s\n", port, tls_mode ? " tls" : "");
	fflush(stdout);
	pfd.fd = c.fd;
	pfd.events = POLLIN;
	while (!stop_flag) {
		if (poll(&pfd, 1, 500) <= 0)
			continue;
		c.fd = accept(pfd.fd, NULL, NULL);
		if (c.fd < 0)
			continue;
		/* The socket doesn't inherit O_NONBLOCK: httpd_tls_accept() sets it for its
		   handshake, and keeps it. */
		c.tls = tls_mode ? httpd_tls_accept(c.fd) : NULL;
		if (c.tls || !tls_mode) {
			serve(&c);
			conn_close(&c);
		} else {
			close(c.fd);
		}
	}
	pthread_mutex_lock(&lock);
	unsigned total = served;
	close(listen_fd);
	listen_fd = -1;
	state = HTTPD_IDLE;
	pthread_mutex_unlock(&lock);
	printf("httpd: stopped (%u served)\n", total);
	fflush(stdout);
	return NULL;
fail:
	pthread_mutex_lock(&lock);
	state = HTTPD_IDLE;
	pthread_mutex_unlock(&lock);
	return NULL;
}

int httpd_start(unsigned port, bool tls) {
	pthread_attr_t attr;
	enum state now = HTTPD_STARTING;
	int ret;

	pthread_mutex_lock(&lock);
	if (state != HTTPD_IDLE) {
		pthread_mutex_unlock(&lock);
		return -EADDRINUSE;
	}
	state = HTTPD_STARTING;
	tls_mode = tls;
	stop_flag = false;
	pthread_mutex_unlock(&lock);
	if (tls)
		httpd_tls_trust();
	pthread_attr_init(&attr);
	/* Mbed TLS's server handshake needs more than the page. */
	pthread_attr_setstacksize(&attr, tls ? TLS_STACK_SIZE : STACK_SIZE);
	ret = pthread_create(&thread, &attr, httpd_thread, (void *)(uintptr_t)port);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		pthread_mutex_lock(&lock);
		state = HTTPD_IDLE;
		pthread_mutex_unlock(&lock);
		return -ret;
	}
	pthread_detach(thread);
	/* The thread binds before it returns to its loop; give it a moment. */
	for (int i = 0; i < 100; i++) {
		pthread_mutex_lock(&lock);
		now = state;
		pthread_mutex_unlock(&lock);
		if (now != HTTPD_STARTING)
			break;
		usleep(20000);
	}
	return now == HTTPD_RUNNING ? 0 : -EADDRINUSE;
}

int httpd_stop(void) {
	pthread_mutex_lock(&lock);
	if (state != HTTPD_RUNNING) {
		pthread_mutex_unlock(&lock);
		return -ENOTCONN;
	}
	stop_flag = true;
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < 150; i++) {
		pthread_mutex_lock(&lock);
		bool stopped = state != HTTPD_RUNNING;
		pthread_mutex_unlock(&lock);
		if (stopped)
			return 0;
		usleep(20000);
	}
	return -ETIMEDOUT;
}

int httpd_status(unsigned *port, bool *tls, unsigned *count) {
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	int ret = -ENOTCONN;

	pthread_mutex_lock(&lock);
	*count = served;
	*tls = tls_mode;
	*port = 0;
	if (listen_fd >= 0 && getsockname(listen_fd, (struct sockaddr *)&sa, &sl) == 0) {
		*port = (unsigned)ntohs(sa.sin_port);
		ret = 0;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

int httpd_cmd(int argc, char *argv[]) {
	unsigned port, count;
	bool tls;

	if (argc == 2 && !strcmp(argv[1], "stop")) {
		if (httpd_stop() == 0)
			return 0;
		printf("httpd: not running\n");
		return -1;
	}
	if (argc == 2 && !strcmp(argv[1], "status")) {
		if (httpd_status(&port, &tls, &count) < 0) {
			printf("httpd: stopped\n");
			return 0;
		}
		printf("httpd: running 127.0.0.1:%u %sserved %u\n", port, tls ? "tls " : "", count);
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[1], "start")) {
		char **args = argv + 2;

		tls = argc >= 3 && !strcmp(args[0], "--tls");
		args += tls;
		argc -= (int)(args - argv);
		if (argc > 1 || (argc == 1 && strchr(args[0], '-'))) {
			printf("httpd: usage: httpd [start [PORT]] | start --tls [PORT] | stop | status\n");
			return -1;
		}
		port = argc == 1 ? (unsigned)strtoul(args[0], NULL, 10)
		       : tls        ? HTTPD_TLS_DEFAULT_PORT
		                    : HTTPD_DEFAULT_PORT;
		if (port > 65535) {
			printf("httpd: bad port\n");
			return -1;
		}
		if (httpd_start(port, tls) == 0)
			return 0;
		printf("httpd: FAIL already running, no memory, or TLS outside debug builds\n");
		return -1;
	}
	printf("httpd: usage: httpd [start [PORT]] | start --tls [PORT] | stop | status\n");
	return -1;
}
