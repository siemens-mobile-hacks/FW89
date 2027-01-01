/* SPDX-License-Identifier: MIT */
/*
 * apps/market/fetch.c on the host: one GET against a server of this test's own (every answer
 * shape the client copes with) and against the phone's test server (services/init/src/httpd.c),
 * with ASan and UBSan; and HTTPS (apps/market/fetch.c on the SDK's TLS client, sdk/src/tls.c,
 * with Mbed TLS and the Mozilla root bundle) against a Python TLS server (tls_server.py) with
 * the test certificates of test/fixtures/tls/gen.py: the ones it must accept and each of the
 * ones it must refuse, with its reason. The clock is the link's --wrap=time: the test sets it.
 */
#include <fw89/random.h>
#include <fw89/system/tls.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/device.h>
#include <fw89/tls.h>
#include <platform/rtc.h>

#include <fw89/system/fetch.h>
#include "httpd.h"
#include "httpd_page.h"
#include <fw89/system/url.h>

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

#define CHECK_STR(got, want)                                                      \
	do {                                                                          \
		if (strcmp((got), (want))) {                                              \
			fprintf(stderr, "%s:%d: got \"%s\", want \"%s\"\n", __FILE__, __LINE__, \
			        got, want);                                                   \
			failures++;                                                           \
		}                                                                         \
	} while (0)

extern time_t __real_time(time_t *t);

/* No interface has a route out. */
static bool offline;
ssize_t __real_send(int fd, const void *buf, size_t n, int flags);
ssize_t __wrap_send(int fd, const void *buf, size_t n, int flags);
ssize_t __wrap_send(int fd, const void *buf, size_t n, int flags) {
	int type = 0;
	getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &(socklen_t){sizeof(type)});
	if (type != SOCK_DGRAM)
		return __real_send(fd, buf, n, flags);
	errno = ENETUNREACH;
	return offline ? -1 : (ssize_t)n;
}

/* --- a server with canned answers ------------------------------------------------------------ */

enum answer {
	A_GZIP,
	A_GZCHUNK,
	A_BADCRC,
	A_LIMIT,
	A_LENGTH,    /* Content-Length */
	A_INTERIM,
	A_LONG_HEADER,
	A_CHUNKED,   /* Transfer-Encoding: chunked */
	A_REDIRECT,  /* 302 with Location */
	A_FAR,       /* the same, longer than an address may be */
	A_FRAGMENT,  /* only its fragment is that long */
	A_NOT_FOUND, /* 404 */
	A_CLOSE,     /* HTTP/1.0, no length: to the end of the connection */
	A_BIG,       /* 80 KiB: more than the client keeps */
	A_GARBAGE,   /* not HTTP at all */
	A_SHORT,     /* closed before Content-Length */
	A_SHORT_CHUNKS, /* closed before the last chunk */
	A_KEPT_EMPTY,  /* whole, with no body, but the connection stays open */
	A_KEPT_CHUNKS, /* the same with chunks, which come in pieces */
	A_RESUME, A_WRONG_RANGE, A_STALL, A_LOST_TWICE, A_WHOLE_AGAIN, A_NOTHING,
	A_COUNT
};

static int listen_fd = -1;
static pthread_t server;
static volatile int answer_for = A_LENGTH;
static volatile int served;
static volatile int hold_ms; /* A_CLOSE: wait before closing, to exercise the timeout */

