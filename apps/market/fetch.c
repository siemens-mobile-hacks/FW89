/* SPDX-License-Identifier: MIT */
/* HTTP/1.1 transfers on a worker thread (fetch.h), over TCP or over the SDK's TLS client. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <fw89/device.h>
#include <fw89/system/fetch.h>

#define BUFFER_INITIAL 8192
#ifndef FETCH_RESUME_MS
#define FETCH_RESUME_MS 30000 /* reconnect a stalled, resumable body once before the full timeout */
#endif
#ifndef FETCH_RESUME_WAIT_MS
#define FETCH_RESUME_WAIT_MS 5000 /* before the first reconnect; the next: four times that */
#endif
#define RETRY_MS 250 /* one recv wait: cancel and the timeout are checked between them */

struct fetch {
	int signal;
	void (*post)(int);
	uint32_t notified;
	pthread_t thread;
	pthread_mutex_t lock;
	bool cancel;
	bool upload;
	bool dropped; /* fetch_drop: the thread frees f when it ends */
	struct fetch_progress p;
	struct fetch_result res;
	struct fetch_sink sink;
	pthread_mutex_t sink_lock; /* held while the sink is written, so that it can be taken away */
	bool sink_gone;
	int (*transform)(struct fetch_result *);
	char agent[32]; /* "FW89/aea5a04 (EL71)": the store counts phones and builds by it */
	char request[URL_PATH_MAX + 384];
	struct url url;
	fw89_tls *tls;     /* from the handshake to the end of the fetch */
	uint32_t received; /* fw89_tls_received_bytes() when last looked at */
#ifdef FW89_DIAGNOSTICS
	uint32_t t0, t_dns, t_connect, t_tls, t_request, t_answer; /* the timeline's milestones */
#endif
	char description[];
};

#ifdef FW89_DIAGNOSTICS
#define MILESTONE(f, m) ((f)->m = now_ms())
#else
#define MILESTONE(f, m) ((void)0)
#endif

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void fetch_watch(fetch *f, void (*post)(int), int signal) {
	pthread_mutex_lock(&f->lock);
	f->signal = signal;
	f->post = post;
	post(signal);
	pthread_mutex_unlock(&f->lock);
}
static void set_state(struct fetch *f, uint8_t state) {
	pthread_mutex_lock(&f->lock);
	f->p.state = state;
	if (f->post)
		f->post(f->signal);
	pthread_mutex_unlock(&f->lock);
}

static bool cancelled(void *ctx) {
	struct fetch *f = ctx;
	bool c;

	pthread_mutex_lock(&f->lock);
	c = f->cancel;
	pthread_mutex_unlock(&f->lock);
	return c;
}

static void set_bytes(struct fetch *f, size_t body) {
	pthread_mutex_lock(&f->lock);
	f->p.bytes = !f->sink.write && body > FETCH_MAX ? FETCH_MAX : (uint32_t)body;
	if (f->post && now_ms() - f->notified >= 200) {
		f->notified = now_ms();
		f->post(f->signal);
	}
	pthread_mutex_unlock(&f->lock);
}

static void set_nonblock(int fd, bool on) {
	int flags = fcntl(fd, F_GETFL);

	fcntl(fd, F_SETFL, on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
}

static void set_timeout(int fd, int name, unsigned ms) {
	struct timeval tv = {.tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000};

	setsockopt(fd, SOL_SOCKET, name, &tv, sizeof(tv));
}

/* A blocking connect waits for the stack's own timeout; this one gives up after ms, or when
   cancelled. */
static int connect_within(struct fetch *f, int fd, const struct sockaddr *sa, socklen_t len,
        unsigned ms) {
	int err = 0;
	socklen_t n = sizeof(err);
	struct pollfd pfd = {.fd = fd, .events = POLLOUT};
	uint32_t start = now_ms();

	set_nonblock(fd, true);
	if (connect(fd, sa, len) != 0) {
		if (errno != EINPROGRESS) {
			err = -errno;
			goto done;
		}
		for (;;) {
			if (cancelled(f)) {
				err = -ECANCELED;
				goto done;
			}
			if (now_ms() - start >= ms) {
				err = -ETIMEDOUT;
				goto done;
			}
			int r = poll(&pfd, 1, RETRY_MS);
			if (r > 0)
				break;
			if (r < 0 && errno != EINTR) {
				err = -errno;
				goto done;
			}
		}
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &n) < 0)
			err = -errno;
		else
			err = err ? -err : 0;
	}
done:
	set_nonblock(fd, false);
	return err;
}

