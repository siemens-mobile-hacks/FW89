/* SPDX-License-Identifier: MIT */
/*
 * apps/browser/fetch.c on the host: one GET against a server of this test's own (every answer
 * shape the client copes with) and against the phone's test server (services/init/src/httpd.c),
 * with ASan and UBSan.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "fetch.h"
#include "httpd.h"
#include "httpd_page.h"
#include "url.h"

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

/* --- a server with canned answers ------------------------------------------------------------ */

enum answer {
	A_LENGTH,    /* Content-Length */
	A_CHUNKED,   /* Transfer-Encoding: chunked */
	A_REDIRECT,  /* 302 with Location */
	A_NOT_FOUND, /* 404 */
	A_CLOSE,     /* HTTP/1.0, no length: to the end of the connection */
	A_BIG,       /* 80 KiB: more than the browser keeps */
	A_GARBAGE,   /* not HTTP at all */
	A_COUNT
};

static int listen_fd = -1;
static pthread_t server;
static volatile int answer_for = A_LENGTH;
static volatile int served;
static volatile int hold_ms; /* A_CLOSE: wait before closing, to exercise the timeout */

static const char BODY[] = "<html><body><p>Hello, <b>phone</b>!</p></body></html>";

static void send_all(int fd, const char *p, size_t len) {
	while (len) {
		ssize_t n = send(fd, p, len, 0);

		if (n <= 0)
			return;
		p += n;
		len -= (size_t)n;
	}
}

static void say(int fd, const char *s) {
	send_all(fd, s, strlen(s));
}

static void answer(int fd) {
	char head[512], req[2048];
	ssize_t n;
	int a = answer_for;

	served++;
	n = recv(fd, req, sizeof(req) - 1, 0);

	if (n > 0)
		req[n] = '\0';
	else
		req[0] = '\0';
	switch (a) {
		case A_LENGTH:
			n = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
			              "Content-Length: %zu\r\nConnection: close\r\n\r\n", strlen(BODY));
			send_all(fd, head, (size_t)n);
			send_all(fd, BODY, strlen(BODY));
			break;
		case A_CHUNKED:
			say(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
			say(fd, "C\r\n<html><body>\r\n");
			say(fd, "E\r\n<p>phone!</p>\n\r\n");
			say(fd, "7\r\n</body>\r\n0\r\n\r\n");
			break;
		case A_REDIRECT:
			say(fd, "HTTP/1.1 302 Found\r\nLocation: /index.html\r\nContent-Length: 0\r\n\r\n");
			break;
		case A_NOT_FOUND:
			say(fd, "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\nContent-Length: 9\r\n\r\n"
			             "not found");
			break;
		case A_CLOSE:
			say(fd, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n");
			send_all(fd, BODY, strlen(BODY));
			if (hold_ms)
				usleep((useconds_t)hold_ms * 1000);
			break;
		case A_BIG: {
			n = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Length: 81920\r\n\r\n");
			send_all(fd, head, (size_t)n);
			for (int i = 0; i < 81920; i += 1024) {
				char piece[1024];

				memset(piece, 'a' + (i / 1024) % 26, sizeof(piece));
				send_all(fd, piece, sizeof(piece));
			}
			break;
		}
		case A_GARBAGE:
			say(fd, "Just some text, no HTTP here.\n");
			break;
		default:
			break;
	}
	close(fd);
}

static void *serve(void *arg) {
	(void)arg;
	for (;;) {
		int fd = accept(listen_fd, NULL, NULL);

		if (fd < 0)
			return NULL;
		answer(fd);
	}
}

static unsigned server_start(void) {
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);

	listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(listen_fd, (struct sockaddr *)&sa, sizeof(sa));
	listen(listen_fd, 4);
	getsockname(listen_fd, (struct sockaddr *)&sa, &sl);
	pthread_create(&server, NULL, serve, NULL);
	return ntohs(sa.sin_port);
}

static void server_stop(void) {
	shutdown(listen_fd, SHUT_RDWR);
	close(listen_fd);
	pthread_join(server, NULL);
}

/* --- the client ------------------------------------------------------------------------------- */

static struct fetch_result res;
static struct fetch_progress last_progress;

static int get(enum answer a, unsigned port, const char *path) {
	struct url u;
	char text[64];
	fetch *f;
	int err, r;

	snprintf(text, sizeof(text), "http://127.0.0.1:%u%s", port, path);
	CHECK(url_parse(&u, text) == 0);
	answer_for = a;
	served = 0;
	f = fetch_start(&u, 0, &err);
	if (!f) {
		fprintf(stderr, "fetch_start: %d\n", err);
		failures++;
		return err;
	}
	for (;;) {
		fetch_get(f, &last_progress);
		if (last_progress.finished)
			break;
		usleep(2000);
	}
	r = fetch_finish(f, &res);
	CHECK(served == 1);
	return r;
}