const char *fw89_device_model(void) {
	return "EL71abc";
}
const char *fw89_build_commit(void) {
	return "0123456789abcd+";
}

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
		case A_GZIP:
		case A_GZCHUNK:
		case A_BADCRC:
		case A_LIMIT: {
			char data[] = {31, -117, 8, 0, 0, 0, 0, 0, 2, -1, -53, 72, -51, -55, -55, 7, 0, -122,
			        -90, 16, 54, 5, 0, 0, 0};
			CHECK(strstr(req, "Accept-Encoding: gzip"));
			if (a == A_BADCRC)
				data[sizeof(data) - 8] ^= 1;
			if (a == A_LIMIT)
				data[sizeof(data) - 2] = 1;
			say(fd, "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\n");
			say(fd, a == A_GZCHUNK ? "Transfer-Encoding: chunked\r\n\r\n19\r\n"
			                       : "Content-Length: 25\r\n\r\n");
			send_all(fd, data, sizeof(data));
			if (a == A_GZCHUNK)
				say(fd, "\r\n0\r\n\r\n");
			break;
		}
		case A_INTERIM:
			say(fd, "HTTP/1.1 103 Early Hints\r\nLocation: /wrong\r\n\r\n"
			        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
			break;
		case A_LONG_HEADER:
			say(fd, "HTTP/1.1 200 OK\r\nX-Long: ");
			memset(head, 'x', sizeof(head));
			for (unsigned i = 0; i < 8; i++)
				send_all(fd, head, sizeof(head));
			say(fd, "\r\n\r\n");
			break;
		case A_LENGTH:
			CHECK(strncmp(req, "GET ", 4) || /* a TLS hello, in test_https() */
			      strstr(req, "\r\nUser-Agent: FW89/0123456789abcd+ (EL71abc)\r\n"));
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
		case A_FAR:
		case A_FRAGMENT:
			say(fd, a == A_FAR ? "HTTP/1.1 302 Found\r\nLocation: /x?" :
			                     "HTTP/1.1 302 Found\r\nLocation: /x#");
			memset(head, 'y', 300);
			send_all(fd, head, 300);
			say(fd, "\r\nContent-Length: 0\r\n\r\n");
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
		case A_RESUME:
		case A_WRONG_RANGE:
		case A_STALL:
			if (!strstr(req, "Range:")) {
				say(fd, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n");
				memset(head, 'a', 97);
				send_all(fd, head, 97);
				if (a == A_STALL)
					usleep(1800000);
			} else if (strstr(req, "Range: bytes=97-\r\n")) {
				say(fd, "HTTP/1.1 206 Partial Content\r\nContent-Length: 3\r\n");
				say(fd, a == A_WRONG_RANGE ? "Content-Range: bytes 96-98/100\r\n\r\naaa"
				                           : "Content-Range: bytes 97-99/100\r\n\r\na");
			} else {
				CHECK(strstr(req, "Range: bytes=98-\r\n"));
				say(fd, "HTTP/1.1 206 Partial Content\r\nContent-Length: 2\r\n"
				        "Content-Range: bytes 98-99/100\r\n\r\naa");
			}
			break;
		case A_LOST_TWICE: /* the second connection ends before its answer */
		case A_WHOLE_AGAIN:
			if (!strstr(req, "Range:") || a == A_WHOLE_AGAIN) {
				say(fd, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n");
				memset(head, 'a', 97);
				send_all(fd, head, 97);
			} else if (served > 2) {
				CHECK(strstr(req, "Range: bytes=97-\r\n"));
				say(fd, "HTTP/1.1 206 Partial Content\r\nContent-Length: 3\r\n"
				        "Content-Range: bytes 97-99/100\r\n\r\naaa");
			}
			break;
		case A_NOTHING:
			break;
		case A_SHORT:
			say(fd, "HTTP/1.1 200 OK\r\nContent-Length: 5000\r\n\r\nhello");
			break;
		case A_SHORT_CHUNKS:
			say(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n");
			break;
		case A_KEPT_EMPTY:
			say(fd, "HTTP/1.1 302 Found\r\nLocation: /next\r\nContent-Length: 0\r\n\r\n");
			recv(fd, req, 1, 0);
			break;
		case A_KEPT_CHUNKS: {
			/* The data holds what looks like a last chunk; the length isn't a chunked body's. */
			static const char body[] = "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n"
			                           "Transfer-Encoding: chunked\r\n\r\n"
			                           "8\r\na\r\n0\r\n\r\n\r\n1;x=y\r\nb\r\n0\r\n\r\n";
			for (const char *p = body; *p; p++) {
				send_all(fd, p, 1);
				usleep(500);
			}
			recv(fd, req, 1, 0);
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

static int stream_check(void *ctx, const char *data, size_t len) {
	size_t *n = ctx;
	for (size_t i = 0; i < len; i++, (*n)++)
		if (data[i] != (char)('a' + (*n / 1024) % 26))
			return -EBADMSG;
	return 0;
}

static int discarded;
static void stream_discard(void *ctx) {
	(void)ctx;
	discarded++;
}

static int stream_discarded(void *ctx, const char *data, size_t len) {
	(void)ctx;
	(void)data;
	(void)len;
	return 0;
}

/* Cancel in the long wait before the second reconnect doesn't wait for its end. */
static void test_cancelled_wait(const struct url *u) {
	size_t bytes = 0;
	struct fetch_sink sink = {.ctx = &bytes, .write = stream_check, .size = 100};
	struct fetch_progress p;
	struct timespec start, end;
	int err;
	answer_for = A_LOST_TWICE;
	served = 0;
	fetch *f = fetch_stream(u, 0, &err, &sink);
	CHECK(f);
	do {
		usleep(5000);
		fetch_get(f, &p);
	} while (!p.finished && (served < 2 || p.state != FETCH_CONNECTING));
	CHECK(p.bytes == 97 && !p.finished);
	clock_gettime(CLOCK_MONOTONIC, &start);
	fetch_cancel(f);
	CHECK(fetch_finish(f, &res) == -ECANCELED && served == 2);
	clock_gettime(CLOCK_MONOTONIC, &end);
	CHECK((end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000 < 1000);
}

static void test_stream(unsigned port) {
	struct url u;
	char url[80];
	snprintf(url, sizeof(url), "http://127.0.0.1:%u/big", port);
	CHECK(url_parse(&u, url) == 0);
	size_t bytes = 0;
	struct fetch_sink sink = {.ctx = &bytes, .write = stream_check, .size = 81920};
	answer_for = A_BIG;
	int err;
	struct fetch_result result;
	fetch *f = fetch_stream(&u, 0, &err, &sink);
	CHECK(f && !fetch_finish(f, &result));
	CHECK(bytes == 81920 && result.len == 81920 && !result.body);
	sink.size++;
	f = fetch_stream(&u, 0, &err, &sink);
	CHECK(f && fetch_finish(f, &result) == -EBADMSG);
	CHECK(bytes == 81920);

	for (int a = A_RESUME; a <= A_STALL; a++) {
		answer_for = a;
		bytes = served = 0;
		struct fetch_sink partial = {.ctx = &bytes, .write = stream_check, .size = 100};
		f = fetch_stream(&u, 0, &err, &partial);
		CHECK(f);
		err = fetch_finish(f, &result);
		if (a == A_WRONG_RANGE)
			CHECK(err == -EBADMSG && served == 2 && bytes == 97);
		else
			CHECK(!err && served == 3 && bytes == 100 && result.len == 100 &&
			        result.content_length == 100 && result.status == 200);
	}
	static const struct {
		int answer, err, served;
	} lost[] = {{A_LOST_TWICE, 0, 3}, {A_WHOLE_AGAIN, -ECONNRESET, 2}, {A_NOTHING, -ECONNRESET, 1}};
	for (unsigned i = 0; i < sizeof(lost) / sizeof(lost[0]); i++) {
		answer_for = lost[i].answer;
		bytes = served = 0;
		struct fetch_sink whole = {.ctx = &bytes, .write = stream_check, .size = 100};
		f = fetch_stream(&u, 0, &err, &whole);
		CHECK(f);
		err = fetch_finish(f, &result);
		CHECK(err == lost[i].err && served == lost[i].served);
		CHECK(bytes == (!err ? 100 : lost[i].answer == A_NOTHING ? 0 : 97));
	}
	test_cancelled_wait(&u);
	answer_for = A_BIG;

	/* Dropped, the sink is the caller's again at once: no write after discard. */
	bytes = 0;
	discarded = 0;
	sink.size--;
	sink.discard = stream_discard;
	for (int i = 0; i < 20; i++) {
		f = fetch_stream(&u, 0, &err, &sink);
		CHECK(f);
		usleep((useconds_t)i * 200);
		fetch_drop(f);
		CHECK(discarded == i + 1);
		bytes = SIZE_MAX; /* a write from now on doesn't match */
		usleep(2000);
		CHECK(bytes == SIZE_MAX);
		bytes = 0;
	}
	usleep(500000); /* the threads end */

	/* Closed by the server before the whole of it: the connection, not the file, is at fault. */
	answer_for = A_SHORT;
	sink = (struct fetch_sink){.ctx = &bytes, .write = stream_discarded, .size = 5000};
	f = fetch_stream(&u, 0, &err, &sink);
	CHECK(f && fetch_finish(f, &result) == -ECONNRESET);
}

static void test_answers(void) {
	unsigned port = server_start();
	test_stream(port);
	for (int a = A_GZIP; a <= A_GZCHUNK; a++) {
		CHECK(get(a, port, "/release.json") == 0);
		CHECK(res.gzip && res.len == 5 && res.body && !strcmp(res.body, "hello"));
		free(res.body);
	}
	CHECK(get(A_BADCRC, port, "/") == -EBADMSG);
	CHECK(get(A_LIMIT, port, "/") == -EFBIG);

	CHECK(get(A_LENGTH, port, "/x?y=1") == 0);
	CHECK(res.status == 200);
	CHECK(!strcmp(res.reason, "OK"));
	CHECK(!strcmp(res.content_type, "text/html; charset=utf-8"));
	CHECK(res.content_length == strlen(BODY));
	CHECK(res.len == strlen(BODY) && !strcmp(res.body, BODY));
	CHECK(!res.chunked && !res.truncated && !res.incomplete && !res.no_body);
	CHECK(last_progress.total == strlen(BODY));
	CHECK(last_progress.bytes == strlen(BODY));
	free(res.body);

	CHECK(get(A_INTERIM, port, "/") == 0);
	CHECK(res.status == 200 && !res.location[0] && res.len == 2 && !strcmp(res.body, "ok"));
	free(res.body);
	CHECK(get(A_LONG_HEADER, port, "/") == -E2BIG);
	CHECK(get(A_CHUNKED, port, "/") == 0);
	CHECK(res.status == 200 && res.chunked && !res.incomplete);
	CHECK(res.len == 33 && !strcmp(res.body, "<html><body><p>phone!</p>\n</body>"));
	free(res.body);

	CHECK(get(A_REDIRECT, port, "/") == 0);
	CHECK(res.status == 302 && !strcmp(res.location, "/index.html"));
	CHECK(res.len == 0 && (res.body == NULL || !res.body[0]));
	CHECK(!res.location_long);
	free(res.body);

	/* Never a cut address. */
	CHECK(get(A_FAR, port, "/") == 0);
	CHECK(res.status == 302 && res.location_long && !res.location[0]);
	free(res.body);
	CHECK(get(A_FRAGMENT, port, "/") == 0);
	CHECK(!res.location_long && !strcmp(res.location, "/x"));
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
	CHECK(res.status == 200 && res.truncated && !res.incomplete);
	CHECK(res.len == FETCH_MAX && res.body[FETCH_MAX] == '\0');
	CHECK(last_progress.bytes == FETCH_MAX);
	free(res.body);

	/* A whole answer ends the page though the server keeps the connection. */
	CHECK(get(A_KEPT_EMPTY, port, "/") == 0);
	CHECK(res.status == 302 && !strcmp(res.location, "/next") && res.len == 0 && !res.incomplete);
	free(res.body);
	CHECK(get(A_KEPT_CHUNKS, port, "/") == 0);
	CHECK(res.len == 9 && res.body && !strcmp(res.body, "a\r\n0\r\n\r\nb") && !res.incomplete);
	free(res.body);

	/* A connection that ends early: what came is kept, and marked. */
	CHECK(get(A_SHORT, port, "/") == 0);
	CHECK(res.incomplete && !res.truncated && !strcmp(res.body, "hello"));
	free(res.body);
	CHECK(get(A_SHORT_CHUNKS, port, "/") == 0);
	CHECK(res.incomplete && !res.truncated && !strcmp(res.body, "hello"));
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
	/* Without a connection the name isn't to blame. */
	offline = true;
	f = fetch_start(&u, 0, &err);
	CHECK(fetch_finish(f, &res) == -ENETDOWN);
	offline = false;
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

static uint32_t ms_now(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* Cancel and drop while the connection isn't made yet: a listener with a backlog of 0 whose one
   queued connection fills it, so that Linux drops the next SYNs. */
static void test_cancel_connecting(void) {
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t sl = sizeof(sa);
	int lfd = socket(AF_INET, SOCK_STREAM, 0), queued = socket(AF_INET, SOCK_STREAM, 0), err;
	struct fetch_progress p;
	struct url u;
	uint32_t t0;
	fetch *f;

	CHECK(lfd >= 0 && queued >= 0 && bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0 &&
	      listen(lfd, 0) == 0 && getsockname(lfd, (struct sockaddr *)&sa, &sl) == 0 &&
	      connect(queued, (struct sockaddr *)&sa, sizeof(sa)) == 0);
	CHECK(url_parse(&u, "http://127.0.0.1/") == 0);
	snprintf(u.port, sizeof(u.port), "%u", ntohs(sa.sin_port));

	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	usleep(300000);
	fetch_get(f, &p);
	CHECK(p.state == FETCH_CONNECTING && !p.finished);
	t0 = ms_now();
	fetch_cancel(f);
	CHECK(fetch_finish(f, &res) == -ECANCELED);
	CHECK(ms_now() - t0 < 600);

	/* Dropped: no wait at all; the thread ends within a poll and frees it (ASan's leak check). */
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	usleep(100000);
	t0 = ms_now();
	fetch_drop(f);
	CHECK(ms_now() - t0 < 50);
	usleep(600000);

	/* Dropped after it ended: joined and freed at once. */
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	fetch_cancel(f);
	do {
		usleep(10000);
		fetch_get(f, &p);
	} while (!p.finished);
	fetch_drop(f);
	close(queued);
	close(lfd);
}

/* GETs the URL on a thread and waits for the answer: fetch_finish's value, res holds it. */
static int get_url(const char *text) {
	struct url u;
	fetch *f;
	int err;

	CHECK(url_parse(&u, text) == 0);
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
	err = fetch_finish(f, &res);
	if (getenv("TEST_VERBOSE"))
		fprintf(stderr, "GET %s: %d, status %d, len %zu, tls %u (%s)\n", text, err, res.status,
		        res.len, res.tls_error, res.tls_text);
	return err;
}

static void stop_with_partial_request(unsigned port, const char *partial) {
	/* Stopping the server must interrupt a client still sending its request. */
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port)};
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0);
	CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	CHECK(send(fd, partial, strlen(partial), 0) == (ssize_t)strlen(partial));
	usleep(150000);
	CHECK(httpd_stop() == 0);
	close(fd);
}

static void test_httpd(void) {
	struct url u;
	fetch *f;
	int err;
	bool tls = false;
	unsigned port = 0, count = 0;

	CHECK(httpd_start(0, false) == 0);
	CHECK(httpd_status(&port, &tls, &count) == 0 && !tls);
	CHECK(url_parse(&u, "http://127.0.0.1/") == 0);
	snprintf(u.port, sizeof(u.port), "%u", port);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	CHECK(fetch_finish(f, &res) == 0);
	CHECK(res.status == 200 && strstr(res.body, "<title>FW89 test page</title>"));
	CHECK(res.len == strlen(HTTPD_PAGE) && !strcmp(res.body, HTTPD_PAGE));
	free(res.body);
	/* The server counts a request after its answer. */
	for (int i = 0; i < 100 && httpd_status(&port, &tls, &count) == 0 && !count; i++)
		usleep(10000);
	CHECK(httpd_status(&port, &tls, &count) == 0 && count == 1 && !tls);

	stop_with_partial_request(port, "GET /");
}

/* The phone's test server with TLS ("fw89 httpd start --tls", httpd_tls.c: the test
   certificate, trusted by the client at httpd_tls_trust()): the client's https:// to the
   phone itself, as the emulator test loads it. */
static void test_httpd_tls(void) {
	/* The command's PORT, with and without --tls (L53). */
	unsigned want = 20000 + (unsigned)getpid() % 20000, at, done;
	bool with_tls;
	char number[8];
	snprintf(number, sizeof(number), "%u", want);
	CHECK(httpd_cmd(3, (char *[]){"httpd", "start", number, NULL}) == 0);
	CHECK(httpd_status(&at, &with_tls, &done) == 0 && at == want && !with_tls);
	CHECK(httpd_stop() == 0);
	CHECK(httpd_cmd(4, (char *[]){"httpd", "start", "--tls", number, NULL}) == 0);
	CHECK(httpd_status(&at, &with_tls, &done) == 0 && at == want && with_tls);
	CHECK(httpd_stop() == 0);
	CHECK(httpd_cmd(4, (char *[]){"httpd", "start", number, "1", NULL}) == -1);
	char text[64];
	bool tls = false;
	unsigned port = 0, count = 0;

	CHECK(httpd_start(0, true) == 0);
	CHECK(httpd_status(&port, &tls, &count) == 0 && tls);
	snprintf(text, sizeof(text), "https://127.0.0.1:%u/redirect", port);
	CHECK(get_url(text) == 0);
	CHECK(res.status == 302 && !strcmp(res.location, "/index.html"));
	free(res.body);
	snprintf(text, sizeof(text), "https://localhost:%u/", port);
	CHECK(get_url(text) == 0);
	CHECK(res.status == 200 && !strcmp(res.body, HTTPD_PAGE) && !res.tls_error);
	free(res.body);
	snprintf(text, sizeof(text), "http://127.0.0.1:%u/", port); /* plain HTTP on the TLS port */
	CHECK(get_url(text) == -ECONNRESET || get_url(text) == -EPIPE);
	CHECK(httpd_status(&port, &tls, &count) == 0 && count == 2);
	stop_with_partial_request(port, "\x16");

	/* The other way round: https:// at the plain server, which closes at the first byte. */
	CHECK(httpd_start(0, false) == 0);
	CHECK(httpd_status(&port, &tls, &count) == 0 && !tls);
	snprintf(text, sizeof(text), "https://127.0.0.1:%u/", port);
	CHECK(get_url(text) == -ECONNRESET || get_url(text) == -EPIPE);
	CHECK(res.tls_error == FW89_TLS_ERROR_HANDSHAKE);
	CHECK(strstr(res.tls_text, "handshake failed ("));
	CHECK(res.body == NULL);
	CHECK(httpd_status(&port, &tls, &count) == 0 && count == 0);
	CHECK(httpd_stop() == 0);
}

/* --- HTTPS: the SDK's TLS client against tls_server.py ------------------------------------ */

/* The clock, wrapped (-Wl,--wrap=time): 0 is the real one. */
static time_t fake_time;
static enum rtc_state fake_rtc = RTC_STATE_OK;
/* The phone's RTC state (platform/rtc.h): the test's, as the clock is. */
enum rtc_state rtc_state(void) {
	return fake_rtc;
}

time_t __wrap_time(time_t *t) {
	if (fake_time) {
		if (t)
			*t = fake_time;
		return fake_time;
	}
	return __real_time(t);
}

static pid_t py_pid;
static int py_stdin = -1;

/* Starts the server with a certificate and the options (a string of arguments, or ""); its
   port. */
static unsigned py_start(const char *cert, const char *key, const char *opts) {
	int in[2], out[2];
	char line[64];
	unsigned port;
	int len = 0;

	if (pipe(in) || pipe(out)) {
		fprintf(stderr, "py_start: pipe\n");
		exit(2);
	}
	py_pid = fork();
	if (py_pid < 0) {
		fprintf(stderr, "py_start: fork\n");
		exit(2);
	}
	if (!py_pid) {
		char *argv[16];
		int argc = 0;
		char *o = strdup(opts), *tok;
		close(in[1]);
		close(out[0]);
		if (dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0)
			_exit(127);
		argv[argc++] = (char *)PYTHON;
		argv[argc++] = (char *)TLS_SERVER;
		argv[argc++] = (char *)"--cert";
		argv[argc++] = (char *)cert;
		argv[argc++] = (char *)"--key";
		argv[argc++] = (char *)key;
		for (tok = strtok(o, " "); tok && argc < 15; tok = strtok(NULL, " "))
			argv[argc++] = tok;
		argv[argc] = NULL;
		execv(PYTHON, argv);
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	py_stdin = in[1];
	for (;;) {
		if (read(out[0], line + len, 1) <= 0)
			break;
		if (line[len] == '\n') {
			line[len] = '\0';
			break;
		}
		if (len < (int)sizeof(line) - 1)
			len++;
	}
	close(out[0]);
	if (sscanf(line, "PORT %u", &port) != 1) {
		fprintf(stderr, "py_start: no port from tls_server.py: %s\n", line);
		exit(2);
	}
	return port;
}

static void py_stop(void) {
	int status;

	close(py_stdin);
	py_stdin = -1;
	if (waitpid(py_pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status))
		fprintf(stderr, "tls_server.py: ended with status %d\n", status);
}

/* A DER file's bytes in a malloc'd buffer (NULL without the file). */
static uint8_t *der_file(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)n);
	if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*len = (size_t)n;
	return buf;
}

/* GET path from a tls_server.py with the certificate stem (in the fixtures directory), the
   options and the host to reach it by; returns get_url's value. */
static int tls_get(const char *stem, const char *opts, const char *host, const char *path) {
	char cert[512], key[512], text[96];
	struct url u;
	unsigned port;
	int r;

	snprintf(cert, sizeof(cert), "%s/%s.pem", TLS_FIXTURES, stem);
	snprintf(key, sizeof(key), "%s/%s.key", TLS_FIXTURES, stem);
	port = py_start(cert, key, opts);
	snprintf(text, sizeof(text), "https://%s:%u%s", host, port, path);
	CHECK(url_parse(&u, text) == 0 && u.https && url_port(&u) == (int)port);
	CHECK_STR(url_text(&u, (char[128]){0}, 128), text);
	r = get_url(text);
	py_stop();
	return r;
}

static bool stop_pack(void *ctx) {
	return ctx != NULL;
}

static void test_upload(void) {
	struct url u = {.host = "127.0.0.1", .path = "/v1/logs"};
	int err;
	CHECK(!fetch_upload_logs(&u, 0, &err, "") && err == -EINVAL);
	char dir[] = "upload-XXXXXX";
	int cwd = open(".", O_RDONLY);
	if (cwd < 0 || !mkdtemp(dir) || chdir(dir) || mkdir("logs", 0700))
		exit(2);
	void *data = NULL;
	size_t size = 0;
	CHECK(fw89_log_zip(&data, &size, stop_pack, NULL) == -ENODATA);
	CHECK(fw89_log_zip(&data, &size, stop_pack, &u) == -ECANCELED);
	FILE *file = fopen("logs/dmesg.log", "wb");
	CHECK(file);
	if (!file)
		return;
	uint32_t x = 1;
	for (unsigned i = 0; i < 80000; i++) {
		x = 1664525u * x + 1013904223u;
		fputc(x >> 24, file);
	}
	CHECK(!fclose(file));
	CHECK(!mkdir("logs/sub", 0700));
	CHECK(!link("logs/dmesg.log", "logs/sub/crash.log"));
	CHECK(!symlink("../outside", "logs/link"));
	unsigned port = py_start(TLS_FIXTURES "/server.pem", TLS_FIXTURES "/server.key", "");
	snprintf(u.port, sizeof(u.port), "%u", port);
	u.https = true;
	for (int note = 0; note < 2; note++) {
		fetch *f = fetch_upload_logs(&u, 0, &err, note ? "It froze\nЗависло" : "");
		CHECK(f);
		if (f) {
			CHECK(!fetch_finish(f, &res));
			CHECK(res.status == 200 && !res.incomplete);
			free(res.body);
		}
	}
	py_stop();
	CHECK(!unlink("logs/link"));
	CHECK(!unlink("logs/sub/crash.log"));
	CHECK(!rmdir("logs/sub"));
	for (int i = 0; i < 26; i++) {
		char name[32];
		snprintf(name, sizeof(name), "logs/copy%d", i);
		CHECK(!link("logs/dmesg.log", name));
	}
	CHECK(fw89_log_zip(&data, &size, stop_pack, NULL) == -EFBIG);
	for (int i = 0; i < 26; i++) {
		char name[32];
		snprintf(name, sizeof(name), "logs/copy%d", i);
		CHECK(!unlink(name));
	}
	CHECK(!unlink("logs/dmesg.log"));
	CHECK(!rmdir("logs"));
	CHECK(!fchdir(cwd));
	close(cwd);
	CHECK(!rmdir(dir));
}

static void test_stalled_download(void) {
	unsigned port = py_start(TLS_FIXTURES "/server.pem", TLS_FIXTURES "/server.key", "");
	struct url u = {.host = "127.0.0.1", .path = "/stall", .https = true};
	snprintf(u.port, sizeof(u.port), "%u", port);
	size_t bytes = 0;
	struct fetch_sink sink = {.ctx = &bytes, .write = stream_check, .size = 573848};
	int err;
	fetch *f = fetch_stream(&u, 0, &err, &sink);
	CHECK(f && !fetch_finish(f, &res));
	CHECK(bytes == sink.size && res.len == sink.size && res.status == 200);
	py_stop();
}

static void test_https(void) {
	uint8_t *ca1, *ca2;
	size_t n1, n2;

	uint8_t *ca_ec;
	size_t n3;

	ca1 = der_file(TLS_FIXTURES "/ca1.der", &n1);
	ca2 = der_file(TLS_FIXTURES "/ca2.der", &n2);
	ca_ec = der_file(TLS_FIXTURES "/ca-ec.der", &n3);
	CHECK(ca1 && n1 > 100 && ca2 && n2 > 100 && ca_ec && n3 > 100);

	/* Refused before anything is trusted. */
	CHECK(tls_get("server", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_UNTRUSTED);
	CHECK(strstr(res.tls_text, "untrusted certificate"));
	CHECK(res.body == NULL);
	CHECK(fw89_tls_add_trusted_root(ca2, n2 - 10) == -EINVAL); /* not a certificate */

	CHECK(fw89_tls_add_trusted_root(ca1, n1) == 0);
	CHECK(fw89_tls_add_trusted_root(ca1, n1) == 0); /* twice is fine */
	CHECK(fw89_tls_add_trusted_root(ca_ec, n3) == 0); /* the P-384 CA */

	test_upload();
	test_stalled_download();

	/* TLS 1.3 and TLS 1.2, by name and by address, an EC and an RSA certificate, a P-384 CA. */
	CHECK(tls_get("server", "", "127.0.0.1", "/echo?x=1&y=2") == 0);
	CHECK(res.status == 200 && !strcmp(res.body, "/echo?x=1&y=2")); /* the request line, back */
	CHECK(!res.tls_error && !res.tls_text[0]);
	free(res.body);
	CHECK(tls_get("server", "", "localhost", "/") == 0);
	CHECK(res.status == 200 && !strcmp(res.body, BODY));
	free(res.body);
	CHECK(tls_get("server", "--max TLSv1_2", "127.0.0.1", "/") == 0);
	CHECK(res.status == 200 && !strcmp(res.body, BODY));
	free(res.body);
	CHECK(tls_get("server-rsa", "", "127.0.0.1", "/") == 0); /* RSA-PSS in the chain */
	CHECK(res.status == 200 && !strcmp(res.body, BODY));
	free(res.body);
	CHECK(tls_get("server-rsa", "--max TLSv1_2", "127.0.0.1", "/") == 0); /* ECDHE_RSA */
	CHECK(res.status == 200 && !strcmp(res.body, BODY));
	free(res.body);
	CHECK(tls_get("server-ec", "", "localhost", "/") == 0); /* ECDSA P-384 in the chain */
	CHECK(res.status == 200 && !strcmp(res.body, BODY));
	free(res.body);

	/* The answers over TLS: chunked, a redirect, 404, 80 KiB cut, HTTP/1.0 to the close. */
	CHECK(tls_get("server", "", "127.0.0.1", "/chunked") == 0);
	CHECK(res.chunked && res.len == 33 && !strcmp(res.body, "<html><body><p>phone!</p>\n</body>"));
	free(res.body);
	CHECK(tls_get("server", "", "127.0.0.1", "/redirect") == 0);
	CHECK(res.status == 302 && !strcmp(res.location, "/index.html"));
	free(res.body);
	CHECK(tls_get("server", "", "127.0.0.1", "/404") == 0);
	CHECK(res.status == 404 && !strcmp(res.reason, "Not Found"));
	free(res.body);
	CHECK(tls_get("server", "", "127.0.0.1", "/big") == 0);
	CHECK(res.truncated && res.len == FETCH_MAX && res.body[FETCH_MAX] == '\0' &&
	      res.body[0] == 'a' && res.body[1023] == 'a' && res.body[1024] == 'b');
	free(res.body);
	CHECK(tls_get("server", "", "127.0.0.1", "/close") == 0);
	CHECK(res.status == 200 && res.len == strlen(BODY) && !strcmp(res.body, BODY));
	free(res.body);

	/* Refused, each for its reason. */
	CHECK(tls_get("expired", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_EXPIRED);
	CHECK(strstr(res.tls_text, "expired"));
	CHECK(res.body == NULL);
	CHECK(tls_get("future", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_EXPIRED);
	CHECK(tls_get("otherhost", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_WRONG_HOST);
	CHECK(strstr(res.tls_text, "another host"));
	CHECK(tls_get("ca2-server", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_UNTRUSTED);
	CHECK(tls_get("selfsigned", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_UNTRUSTED);
	CHECK(tls_get("server", "--min TLSv1_1 --max TLSv1_1 --weak", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_HANDSHAKE);

	/* A server that speaks plain HTTP on the TLS port: the handshake fails, not the
	   certificate. */
	{
		unsigned port = server_start();
		char text[64];

		answer_for = A_LENGTH;
		snprintf(text, sizeof(text), "https://127.0.0.1:%u/", port);
		CHECK(get_url(text) == -EPROTO || get_url(text) == -ECONNRESET ||
		      get_url(text) == -EPIPE);
		CHECK(res.tls_error == FW89_TLS_ERROR_HANDSHAKE);
		CHECK(strstr(res.tls_text, "handshake failed ("));
		CHECK(res.body == NULL);
		server_stop();
	}

	/* The clock: before 2020 nothing is trusted, whatever the certificate. */
	fake_time = (time_t)86400; /* 2 January 1970 */
	CHECK(tls_get("server", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_CLOCK_NOT_SET);
	CHECK_STR(res.tls_text, "clock not set");
	fake_time = 0;
	/* The phone's default date after a boot without its RTC ever set: not a real clock. */
	fake_rtc = RTC_STATE_RESET;
	CHECK(tls_get("server", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_CLOCK_NOT_SET);
	fake_rtc = RTC_STATE_NOT_SET;
	CHECK(tls_get("server", "", "127.0.0.1", "/") == -EPROTO);
	CHECK(res.tls_error == FW89_TLS_ERROR_CLOCK_NOT_SET);
	fake_rtc = RTC_STATE_OK;
	CHECK(tls_get("server", "", "127.0.0.1", "/") == 0);
	free(res.body);

	/* GPRS's pace: one record that takes longer than FETCH_TIMEOUT_MS to arrive, its bytes coming
	   all along, is an answer, not a timeout. */
	CHECK(tls_get("server", "--trickle 0.3", "127.0.0.1", "/record") == 0);
	CHECK(res.status == 200 && res.len == 15000);
	free(res.body);

	free(ca1);
	free(ca2);
	free(ca_ec);
}

/* Cancel and the timeout while the handshake waits for a server that never speaks. */
static void test_https_waits(void) {
	char text[96];
	struct url u;
	unsigned port = py_start(TLS_FIXTURES "/server.pem", TLS_FIXTURES "/server.key", "--silent");
	fetch *f;
	int err;

	snprintf(text, sizeof(text), "https://127.0.0.1:%u/", port);
	CHECK(url_parse(&u, text) == 0);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	usleep(100000);
	fetch_cancel(f);
	CHECK(fetch_finish(f, &res) == -ECANCELED);
	CHECK(res.body == NULL && !res.tls_text[0]);
	f = fetch_start(&u, 0, &err);
	CHECK(f != NULL);
	CHECK(fetch_finish(f, &res) == -ETIMEDOUT);
	CHECK(!res.tls_text[0]);
	py_stop();
}

/* The longest certificate text a server can cause: the flags' lines are cut to fit, and the
   text still ends with its bracket. */
static void test_tls_long_text(void) {
	static const char head[] = "untrusted certificate (";
	unsigned port = py_start(TLS_FIXTURES "/worst.pem", TLS_FIXTURES "/worst.key", "--weak");
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port),
	                        .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	fw89_tls *t;
	CHECK(fw89_tls_create("127.0.0.1", &t) == 0);
	char text[512];
	size_t n;
	int r;

	CHECK(fd >= 0 && t && connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0);
	while ((r = fw89_tls_handshake(t, fd)) == -EAGAIN)
		;
	CHECK(r == -EPROTO && fw89_tls_get_error(t) == FW89_TLS_ERROR_UNTRUSTED);
	fw89_tls_get_error_text(t, text, sizeof(text));
	n = strlen(text);
	CHECK(!strncmp(text, head, sizeof(head) - 1) && strstr(text, "has expired"));
	CHECK(n > 100 && n <= sizeof(head) - 1 + 199 + 1 && text[n - 1] == ')');
	fw89_tls_destroy(t);
	close(fd);
	py_stop();
}

/* The SDK's calls alone: a refused certificate leaves the error readable before the close, and
   the text names the flags. */
/* The SDK's calls alone, without a socket. */
static void test_tls_api(void) {
	fw89_tls *t;
	char text[200];

	errno = 0;
	CHECK(fw89_tls_create("", &t) == -EINVAL && !t);
	CHECK(fw89_tls_create(NULL, &t) == -EINVAL && !t);
	CHECK(fw89_tls_create("host", &t) == 0 && t);
	CHECK(fw89_tls_get_error(t) == FW89_TLS_ERROR_NONE);
	CHECK(fw89_tls_received_bytes(t) == 0);
	fw89_tls_get_error_text(t, text, sizeof(text));
	CHECK_STR(text, "");
	CHECK(fw89_tls_read(t, text, sizeof(text)) == -EBADF); /* no fd yet: the socket fails */
	CHECK(fw89_tls_get_error(t) == FW89_TLS_ERROR_HANDSHAKE); /* in the handshake: the handshake's */
	fw89_tls_get_error_text(t, text, sizeof(text));
	CHECK_STR(text, "handshake failed (9)");
	CHECK(fw89_random_fill((uint8_t *)text, 16) == 0); /* the random source works */
	CHECK(fw89_random_fill(NULL, 16) == -EINVAL);
	CHECK(fw89_tls_write(t, text, 1) < 0);
	fw89_tls_destroy(t);
	fw89_tls_destroy(NULL);
	CHECK(url_parse(&(struct url){0}, "ftp://h/") == -EINVAL);
}

int main(void) {
	signal(SIGPIPE, SIG_IGN);
	test_answers();
	test_errors();
	test_cancel();
	test_cancel_connecting();
	test_httpd();
	test_httpd_tls();
	test_https();
	test_https_waits();
	test_tls_long_text();
	test_tls_api();
	if (failures) {
		fprintf(stderr, "test_fetch: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_fetch: OK\n");
	return 0;
}