/* Whether there is a way out: without one a datagram to an address of no host (RFC 5737)
   is refused before it is sent. */
static bool online(void) {
	struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(9)};
	to.sin_addr.s_addr = htonl(0xC0000201); /* 192.0.2.1 */
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	bool up = fd < 0 ||
	          (connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0 && send(fd, "", 1, 0) == 1) ||
	          (errno != ENETUNREACH && errno != EHOSTUNREACH && errno != ENETDOWN);
	if (fd >= 0)
		close(fd);
	return up;
}

/* The address: a number, or a name for the resolver (-ENOENT when it has none). The resolver
   doesn't say why: without a connection it is -ENETDOWN. */
static int resolve(const struct url *u, struct sockaddr_in *sa) {
	struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *ai;
	int r;

	memset(sa, 0, sizeof(*sa));
	sa->sin_family = AF_INET;
	sa->sin_port = htons((uint16_t)url_port(u));
	if (inet_pton(AF_INET, u->host, &sa->sin_addr) == 1)
		return 0;
	r = getaddrinfo(u->host, NULL, &hints, &ai);
	if (r)
		return online() ? -ENOENT : -ENETDOWN;
	*sa = *(struct sockaddr_in *)ai->ai_addr;
	sa->sin_port = htons((uint16_t)url_port(u));
	freeaddrinfo(ai);
	return 0;
}

/* Writes all of it. Through TLS the socket may take a rest between records: -EAGAIN from the
   client is a wait of up to the socket's timeout, not the end of the time (FETCH_TIMEOUT_MS
   without progress). */
static int send_all(struct fetch *f, int fd, const char *p, size_t len) {
	uint32_t start = now_ms();

	while (len) {
		ssize_t n;

		if (cancelled(f))
			return -ECANCELED;
		if (f->tls) {
			n = fw89_tls_write(f->tls, p, len);
			if (n == -EAGAIN) {
				if (now_ms() - start >= FETCH_TIMEOUT_MS)
					return -ETIMEDOUT;
				continue;
			}
			if (n < 0)
				return (int)n;
		} else {
			n = send(fd, p, len, 0);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				return errno == EAGAIN || errno == EWOULDBLOCK ? -ETIMEDOUT : -errno;
			}
		}
		if (!n)
			return -EIO;
		p += n;
		len -= (size_t)n;
		start = now_ms();
	}
	return 0;
}

/* Over TLS, bytes from the server are an answer before they make a whole record: a record of
   16 KiB takes GPRS most of a minute. */
static void heard(struct fetch *f, uint32_t *last) {
	uint32_t n = fw89_tls_received_bytes(f->tls);

	if (n != f->received) {
		f->received = n;
		*last = now_ms();
	}
}

/* Reads once: 0 with data, 1 at the end of the stream, a negative errno otherwise. *last is
   the time of the last data, for the timeout. Over TLS the client's own -EAGAIN (its socket
   wait ended without a record) counts like a timed-out recv, unless bytes of one came. */
static int recv_some(struct fetch *f, int fd, char *buf, size_t cap, size_t *len,
        uint32_t *last, uint32_t idle_limit) {
	if (f->tls)
		f->received = fw89_tls_received_bytes(f->tls);
#ifdef FW89_DIAGNOSTICS
	uint32_t wire = f->received;
	bool reported = false;
#endif
	for (;;) {
		ssize_t n;

		if (cancelled(f))
			return -ECANCELED;
		if (f->tls) {
			n = fw89_tls_read(f->tls, buf + *len, cap - *len);
			if (n == -EAGAIN)
				heard(f, last);
			else if (n < 0)
				return (int)n;
		} else {
			n = recv(fd, buf + *len, cap - *len, 0);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				if (errno != EAGAIN && errno != EWOULDBLOCK)
					return -errno;
			}
		}
		if (n < 0) {
			uint32_t idle = now_ms() - *last;
#ifdef FW89_DIAGNOSTICS
			if (!reported && f->sink.write && idle >= 10000) {
				printf("fetch: idle %u ms at %u/%u, TLS bytes since last read %u\n",
				        (unsigned)idle, (unsigned)f->res.len, (unsigned)f->res.content_length,
				        f->tls ? (unsigned)(f->received - wire) : 0);
				reported = true;
			}
#endif
			if (idle >= idle_limit)
				return -ETIMEDOUT;
			continue;
		}
		if (n > 0) {
			*len += (size_t)n;
			*last = now_ms();
			return 0;
		}
		return 1;
	}
}

