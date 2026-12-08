/* SPDX-License-Identifier: MIT */
/*
 * fw89 httpd start [PORT] | stop | status: a test HTTP server on the loopback address, serving
 * one built-in page (httpd_page.h) for the browser's tests without a network (doc/browser.md).
 * It is what the emulator test (test/emu/browser_test.py) and the host walk (test/host/ui) fetch:
 *   / and /index.html   the page
 *   /redirect           302 to /index.html
 *   anything else       404
 * Requests are read until the end of the headers (1 KiB at most) and answered with HTTP/1.0 and
 * Content-Length, then the connection is closed. Serial lines ("fw89 httpd ..."):
 *   httpd: listening 127.0.0.1:<port>
 *   httpd: running 127.0.0.1:<port> served <n>
 *   httpd: stopped (<n> served)
 * The server thread has its own stack and answers one connection at a time.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "httpd.h"
#include "httpd_page.h"

#define STACK_SIZE (16 * 1024)
#define REQUEST_MAX 1024
#define IDLE_MS     5000

enum state { HTTPD_IDLE, HTTPD_STARTING, HTTPD_RUNNING };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static enum state state;
static pthread_t thread;
static int listen_fd = -1;
static unsigned served;
static volatile bool stop_flag;

static const char NOT_FOUND[] = "<html><head><title>Not found</title></head>"
				"<body><h1>404 Not found</h1><p>No such page on this phone.</p></body></html>\n";

/* Reads the request's head: stops at the empty line, at REQUEST_MAX bytes, when the client
   closes or after IDLE_MS without its next byte. */
static void read_head(int fd, char *buf) {
	struct pollfd pfd = {.fd = fd, .events = POLLIN};
	size_t n = 0;

	while (n < REQUEST_MAX - 1 && poll(&pfd, 1, IDLE_MS) > 0) {
		ssize_t r = recv(fd, buf + n, 1, 0);

		if (r <= 0)
			break;
		n += (size_t)r;
		if (n >= 4 && !memcmp(buf + n - 4, "\r\n\r\n", 4))
			break;
	}
	buf[n] = '\0';
}

static void reply(int fd, int status, const char *reason, const char *body, const char *location) {
	char head[256];
	int hl, bl = (int)strlen(body);

	hl = snprintf(head, sizeof(head),
	              "HTTP/1.0 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
	              "Content-Length: %d\r\n%s%s%sConnection: close\r\n\r\n",
	              status, reason, bl, location ? "Location: " : "", location ? location : "",
	              location ? "\r\n" : "");
	if (send(fd, head, (size_t)hl, 0) == hl)
		send(fd, body, (size_t)bl, 0);
}

static void serve(int fd) {
	char req[REQUEST_MAX], method[8], path[128];
	int status = 404;
	const char *body = NOT_FOUND, *reason = "Not Found", *location = NULL;

	read_head(fd, req);
	if (sscanf(req, "%7s %127s", method, path) != 2 || strcmp(method, "GET")) {
		if (*req)
			reply(fd, 400, "Bad Request", "<html><body>400</body></html>", NULL);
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
	reply(fd, status, reason, body, location);
	pthread_mutex_lock(&lock);
	served++;
	pthread_mutex_unlock(&lock);
}

static void *httpd_thread(void *arg) {
	struct sockaddr_in sa;
	struct pollfd pfd;
	socklen_t sl;
	int fd, one = 1, flags;
	unsigned port = (unsigned)(uintptr_t)arg;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		goto fail;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = htons((uint16_t)port);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 1) < 0) {
		printf("httpd: FAIL bind 127.0.0.1:%u %d\n", port, errno);
		close(fd);
		goto fail;
	}
	flags = fcntl(fd, F_GETFL);
	fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	sl = sizeof(sa);
	getsockname(fd, (struct sockaddr *)&sa, &sl);
	port = (unsigned)ntohs(sa.sin_port);
	pthread_mutex_lock(&lock);
	listen_fd = fd;
	served = 0;
	state = HTTPD_RUNNING;
	pthread_mutex_unlock(&lock);
	printf("httpd: listening 127.0.0.1:%u\n", port);
	fflush(stdout);
	pfd.fd = fd;
	pfd.events = POLLIN;
	while (!stop_flag) {
		if (poll(&pfd, 1, 500) <= 0)
			continue;
		fd = accept(pfd.fd, NULL, NULL);
		if (fd < 0)
			continue;
		serve(fd);
		close(fd);
	}
	pthread_mutex_lock(&lock);
	close(listen_fd);
	listen_fd = -1;
	state = HTTPD_IDLE;
	pthread_mutex_unlock(&lock);
	printf("httpd: stopped (%u served)\n", served);
	fflush(stdout);
	return NULL;
fail:
	pthread_mutex_lock(&lock);
	state = HTTPD_IDLE;
	pthread_mutex_unlock(&lock);
	return NULL;
}

int httpd_start(unsigned port) {
	pthread_attr_t attr;
	enum state now = HTTPD_STARTING;
	int ret;

	pthread_mutex_lock(&lock);
	if (state != HTTPD_IDLE) {
		pthread_mutex_unlock(&lock);
		return -EADDRINUSE;
	}
	state = HTTPD_STARTING;
	stop_flag = false;
	pthread_mutex_unlock(&lock);
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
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

int httpd_status(unsigned *port, unsigned *count) {
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	int fd, ret = -ENOTCONN;

	pthread_mutex_lock(&lock);
	fd = listen_fd;
	*count = served;
	pthread_mutex_unlock(&lock);
	*port = 0;
	if (fd >= 0 && getsockname(fd, (struct sockaddr *)&sa, &sl) == 0) {
		*port = (unsigned)ntohs(sa.sin_port);
		ret = 0;
	}
	return ret;
}

int httpd_cmd(int argc, char *argv[]) {
	unsigned port, count;

	if (argc == 2 && !strcmp(argv[1], "stop")) {
		if (httpd_stop() == 0)
			return 0;
		printf("httpd: not running\n");
		return -1;
	}
	if (argc == 2 && !strcmp(argv[1], "status")) {
		if (httpd_status(&port, &count) < 0) {
			printf("httpd: stopped\n");
			return 0;
		}
		printf("httpd: running 127.0.0.1:%u served %u\n", port, count);
		return 0;
	}
	if (argc == 1 || (argc == 2 && !strcmp(argv[1], "start")) ||
	        (argc == 3 && !strcmp(argv[1], "start"))) {
		port = argc == 3 ? (unsigned)strtoul(argv[2], NULL, 10) : HTTPD_DEFAULT_PORT;
		if (port > 65535) {
			printf("httpd: bad port\n");
			return -1;
		}
		if (httpd_start(port) == 0)
			return 0;
		printf("httpd: FAIL already running or no memory\n");
		return -1;
	}
	printf("httpd: usage: httpd [start [PORT]] | stop | status\n");
	return -1;
}