static void test_answers(void) {
	unsigned port = server_start();

	CHECK(get(A_LENGTH, port, "/x?y=1") == 0);
	CHECK(res.status == 200);
	CHECK(!strcmp(res.reason, "OK"));
	CHECK(!strcmp(res.content_type, "text/html; charset=utf-8"));
	CHECK(res.content_length == strlen(BODY));
	CHECK(res.len == strlen(BODY) && !strcmp(res.body, BODY));
	CHECK(!res.chunked && !res.truncated && !res.no_body);
	CHECK(last_progress.total == strlen(BODY));
	CHECK(last_progress.bytes == strlen(BODY));
	free(res.body);

	CHECK(get(A_CHUNKED, port, "/") == 0);
	CHECK(res.status == 200 && res.chunked);
	CHECK(res.len == 33 && !strcmp(res.body, "<html><body><p>phone!</p>\n</body>"));
	free(res.body);

	CHECK(get(A_REDIRECT, port, "/") == 0);
	CHECK(res.status == 302 && !strcmp(res.location, "/index.html"));
	CHECK(res.len == 0 && (res.body == NULL || !res.body[0]));
	free(res.body);

	CHECK(get(A_NOT_FOUND, port, "/missing") == 0);
	CHECK(res.status == 404 && !strcmp(res.reason, "Not Found"));
	CHECK(res.len == 9 && !strcmp(res.body, "not found"));
	free(res.body);

	CHECK(get(A_CLOSE, port, "/") == 0);
	CHECK(res.status == 200 && res.content_length == 0);
	CHECK(res.len == strlen(BODY) && !strcmp(res.body, BODY));
	free(res.body);

	CHECK(get(A_BIG, port, "/big") == 0);
	CHECK(res.status == 200 && res.truncated);
	CHECK(res.len == FETCH_MAX && res.body[FETCH_MAX] == '\0');
	CHECK(last_progress.bytes == FETCH_MAX);
	free(res.body);

	CHECK(get(A_GARBAGE, port, "/") == 0);
	CHECK(res.status == 0 && res.len == 30 && !strcmp(res.body, "Just some text, no HTTP here.\n"));
	free(res.body);

	/* A server that says nothing after its data: the page times out (FETCH_TIMEOUT_MS is
	   short in this test). */
	hold_ms = 4000;
	CHECK(get(A_CLOSE, port, "/") == -ETIMEDOUT);
	hold_ms = 0;
	CHECK(res.body == NULL && res.len == 0);

	server_stop();
}

static void test_errors(void) {
	struct url u;
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	unsigned port;
	int fd, err;
	fetch *f;

	/* Nothing listens on this port: refused. */
	fd = socket(AF_INET, SOCK_STREAM, 0);
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(fd, (struct sockaddr *)&sa, sizeof(sa));
	getsockname(fd, (struct sockaddr *)&sa, &sl);
	port = ntohs(sa.sin_port);
	close(fd);
	CHECK(url_parse(&u, "http://127.0.0.1:9999/") == 0);
	snprintf(u.port, sizeof(u.port), "%u", port);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	CHECK(fetch_finish(f, &res) == -ECONNREFUSED);
	CHECK(res.body == NULL);

	/* A name with a space in it resolves to nothing. */
	CHECK(url_parse(&u, "http://bad%20host/") == 0);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	CHECK(fetch_finish(f, &res) == -ENOENT);
}

/* Cancelled while it waits for the server: stopped within a recv wait. */
static void test_cancel(void) {
	struct url u;
	fetch *f;
	int err;
	unsigned port = server_start();

	CHECK(url_parse(&u, "http://127.0.0.1/") == 0);
	snprintf(u.port, sizeof(u.port), "%u", port);
	answer_for = A_CLOSE;
	hold_ms = 4000;
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	usleep(100000);
	fetch_cancel(f);
	CHECK(fetch_finish(f, &res) == -ECANCELED);
	hold_ms = 0;
	server_stop();
}

static void test_httpd(void) {
	struct url u;
	fetch *f;
	int err;
	unsigned port = 0, count = 0;

	CHECK(httpd_start(0) == 0);
	CHECK(httpd_status(&port, &count) == 0);
	CHECK(url_parse(&u, "http://127.0.0.1/") == 0);
	snprintf(u.port, sizeof(u.port), "%u", port);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	CHECK(fetch_finish(f, &res) == 0);
	CHECK(res.status == 200 && strstr(res.body, "<title>FW89 test page</title>"));
	CHECK(res.len == strlen(HTTPD_PAGE) && !strcmp(res.body, HTTPD_PAGE));
	free(res.body);
	CHECK(httpd_status(&port, &count) == 0 && count == 1);
	CHECK(httpd_stop() == 0);
}

int main(void) {
	test_answers();
	test_errors();
	test_cancel();
	test_httpd();
	if (failures) {
		fprintf(stderr, "test_fetch: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_fetch: OK\n");
	return 0;
}