/* The TLS handshake, a step at a time: the socket's own timeouts pace it, and Cancel and the
   limit (FETCH_TIMEOUT_MS without a byte from the server) are heard between the steps. The
   session (f->tls) is made before the connect: the first one parses the root certificates, and
   a server counts the handshake's time from the connect (example.com's: 15.2 s). */
static int secure(struct fetch *f, int fd) {
	uint32_t last = now_ms();
	int ret;

	f->received = 0;
	for (;;) {
		ret = fw89_tls_handshake(f->tls, fd);
		if (ret != -EAGAIN)
			return ret;
		if (cancelled(f))
			return -ECANCELED;
		heard(f, &last);
		if (now_ms() - last >= FETCH_TIMEOUT_MS)
			return -ETIMEDOUT;
	}
}

/* Keeps why TLS failed with the result, for the app and the log: the TLS client's reason, when
   it has one that isn't the socket's own (a page cut by a reset stays a socket error). */
static void tls_failure(const struct fetch *f, struct fetch_result *res, int err) {
	enum fw89_tls_error error = f->tls ? fw89_tls_get_error(f->tls) : FW89_TLS_ERROR_NONE;

	(void)err;
	if (error != FW89_TLS_ERROR_NONE && error != FW89_TLS_ERROR_SOCKET) {
		res->tls_error = (uint8_t)fw89_tls_get_error(f->tls);
		fw89_tls_get_error_text(f->tls, res->tls_text, sizeof(res->tls_text));
	}
}

/* Grows the buffer to hold at least need bytes; 0, or -ENOMEM. */
static int grow(char **buf, size_t *cap, size_t need, size_t limit) {
	size_t ncap = *cap;

	if (*cap >= need)
		return 0;
	while (ncap < need && ncap < limit)
		ncap *= 2;
	if (ncap > limit)
		ncap = limit;
	if (ncap < need)
		return -ENOMEM;
	char *n = realloc(*buf, ncap);

	if (!n)
		return -ENOMEM;
	*buf = n;
	*cap = ncap;
	return 0;
}

static const char *find(const char *hay, size_t n, const char *needle) {
	size_t m = strlen(needle);

	if (m > n)
		return NULL;
	for (size_t i = 0; i + m <= n; i++)
		if (!memcmp(hay + i, needle, m))
			return hay + i;
	return NULL;
}

static bool ifind(const char *hay, const char *needle) {
	size_t n = strlen(needle);

	for (; *hay; hay++)
		if (!strncasecmp(hay, needle, n))
			return true;
	return false;
}

static bool iequals(const char *a, size_t n, const char *b) {
	return strlen(b) == n && !strncasecmp(a, b, n);
}

static char *trim(char *s) {
	size_t n;

	while (*s == ' ' || *s == '\t')
		s++;
	n = strlen(s);
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
		s[--n] = '\0';
	return s;
}

static void copy(char *dst, size_t cap, const char *src) {
	snprintf(dst, cap, "%s", src);
}

/* The status line and the headers in buf[0, header_len); the body follows them. */
static bool parse_headers(struct fetch_result *res, char *buf, size_t header_len,
        const char *range, bool *ranges) {
	*ranges = false;
	bool matched = false;
	char *line = buf, *end = buf + header_len;
	bool first = true;

	while (line < end) {
		char *eol = memchr(line, '\n', (size_t)(end - line));
		char *next = eol ? eol + 1 : end;
		size_t n = eol && eol > line && eol[-1] == '\r' ? (size_t)(eol - line - 1)
		                                                 : (size_t)((eol ? eol : end) - line);

		line[n] = '\0';
		if (first) {
			first = false;
			if (!strncmp(line, "HTTP/", 5)) {
				char *sp = strchr(line + 5, ' ');

				if (sp && sp[1] >= '0' && sp[1] <= '9' && sp[2] >= '0' && sp[2] <= '9' &&
				    sp[3] >= '0' && sp[3] <= '9') {
					res->status = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
					copy(res->reason, sizeof(res->reason), sp[4] == ' ' ? sp + 5 : sp + 4);
				}
				if (res->status < 200 || res->status == 204 || res->status == 304)
					res->no_body = true;
			}
		} else if (n) {
			char *colon = strchr(line, ':');

			if (colon) {
				*colon = '\0';
				char *value = trim(colon + 1);
				size_t name_n = (size_t)(colon - line);

				if (iequals(line, name_n, "accept-ranges")) {
					*ranges = !strcasecmp(value, "bytes");
				} else if (range && iequals(line, name_n, "content-range")) {
					if (matched || strcmp(value, range))
						return false;
					matched = true;
				} else if (iequals(line, name_n, "content-length")) {
					res->content_length = strtoul(value, NULL, 10);
					res->has_length = *value >= '0' && *value <= '9';
				} else if (iequals(line, name_n, "content-encoding")) {
					if (!strcasecmp(value, "gzip") && !res->gzip)
						res->gzip = true;
					else if (strcasecmp(value, "identity"))
						res->unsupported_encoding = true;
				} else if (iequals(line, name_n, "transfer-encoding")) {
					if (ifind(value, "chunked"))
						res->chunked = true;
				} else if (iequals(line, name_n, "location")) {
					value[strcspn(value, "#")] = '\0';
					res->location_long = strlen(value) > URL_MAX;
					copy(res->location, sizeof(res->location), res->location_long ? "" : value);
				} else if (iequals(line, name_n, "content-type")) {
					copy(res->content_type, sizeof(res->content_type), value);
				}
			}
		}
		if (!eol || !n)
			break; /* the end of the input, or the empty line that ends the headers */
		line = next;
	}
	return matched || !range;
}

