// SPDX-License-Identifier: MIT
#include "adb.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum {
	CNXN = 0x4e584e43,
	AUTH = 0x48545541,
	OPEN = 0x4e45504f,
	OKAY = 0x59414b4f,
	WRTE = 0x45545257,
	CLSE = 0x45534c43
};
struct header {
	uint32_t cmd, local, remote, len, sum, magic;
};
_Static_assert(sizeof(struct header) == 24, "ADB header");
enum { CONNECT_SECONDS = 10 };
struct stream {
	uint32_t id, peer;
	bool waiting, closing, connecting, shell2, reverse, pty, cr[2];
	time_t deadline; /* of connecting */
	struct adb_job job;
	uint8_t hdr[5];
	unsigned used;
	uint32_t left;
	uint8_t *pending;
	unsigned offset, size;
};
struct listener {
	int fd;
	unsigned port, to;
};
struct connection {
	struct header packet;
	unsigned pos;
	struct adb_io io;
	unsigned next, max;
	bool ready, challenge, failed;
	uint8_t token[20];
	struct stream streams[ADB_STREAMS];
	struct listener listeners[3];
	uint8_t in[ADB_MAX + 1], out[ADB_MAX];
};
static uint32_t sum(const uint8_t *p, unsigned n) {
	uint32_t v = 0;
	while (n--)
		v += *p++;
	return v;
}
static void send_packet(
        struct connection *c, uint32_t cmd, unsigned a, unsigned b, const void *p, unsigned n) {
	struct header h = {cmd, a, b, n, sum(p, n), ~cmd};
	if (c->failed || n > c->max || !c->io.write(c->io.ctx, &h, sizeof h) ||
	        (n && !c->io.write(c->io.ctx, p, n)))
		c->failed = true;
}
static void packet(struct connection *c, struct stream *s, unsigned op, const void *p, unsigned n) {
	send_packet(c, op, s->id, s->peer, p, n);
	if (op == WRTE)
		s->waiting = true;
}
static void close_stream(struct connection *c, struct stream *s) {
	if (s->peer)
		packet(c, s, CLSE, NULL, 0);
	adb_stop(&s->job);
	free(s->pending);
	s->id = 0;
}
/* An OPEN without a service. */
static void refuse(struct connection *c, struct stream *s) {
	unsigned peer = s->peer;
	s->peer = 0;
	close_stream(c, s);
	send_packet(c, CLSE, 0, peer, NULL, 0);
}
static struct stream *alloc_stream(struct connection *c, unsigned peer) {
	for (unsigned i = 0; i < ADB_STREAMS; i++) {
		struct stream *s = &c->streams[i];
		if (!s->id) {
			*s = (struct stream){.id = ++c->next, .peer = peer, .job = {-1, -1, -1, -1}};
			return s;
		}
	}
	return NULL;
}
static time_t seconds(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}
/* A client's connection may still be under way: see tcp_ready(). */
static int tcp(unsigned port, bool server, unsigned *actual) {
	if (port > 65535)
		return -1;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	if (!server)
		fcntl(fd, F_SETFL, O_NONBLOCK);
	struct sockaddr_in a = {.sin_family = AF_INET,
	        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
	        .sin_port = htons(port)};
	socklen_t len = sizeof a;
	if (server ? (bind(fd, (struct sockaddr *)&a, len) || listen(fd, 2) ||
	                     getsockname(fd, (struct sockaddr *)&a, &len))
	           : connect(fd, (struct sockaddr *)&a, len) && errno != EINPROGRESS) {
		close(fd);
		return -1;
	}
	if (actual)
		*actual = ntohs(a.sin_port);
	return fd;
}
static void attach(struct stream *s, int fd) {
	s->job.input = s->job.output = fd;
	fcntl(fd, F_SETFL, O_NONBLOCK);
}
/* Answers the OPEN once the connection is made or has failed. */
static bool tcp_ready(struct connection *c, struct stream *s) {
	struct pollfd p = {.fd = s->job.output, .events = POLLOUT};
	bool done = poll(&p, 1, 0) > 0;
	if (!done && seconds() < s->deadline)
		return false;
	if (!done || (p.revents & (POLLERR | POLLHUP))) {
		refuse(c, s);
		return false;
	}
	s->connecting = false;
	packet(c, s, OKAY, NULL, 0);
	return true;
}
static void reverse_request(struct connection *c, struct stream *s, const char *req) {
	unsigned port = 0, to = 0;
	char extra;
	char reply[256] = "FAIL000bbad request";
	bool add = !strncmp(req, "forward:", 8), remove = !strncmp(req, "killforward:", 12);
	bool all = !strcmp(req, "killforward-all"), list = !strcmp(req, "list-forward");
	bool norebind = add && !strncmp(req + 8, "norebind:", 9);
	if (add && sscanf(req + 8 + (norebind ? 9 : 0), "tcp:%u;tcp:%u%c", &port, &to, &extra) != 2)
		add = false;
	if (remove && sscanf(req + 12, "tcp:%u%c", &port, &extra) != 1)
		remove = false;
	struct listener *free_slot = NULL;
	unsigned len = 4;
	for (unsigned i = 0; i < 3; i++) {
		struct listener *l = &c->listeners[i];
		if (l->fd >= 0) {
			if (list)
				len += snprintf(
				        reply + len, sizeof reply - len, "FW89 tcp:%u tcp:%u\n", l->port, l->to);
			if (all || (remove && l->port == port)) {
				close(l->fd);
				l->fd = -1;
				strcpy(reply, "OKAY");
			}
			if (add && l->port == port) {
				if (!norebind && to && to <= 65535) {
					l->to = to;
					strcpy(reply, "OKAY");
				}
				add = false;
			}
		}
		if (l->fd < 0)
			free_slot = l;
	}
	if (all)
		strcpy(reply, "OKAY");
	if (list) {
		char h[12];
		snprintf(h, sizeof h, "%04x", len - 4);
		memcpy(reply, h, 4);
		reply[len] = 0;
	}
	if (add && free_slot && to && to <= 65535) {
		int fd = tcp(port, true, &free_slot->port);
		if (fd >= 0) {
			free_slot->fd = fd;
			free_slot->to = to;
			if (port)
				strcpy(reply, "OKAY");
			else {
				char p[12];
				int n = snprintf(p, sizeof p, "%u", free_slot->port);
				snprintf(reply, sizeof reply, "OKAY%04x%s", n, p);
			}
		}
	}
	packet(c, s, WRTE, reply, strlen(reply));
	s->closing = true;
}
static void accept_reverse(struct connection *c) {
	for (unsigned i = 0; i < 3; i++) {
		struct listener *l = &c->listeners[i];
		if (l->fd < 0)
			continue;
		struct pollfd p = {.fd = l->fd, .events = POLLIN};
		if (poll(&p, 1, 0) <= 0)
			continue;
		int fd = accept(l->fd, NULL, NULL);
		if (fd < 0)
			continue;
		struct stream *s = alloc_stream(c, 0);
		if (!s) {
			close(fd);
			continue;
		}
		attach(s, fd);
		s->reverse = true;
		char name[32];
		snprintf(name, sizeof name, "tcp:%u", l->to);
		packet(c, s, OPEN, name, strlen(name) + 1);
		s->waiting = true;
	}
}
static void open_service(struct connection *c, unsigned peer, char *name) {
	struct stream *s = alloc_stream(c, peer);
	if (!s) {
		send_packet(c, CLSE, 0, peer, NULL, 0);
		return;
	}
	if (!strncmp(name, "reverse:", 8)) {
		packet(c, s, OKAY, NULL, 0);
		reverse_request(c, s, name + 8);
		return;
	}
	unsigned port;
	char extra;
	if (sscanf(name, "tcp:%u%c", &port, &extra) == 1 && port) {
		int fd = tcp(port, false, NULL);
		if (fd < 0) {
			refuse(c, s);
			return;
		}
		attach(s, fd);
		s->connecting = true;
		s->deadline = seconds() + CONNECT_SECONDS;
	} else {
		s->shell2 = !strncmp(name, "shell,v2", 8);
		const char *colon = strchr(name, ':');
		s->pty = !strcmp(name, "shell:") ||
		        (s->shell2 && colon && colon - name >= 4 && !memcmp(colon - 4, ",pty", 4));
		if (!(s->shell2 || !strncmp(name, "shell:", 6) || !strncmp(name, "exec:", 5) ||
		            !strcmp(name, "sync:") || !strcmp(name, "reboot:")) ||
		        !strchr(name, ':') || !adb_spawn(&s->job, name)) {
			refuse(c, s);
			return;
		}
	}
	if (!s->connecting)
		packet(c, s, OKAY, NULL, 0);
}
static void connected(struct connection *c) {
	char b[192];
	int n = snprintf(b, sizeof b,
	        "device::ro.product.name=FW89;ro.product.model=%s;ro.product.device=%s;features=shell_"
	        "v2,sendrecv_v2,sendrecv_v2_lz4;",
	        c->io.model, c->io.model);
	send_packet(c, CNXN, 0x01000000, c->max, b, n);
	c->ready = true;
}
static void close_input(struct stream *s) {
	if (s->job.input >= 0 && s->job.input != s->job.output)
		close(s->job.input);
	s->job.input = -1;
}
// Only one unacknowledged write per stream. A blocked consumer must not stall other streams.
// Input that the service no longer reads is dropped: its last output and exit code still follow.
static void feed(struct connection *c, struct stream *s) {
	while (s->offset < s->size) {
		uint8_t *p = s->pending + s->offset;
		unsigned n = s->size - s->offset;
		if (s->shell2) {
			if (!s->left) {
				s->hdr[s->used++] = *p;
				s->offset++;
				if (s->used == 5) {
					s->used = 0;
					memcpy(&s->left, s->hdr + 1, 4);
					if (s->hdr[0] == 4)
						close_input(s);
				}
				continue;
			}
			if (n > s->left)
				n = s->left;
			if (s->hdr[0] != 0) {
				s->left -= n;
				s->offset += n;
				continue;
			}
		}
		if (s->job.input >= 0) {
			int k = write(s->job.input, p, n);
			if (k < 0 && (errno == EAGAIN || errno == EINTR))
				return;
			if (k > 0)
				n = k;
			else
				close_input(s);
		}
		if (s->shell2)
			s->left -= n;
		s->offset += n;
	}
	free(s->pending);
	s->pending = NULL;
	packet(c, s, OKAY, NULL, 0);
}
static void handle(struct connection *c, struct header *h) {
	unsigned a = h->local, b = h->remote, n = h->len;
	if (h->cmd == CNXN && !c->ready) {
		if (a < 0x01000000 || b < 256) {
			c->failed = true;
			return;
		}
		c->max = b < ADB_MAX ? b : ADB_MAX;
		if (!c->io.auth) {
			connected(c);
			return;
		}
		if (!(c->challenge = adb_token(c->token))) {
			c->failed = true;
			return;
		}
		send_packet(c, AUTH, 1, 0, c->token, 20);
		return;
	}
	if (!c->ready) {
		if (c->challenge && h->cmd == AUTH && a == 2 && n == 256 && adb_verify(c->token, c->in))
			connected(c);
		else
			c->failed = true;
		return;
	}
	if (h->cmd == OPEN && a && !b && n) {
		c->in[n] = 0;
		open_service(c, a, (char *)c->in);
		return;
	}
	for (unsigned i = 0; i < ADB_STREAMS && b; i++) {
		struct stream *s = &c->streams[i];
		if (s->id != b)
			continue;
		if (h->cmd == CLSE && (!a || a == s->peer)) {
			close_stream(c, s);
			return;
		}
		if (!s->peer && s->reverse && h->cmd == OKAY)
			s->peer = a;
		if (!a || s->peer != a)
			break;
		if (h->cmd == OKAY) {
			s->waiting = false;
			if (s->closing)
				close_stream(c, s);
			return;
		}
		if (h->cmd == WRTE && !s->pending) {
			s->pending = malloc(n + 1);
			if (!s->pending) {
				close_stream(c, s);
				return;
			}
			memcpy(s->pending, c->in, n);
			s->offset = 0;
			s->size = n;
			feed(c, s);
			return;
		}
	}
	if (h->cmd != CLSE)
		send_packet(c, CLSE, 0, a, NULL, 0);
}
static void pump(struct connection *c, struct stream *s) {
	if (s->connecting && !tcp_ready(c, s))
		return;
	if (s->pending)
		feed(c, s);
	if (!s->id || s->waiting)
		return;
	struct adb_job *j = &s->job;
	int skip = s->shell2 ? 5 : 0;
	for (int k = 0; k < 2; k++) {
		int fd = k ? j->error : j->output;
		if (fd < 0)
			continue;
		/* A pipe has no terminal output processing. Reserve space for CR before each LF. */
		unsigned room = c->max - skip;
		uint8_t *src = c->out + skip;
		if (s->pty) {
			room /= 2;
			src += room;
		}
		int n = read(fd, src, room);
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (n <= 0) {
			if (j->input == fd)
				j->input = -1;
			close(fd);
			if (k)
				j->error = -1;
			else
				j->output = -1;
			continue;
		}
		if (s->pty) {
			uint8_t *dst = c->out + skip;
			for (int i = 0; i < n; i++) {
				uint8_t ch = src[i];
				if (ch == '\n' && !s->cr[k])
					*dst++ = '\r';
				*dst++ = ch;
				s->cr[k] = ch == '\r';
			}
			n = dst - (c->out + skip);
		}
		if (skip) {
			c->out[0] = k + 1;
			memcpy(c->out + 1, &n, 4);
		}
		packet(c, s, WRTE, c->out, n + skip);
		return;
	}
	if (j->output < 0 && j->error < 0) {
		if (s->shell2) {
			uint8_t result[] = {3, 1, 0, 0, 0, 0};
			int status = adb_exit_code(j);
			if (status < 0)
				return;
			result[5] = status;
			packet(c, s, WRTE, result, sizeof result);
			s->closing = true;
		} else
			close_stream(c, s);
	}
}
static struct connection *create(struct adb_io io) {
	struct connection *c = calloc(1, sizeof *c);
	if (!c)
		return NULL;
	c->io = io;
	c->max = ADB_MAX;
	for (int i = 0; i < 3; i++)
		c->listeners[i].fd = -1;
	return c;
}