/* A chunk's size line at *in, which moves past it. False: malformed, or not all here yet. */
static bool chunk_size(const char *buf, size_t len, size_t *in, size_t *size) {
	size_t i = *in;
	bool any = false;

	*size = 0;
	for (; i < len; i++) {
		char c = buf[i];
		int v = c >= '0' && c <= '9'   ? c - '0'
		        : c >= 'a' && c <= 'f' ? c - 'a' + 10
		        : c >= 'A' && c <= 'F' ? c - 'A' + 10
		                               : -1;

		if (v < 0)
			break;
		if (*size > (SIZE_MAX - (size_t)v) / 16)
			return false;
		*size = *size * 16 + (size_t)v;
		any = true;
	}
	while (i < len && buf[i] != '\n')
		i++;
	if (!any || i >= len)
		return false;
	*in = i + 1;
	return true;
}

/* Past the line end after a chunk's data. False: malformed, or not all here yet. */
static bool chunk_end(const char *buf, size_t len, size_t *in) {
	if (len - *in >= 2 && buf[*in] == '\r' && buf[*in + 1] == '\n')
		*in += 2;
	else if (*in < len && buf[*in] == '\n')
		++*in;
	else
		return false;
	return true;
}

/* Whether the last chunk is here. *at: where the search goes on when more has come. */
static bool last_chunk(const char *buf, size_t len, size_t *at) {
	size_t in = *at, size;

	while (chunk_size(buf, len, &in, &size)) {
		if (!size)
			return true;
		if (size > len - in)
			break;
		in += size;
		if (!chunk_end(buf, len, &in))
			break;
		*at = in;
	}
	return false;
}

/* Decodes a chunked body in place; returns its length. An incomplete chunk ends the body; whole:
   the last chunk was there. */
static size_t dechunk(char *buf, size_t len, bool *whole) {
	size_t in = 0, out = 0, size;

	*whole = false;
	while (chunk_size(buf, len, &in, &size)) {
		if (!size) {
			*whole = true; /* the last chunk; trailers are not read */
			break;
		}
		if (size > len - in) {
			memmove(buf + out, buf + in, len - in);
			out += len - in;
			break;
		}
		memmove(buf + out, buf + in, size);
		out += size;
		in += size;
		if (!chunk_end(buf, len, &in))
			break;
	}
	return out;
}

static int stream_body(struct fetch *f, int fd, char *buf, size_t cap, size_t offset, size_t len,
        uint32_t *last, bool resume_early) {
	struct fetch_result *r = &f->res;
	if (r->status != 200 || r->chunked || !r->content_length ||
	        (f->sink.size && r->content_length != f->sink.size))
		return -EBADMSG;
	for (;;) {
		if (cancelled(f))
			return -ECANCELED;
		if (len - offset > r->content_length - r->len)
			return -EBADMSG;
		if (len > offset) {
#ifdef FW89_DIAGNOSTICS
			uint32_t started = now_ms();
#endif
			pthread_mutex_lock(&f->sink_lock);
			int err = f->sink_gone ? -ECANCELED
			                       : f->sink.write(f->sink.ctx, buf + offset, len - offset);
			pthread_mutex_unlock(&f->sink_lock);
			if (err)
				return err;
			/* Local verification and flash writes are outside the network wait. */
			*last = now_ms();
#ifdef FW89_DIAGNOSTICS
			if (r->content_length > 32768 && r->content_length - r->len > 32768 &&
			        r->content_length - r->len - (len - offset) <= 32768)
				printf("fetch: tail at %u/%u\n", (unsigned)(r->len + len - offset),
				        (unsigned)r->content_length);
			if (*last - started >= 2000)
				printf("fetch: sink took %u ms at %u/%u\n", (unsigned)(*last - started),
				        (unsigned)r->len, (unsigned)r->content_length);
#endif
			r->len += len - offset;
			set_bytes(f, r->len);
		}
		if (r->len == r->content_length)
			return 0;
		len = offset = 0;
		/* A server advertising byte ranges can replace a silent connection.
		 * Give resumed requests and non-resumable servers the full wait. */
		uint32_t limit = resume_early && r->len ? FETCH_RESUME_MS : FETCH_TIMEOUT_MS;
		int err = recv_some(f, fd, buf, cap, &len, last, limit);
		if (err)
			return err < 0 ? err : -ECONNRESET;
	}
}

static int send_zip(struct fetch *f, int fd, const char *zip, size_t size) {
	size_t sent = 0;
	pthread_mutex_lock(&f->lock);
	f->p.total = (uint32_t)size;
	pthread_mutex_unlock(&f->lock);
	while (sent < size) {
		size_t n = size - sent > 2048 ? 2048 : size - sent;
		int err = send_all(f, fd, zip + sent, n);
		if (err)
			return err;
		sent += n;
		pthread_mutex_lock(&f->lock);
		f->p.bytes = (uint32_t)sent;
		if (f->post && now_ms() - f->notified >= 200) {
			f->notified = now_ms();
			f->post(f->signal);
		}
		pthread_mutex_unlock(&f->lock);
	}
	return 0;
}

#define LOG_BOUNDARY "FW89-7d1f858f245b46cdbe4be548"
static const char form_start[] = "--" LOG_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"description\"\r\n\r\n";
static const char form_file[] = "\r\n--" LOG_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"logs\"; filename=\"logs.zip\"\r\n"
        "Content-Type: application/zip\r\n\r\n";
static const char form_end[] = "\r\n--" LOG_BOUNDARY "--\r\n";

static int attempt(struct fetch *f, unsigned offset, unsigned total) {
	char expected[48];
	bool ranges = false;
	struct fetch_result *res = &f->res;
	struct sockaddr_in sa;
	char *buf = NULL;
	size_t cap = BUFFER_INITIAL, len = 0, header_len = 0, limit;
	int fd = -1, err = 0;
	uint32_t last;
	void *zip = NULL;
	size_t size = 0;
	bool form = f->upload && *f->description;

	res->err = -EIO;
	MILESTONE(f, t0);
	if (f->upload) {
		set_state(f, FETCH_PACKING);
		err = fw89_log_zip(&zip, &size, cancelled, f);
		if (err)
			goto out;
		size_t length = size;
		if (form)
			length += strlen(form_start) + strlen(f->description) + strlen(form_file) + strlen(form_end);
		snprintf(f->request, sizeof(f->request),
		        "POST %s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: %s\r\n"
		        "Content-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
		        f->url.path, f->url.host, f->url.port[0] ? ":" : "", f->url.port, f->agent,
		        form ? "multipart/form-data; boundary=" LOG_BOUNDARY : "application/zip",
		        (unsigned)length);
		if (cancelled(f)) {
			err = -ECANCELED;
			goto out;
		}
	} else {
		/* A streamed GET always has a length. Let the phone close after it has
		 * drained the last record instead of requesting a FIN with the tail. */
		const struct url *u = &f->url;
		char range[40] = "";
		if (offset) {
			snprintf(range, sizeof(range), "Range: bytes=%u-\r\n", offset);
			snprintf(expected, sizeof(expected), "bytes %u-%u/%u", offset, total - 1, total);
		}
		snprintf(f->request, sizeof(f->request),
		        "GET %s HTTP/1.1\r\n"
		        "Host: %s%s%s\r\n"
		        "User-Agent: %s\r\n"
		        "Accept: text/html, text/plain;q=0.9, */*;q=0.5\r\n"
		        "Accept-Encoding: %s\r\n"
		        "%sConnection: %s\r\n"
		        "\r\n",
		        u->path, u->host, u->port[0] ? ":" : "", u->port, f->agent,
		        f->sink.write ? "identity" : "gzip", range,
		        f->sink.write ? "keep-alive" : "close");
	}
	set_state(f, FETCH_RESOLVING);
	err = resolve(&f->url, &sa);
	if (err)
		goto out;
	MILESTONE(f, t_dns);
	if (f->url.https) {
		err = fw89_tls_create(f->url.host, &f->tls);
		if (err) {
			goto out;
		}
	}
	set_state(f, FETCH_CONNECTING);
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		err = -errno;
		goto out;
	}
	set_timeout(fd, SO_SNDTIMEO, FETCH_TIMEOUT_MS);
	set_timeout(fd, SO_RCVTIMEO, RETRY_MS);
	err = connect_within(f, fd, (struct sockaddr *)&sa, sizeof(sa), FETCH_TIMEOUT_MS);
	if (err)
		goto out;
	MILESTONE(f, t_connect);
	if (f->url.https) {
		set_state(f, FETCH_SECURING);
		err = secure(f, fd);
		if (err)
			goto out;
		MILESTONE(f, t_tls);
	}
	set_state(f, FETCH_SENDING);
	err = send_all(f, fd, f->request, strlen(f->request));
	if (!err && f->upload) {
		if (form) {
			err = send_all(f, fd, form_start, strlen(form_start));
			if (!err)
				err = send_all(f, fd, f->description, strlen(f->description));
			if (!err)
				err = send_all(f, fd, form_file, strlen(form_file));
		}
		if (!err)
			err = send_zip(f, fd, zip, size);
		if (!err && form)
			err = send_all(f, fd, form_end, strlen(form_end));
		free(zip);
		zip = NULL;
	}
	if (err)
		goto out;
	MILESTONE(f, t_request);
	set_state(f, FETCH_RECEIVING);
	last = now_ms(); /* the answer's time starts with the request sent, not with the fetch */
	buf = malloc(cap);
	if (!buf) {
		err = -ENOMEM;
		goto out;
	}
	/* An interim response and the final one can share a single read. */
	for (unsigned interim = 0;; interim++) {
		for (;;) {
			const char *sep = find(buf, len, "\r\n\r\n");
			header_len = sep ? (size_t)(sep - buf) + 4 : 0;
			if (!sep && (sep = find(buf, len, "\n\n")))
				header_len = (size_t)(sep - buf) + 2;
			if (header_len || len >= FETCH_HEADERS_MAX || len >= cap)
				break;
			err = recv_some(f, fd, buf, cap, &len, &last, FETCH_TIMEOUT_MS);
			if (err < 0)
				goto out;
			if (err == 1) {
				err = f->sink.write && !len ? -ECONNRESET : 0;
				if (err)
					goto out;
				break;
			}
#ifdef FW89_DIAGNOSTICS
			if (!f->t_answer)
				MILESTONE(f, t_answer);
#endif
		}
		if (len < 5 || memcmp(buf, "HTTP/", 5)) {
			if (interim) {
				err = -EIO;
				goto out;
			}
			header_len = 0;
			break;
		}
		if (!header_len || header_len > FETCH_HEADERS_MAX) {
			err = len >= FETCH_HEADERS_MAX ? -E2BIG : -EIO;
			goto out;
		}
		bool valid = parse_headers(res, buf, header_len, offset ? expected : NULL, &ranges);
		if (res->status >= 200) {
			if (offset) {
				if (res->status != 206 || !valid || !res->has_length ||
				        res->content_length != total - offset) {
					err = res->status == 200 ? -ECONNRESET : -EBADMSG;
					goto out;
				}
				res->status = 200;
				res->content_length = total;
				res->len = offset;
			}
			break;
		}
		if (res->status < 100 || res->status == 101 || interim >= 8) {
			err = -EIO;
			goto out;
		}
		len -= header_len;
		memmove(buf, buf + header_len, len);
		memset(res, 0, sizeof(*res));
	}
	pthread_mutex_lock(&f->lock);
	f->p.total = !f->sink.write && res->content_length > FETCH_MAX ? 0 : res->content_length;
	pthread_mutex_unlock(&f->lock);
	if (res->unsupported_encoding || (f->sink.write && res->gzip)) {
		err = -EBADMSG;
		goto out;
	}
	if (f->sink.write) {
#ifdef FW89_DIAGNOSTICS
		printf("fetch: stream HTTP %d at %u/%u ranges=%d\n", offset ? 206 : res->status,
		        offset, (unsigned)res->content_length, ranges);
#endif
		err = stream_body(f, fd, buf, cap, header_len, len, &last, ranges && !offset);
		goto out;
	}
	res->len = res->no_body ? 0 : len - header_len;
	limit = FETCH_MAX + header_len + 1;
	if (res->chunked)
		limit = 2 * FETCH_MAX + header_len + 1;
	size_t chunk = 0;
	while (!res->no_body) {
		set_bytes(f, res->len);
		if (cancelled(f)) {
			err = -ECANCELED;
			break;
		}
		if (res->chunked) {
			if (last_chunk(buf + header_len, res->len, &chunk))
				break;
		} else if (res->has_length && res->len >= res->content_length) {
			res->len = res->content_length;
			break;
		}
		if (len >= cap) {
			/* The buffer is as large as it gets: the rest of the page is dropped. */
			if (grow(&buf, &cap, cap + 1, limit) < 0) {
				res->truncated = true;
				break;
			}
		}
		int r = recv_some(f, fd, buf, cap, &len, &last, FETCH_TIMEOUT_MS);

		if (r == 1)
			break;
		if (r < 0) {
			/* A reset after data is the end of the stream for this page. */
			err = (r == -ECONNRESET || r == -EPIPE) && res->len ? 0 : r;
			break;
		}
		res->len = len - header_len;
	}
	if (err)
		goto out;
	if (res->chunked) {
		bool whole;
		res->len = dechunk(buf + header_len, res->len, &whole);
		res->incomplete = !whole && !res->no_body && !res->truncated;
	} else {
		res->incomplete = !res->no_body && !res->truncated && res->len < res->content_length;
	}
	if (res->len > FETCH_MAX) {
		res->len = FETCH_MAX;
		res->truncated = true;
	}
	if (res->len >= cap && grow(&buf, &cap, res->len + 1, limit + 1) < 0) {
		err = -ENOMEM;
		goto out;
	}
	memmove(buf, buf + header_len, res->len);
	buf[res->len] = '\0';
	if (res->gzip && !res->no_body) {
		err = res->incomplete || res->truncated ? -EBADMSG : fetch_gunzip(&buf, &res->len);
		if (err)
			goto out;
	}
	res->body = buf;
	buf = NULL;