static void close_all(struct connection *c) {
	c->failed = true;
	for (int i = 0; i < ADB_STREAMS; i++)
		if (c->streams[i].id)
			close_stream(c, &c->streams[i]);
	for (int i = 0; i < 3; i++) {
		if (c->listeners[i].fd >= 0)
			close(c->listeners[i].fd);
		c->listeners[i].fd = -1;
	}
}

static bool step(struct connection *c, bool usb) {
	struct header *h = &c->packet;
	if (c->ready) {
		accept_reverse(c);
		for (int i = 0; i < ADB_STREAMS; i++)
			if (c->streams[i].id)
				pump(c, &c->streams[i]);
	}
	bool header = c->pos < sizeof *h;
	unsigned want = header ? sizeof *h - c->pos : sizeof *h + h->len - c->pos;
	void *buf = header ? (uint8_t *)h + c->pos : c->in + (c->pos - sizeof *h);
	int n = c->io.read(c->io.ctx, buf, want, 10);
	if (n < 0)
		return false;
	if (!n)
		return true;
	c->pos += n;
	if (c->pos < sizeof *h)
		return true;
	/* Only a payload's last packet is short. An earlier one of a header's size is the CNXN of an
	   adb server that replaced the one sending. */
	if (usb && !header && c->pos < sizeof *h + h->len && n % 64 == sizeof *h) {
		struct header next;
		memcpy(&next, (uint8_t *)buf + n - sizeof next, sizeof next);
		if (next.cmd == CNXN && next.magic == ~next.cmd) {
			*h = next;
			c->pos = sizeof *h;
			header = true;
		}
	}
	/* A restarted adb server may reopen the same interface without a
	   USB reset. Its CNXN starts a new session with a new payload limit. */
	if (usb && header && h->cmd == CNXN && h->magic == ~h->cmd) {
		printf("adb: USB received CNXN (%u bytes)\n", (unsigned)h->len);
		c->max = ADB_MAX;
		if (c->ready) {
			close_all(c);
			c->ready = c->failed = false;
		}
	}
	if (h->magic != ~h->cmd || h->len > c->max)
		return false;
	if (c->pos < sizeof *h + h->len)
		return true;
	if (h->cmd != CNXN && h->sum != sum(c->in, h->len))
		return false;
	handle(c, h);
	if (usb && h->cmd == CNXN && !c->failed)
		printf("adb: USB replied to CNXN\n");
	c->pos = 0;
	return !c->failed;
}

static void destroy(struct connection *c) {
	close_all(c);
	free(c);
}

int adb_run(struct adb_io io) {
	struct connection *c = create(io);
	if (!c)
		return -1;
	while (step(c, false)) {
	}
	destroy(c);
	return 0;
}

/* The USB worker interleaves one protocol step with servicing the disks. */
bool adb_usb_poll(const struct adb_io *io) {
	static struct connection *c;
	if (io && !c)
		c = create(*io);
	if (c && (!io || !step(c, true))) {
		destroy(c);
		c = NULL;
	}
	return c != NULL;
}