out:
	free(zip);
	free(buf);
	if (f->tls) {
		tls_failure(f, res, err);
		if (err) /* the close_notify is a courtesy: no waiting for a peer that isn't answering */
			set_timeout(fd, SO_SNDTIMEO, RETRY_MS);
		fw89_tls_destroy(f->tls);
		f->tls = NULL;
	}
	if (fd >= 0)
		close(fd);
#ifdef FW89_DIAGNOSTICS
	{
		uint32_t end = now_ms();
#define SINCE(m) (f->m ? (int)(f->m - f->t0) : -1)
		printf("fetch: timeline dns %d connect %d tls %d request %d answer %d end %d ms (err %d)\n",
		       SINCE(t_dns), SINCE(t_connect), SINCE(t_tls), SINCE(t_request), SINCE(t_answer),
		       (int)(end - f->t0), err);
#undef SINCE
	}
#endif
	return err;
}

/* Whether the network ended an attempt with ERR, rather than the server's answer or the sink. */
static bool connection_lost(int err, const struct fetch_result *res) {
	if (res->status && !res->len)
		return false; /* a reconnect's answer without the rest of the file */
	switch (err) {
		case -ECONNRESET:
		case -ETIMEDOUT:
		case -EPIPE:
		case -ECONNABORTED:
		case -ECONNREFUSED:
		case -ENETUNREACH:
		case -ENETDOWN:
		case -EHOSTUNREACH:
		case -ENOTCONN:
			return true;
		case -ENOENT:
			return !res->status; /* the server's name */
		default:
			return false;
	}
}

/* Gives the network time to come back. False when cancelled. */
static bool wait_to_resume(struct fetch *f, unsigned retry) {
	uint32_t start = now_ms(), wait = retry ? 4 * FETCH_RESUME_WAIT_MS : FETCH_RESUME_WAIT_MS;

	set_state(f, FETCH_CONNECTING);
	while (!cancelled(f)) {
		if (now_ms() - start >= wait)
			return true;
		usleep(50000);
	}
	return false;
}

static void *run(void *arg) {
	struct fetch *f = arg;
	struct fetch_result *res = &f->res;
	unsigned offset = 0, total = 0;
	int err;
	for (unsigned retry = 0;; retry++) {
		err = attempt(f, offset, total);
		if (res->len) {
			offset = (unsigned)res->len;
			total = res->content_length;
		}
		if (!f->sink.write || !offset || retry >= 2 || !connection_lost(err, res))
			break;
		if (!wait_to_resume(f, retry)) {
			err = -ECANCELED;
			break;
		}
		/* Keep the sink, digest and progress. Require an exact byte range on the new socket. */
#ifdef FW89_DIAGNOSTICS
		printf("fetch: resuming %u/%u after %d\n", offset, total, err);
		f->t_answer = f->t_request = f->t_tls = f->t_connect = f->t_dns = 0;
#endif
		f->received = 0;
		memset(res, 0, sizeof(*res));
	}
	if (!err && f->transform)
		err = res->status == 200 && res->body && !res->incomplete && !res->truncated
		              ? f->transform(res)
		              : -EIO;
	res->err = err;
#ifdef FW89_DIAGNOSTICS
	if (err && f->sink.write)
		printf("fetch: stopped at %u/%u (err %d)\n", offset, total, err);
#endif
	if (err)
		res->len = 0;
	set_bytes(f, res->len);
	pthread_mutex_lock(&f->lock);
	f->p.finished = true;
	if (f->post)
		f->post(f->signal);
	bool dropped = f->dropped;
	pthread_mutex_unlock(&f->lock);
	if (dropped) {
		free(res->body);
		pthread_mutex_destroy(&f->lock);
		pthread_mutex_destroy(&f->sink_lock);
		free(f);
	}
	return NULL;
}

fetch *fetch_start(const struct url *u, int prio, int *err) {
	return fetch_stream(u, prio, err, NULL);
}

static fetch *launch(const struct url *u, int prio, int *err, const struct fetch_sink *sink,
        const char *description, int (*transform)(struct fetch_result *)) {
	struct fetch *f = calloc(1, sizeof(*f) + (description ? strlen(description) + 1 : 0));
	pthread_attr_t attr;
	int r;

	*err = -ENOMEM;
	if (!f)
		return NULL;
	f->url = *u;
	f->upload = description != NULL;
	if (description)
		strcpy(f->description, description);
	f->transform = transform;
	snprintf(f->agent, sizeof(f->agent), "FW89/%s (%s)", fw89_build_commit(),
	        fw89_device_model());
	if (sink)
		f->sink = *sink;
	pthread_mutex_init(&f->lock, NULL);
	pthread_mutex_init(&f->sink_lock, NULL);
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, FETCH_STACK_SIZE);
	if (prio > 0) {
		struct sched_param sp = {.sched_priority = prio};

		pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
		pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
		pthread_attr_setschedparam(&attr, &sp);
	}
	r = pthread_create(&f->thread, &attr, run, f);
	if (r != 0 && prio > 0) {
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		r = pthread_create(&f->thread, &attr, run, f);
	}
	pthread_attr_destroy(&attr);
	if (r != 0) {
		pthread_mutex_destroy(&f->lock);
		pthread_mutex_destroy(&f->sink_lock);
		free(f);
		*err = -r;
		return NULL;
	}
	return f;
}

fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink) {
	return launch(u, prio, err, sink, NULL, NULL);
}

fetch *fetch_transform(
        const struct url *u, int prio, int *err, int (*transform)(struct fetch_result *)) {
	return launch(u, prio, err, NULL, NULL, transform);
}

fetch *fetch_upload_logs(const struct url *u, int prio, int *err, const char *description) {
	if (!u->https) {
		*err = -EINVAL;
		return NULL;
	}
	return launch(u, prio, err, NULL, description ? description : "", NULL);
}

void fetch_get(fetch *f, struct fetch_progress *out) {
	pthread_mutex_lock(&f->lock);
	*out = f->p;
	pthread_mutex_unlock(&f->lock);
}

void fetch_cancel(fetch *f) {
	pthread_mutex_lock(&f->lock);
	f->cancel = true;
	pthread_mutex_unlock(&f->lock);
}

void fetch_drop(fetch *f) {
	pthread_t thread = f->thread;
	bool finished;

	fetch_cancel(f);
	/* The thread may need seconds to end; what the sink holds is free for another fetch now. */
	if (f->sink.discard) {
		pthread_mutex_lock(&f->sink_lock);
		f->sink_gone = true;
		f->sink.discard(f->sink.ctx);
		pthread_mutex_unlock(&f->sink_lock);
	}
	pthread_mutex_lock(&f->lock);
	finished = f->p.finished;
	f->dropped = !finished;
	pthread_mutex_unlock(&f->lock);
	if (finished) {
		struct fetch_result res;

		fetch_finish(f, &res);
		free(res.body);
	} else {
		pthread_detach(thread);
	}
}

int fetch_finish(fetch *f, struct fetch_result *res) {
	pthread_join(f->thread, NULL);
	*res = f->res;
	pthread_mutex_destroy(&f->lock);
	pthread_mutex_destroy(&f->sink_lock);
	free(f);
	return res->err;
}
