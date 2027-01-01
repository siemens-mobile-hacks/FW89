/* SPDX-License-Identifier: MIT */
#include "port.h"
#include <fw89/system/url.h>
#include <fw89/tls.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

struct connection {
	int fd;
	fw89_tls *tls;
	struct connection *next;
};

static void disconnect(void *arg, void *handle) {
	struct game *g = arg;
	struct connection *c = handle;
	struct connection **p = &g->sockets;
	while (*p && *p != c)
		p = &(*p)->next;
	if (!*p)
		return;
	*p = c->next;
	if (c->tls)
		fw89_tls_destroy(c->tls);
	close(c->fd);
	free(c);
}
void nano_disconnect(struct game *g) {
	while (g->sockets)
		disconnect(g, g->sockets);
}
static struct connection *dial(struct game *g, const struct url *u, unsigned timeout) {
	struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *addr;
	if (getaddrinfo(u->host, NULL, &hints, &addr))
		return NULL;
	struct sockaddr_in sa = *(struct sockaddr_in *)addr->ai_addr;
	freeaddrinfo(addr);
	sa.sin_port = htons(url_port(u));
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return NULL;
	int flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
		goto fail;
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa))) {
		struct pollfd p = {.fd = fd, .events = POLLOUT};
		int error = 0;
		socklen_t size = sizeof(error);
		if (errno != EINPROGRESS ||
		        poll(&p, 1, timeout && timeout < 15000 ? timeout : 15000) <= 0 ||
		        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) || error)
			goto fail;
	}
	if (fcntl(fd, F_SETFL, flags) < 0)
		goto fail;
	struct timeval tv = {.tv_sec = 10};
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) ||
	        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)))
		goto fail;
	struct connection *c = calloc(1, sizeof(*c));
	if (!c)
		goto fail;
	c->fd = fd;
	c->next = g->sockets;
	g->sockets = c;
	if (u->https) {
		if (fw89_tls_create(u->host, &c->tls) || fw89_tls_handshake(c->tls, fd)) {
			disconnect(g, c);
			return NULL;
		}
	}
	return c;
fail:
	close(fd);
	return NULL;
}
static void *open_socket(
        void *arg, const char *url, nj_u4 timeout, nj_socket_info *info, char *err, nj_size cap) {
	struct url u;
	(void)info;
	if (!strncmp(url, "socket://", 9) && !url_parse(&u, url + 9)) {
		struct connection *c = dial(arg, &u, timeout);
		if (c)
			return c;
	}
	snprintf(err, cap, "TCP connection failed");
	return NULL;
}
static int read_socket(void *arg, void *handle, nj_u1 *buf, int len, nj_u4 ms) {
	(void)arg;
	struct connection *c = handle;
	struct pollfd p = {.fd = c->fd, .events = POLLIN};
	int rc = poll(&p, 1, ms > 1000 ? 1000 : ms);
	if (rc <= 0)
		return rc;
	rc = recv(c->fd, buf, len, 0);
	return rc > 0 ? rc : -1;
}
static int write_socket(void *arg, void *handle, const nj_u1 *buf, int len) {
	(void)arg;
	struct connection *c = handle;
	for (int offset = 0; offset < len;) {
		int n = c->tls ? fw89_tls_write(c->tls, buf + offset, len - offset)
		               : send(c->fd, buf + offset, len - offset, 0);
		if (n <= 0)
			return -1;
		offset += n;
	}
	return len;
}
static nj_status request(void *arg, const char *url, const char *method, const char *headers,
        const nj_u1 *body, nj_u4 size, int *status, char *response, nj_size cap, nj_u1 **out,
        nj_u4 *length, void *(*allocate)(void *, nj_u4), void *ctx) {
	struct url u;
	/* struct url has room for the Store's addresses. A game's path and query can be longer. */
	char server[URL_MAX + 1];
	const char *path = strstr(url, "://");
	if (!path)
		return NJ_ERR;
	path += 3 + strcspn(path + 3, "/?#");
	if (path - url > URL_MAX || strpbrk(method, " \r\n"))
		return NJ_ERR;
	memcpy(server, url, path - url);
	server[path - url] = 0;
	if (url_parse(&u, server))
		return NJ_ERR;
	int path_len = strcspn(path, "#");
	while (path_len && strchr(" \t\r\n", path[path_len - 1]))
		path_len--;
	for (int i = 0; i < path_len; i++)
		if ((unsigned char)path[i] <= ' ' || path[i] == 127)
			return NJ_ERR;
	char buf[8192];
	int n = snprintf(buf, sizeof(buf),
	        "%s %s%.*s HTTP/1.0\r\nHost: %s%s%s\r\nConnection: close\r\nContent-Length: %u\r\n",
	        method, *path == '/' ? "" : "/", path_len, path, u.host, *u.port ? ":" : "", u.port,
	        (unsigned)size);
	if (n < 0 || (size_t)n >= sizeof(buf))
		return NJ_ERR;
	while (headers && *headers) {
		size_t k = strcspn(headers, "\n");
		if (!k || k + n + 4 > sizeof(buf) || memchr(headers, '\r', k) || !memchr(headers, ':', k))
			return NJ_ERR;
		if (strncasecmp(headers, "Content-Length:", 15) && strncasecmp(headers, "Host:", 5) &&
		        strncasecmp(headers, "Connection:", 11) &&
		        strncasecmp(headers, "Transfer-Encoding:", 18)) {
			memcpy(buf + n, headers, k);
			n += k;
			memcpy(buf + n, "\r\n", 2);
			n += 2;
		}
		headers += k + (headers[k] != 0);
	}
	if ((size_t)n + 2 > sizeof(buf))
		return NJ_ERR;
	memcpy(buf + n, "\r\n", 2);
	struct connection *c = dial(arg, &u, 15000);
	if (!c)
		return NJ_ERR;
	nj_status result = NJ_ERR;
	char *data = NULL;
	size_t used = 0, limit = 0;
	if (write_socket(arg, c, (void *)buf, n + 2) < 0 || write_socket(arg, c, body, size) < 0)
		goto done;
	for (;;) {
		n = c->tls ? fw89_tls_read(c->tls, buf, sizeof(buf)) : recv(c->fd, buf, sizeof(buf), 0);
		if (!n)
			break;
		if (n < 0 || used + n > 1024 * 1024)
			goto done;
		if (used + n >= limit) {
			limit = 2 * (used + n) + 1;
			char *more = realloc(data, limit);
			if (!more)
				goto done;
			data = more;
		}
		memcpy(data + used, buf, n);
		used += n;
	}
	if (!used)
		goto done;
	data[used] = 0;
	char *payload = strstr(data, "\r\n\r\n");
	if (!payload || sscanf(data, "HTTP/%*d.%*d %d", status) != 1)
		goto done;
	char *line = strstr(data, "\r\n") + 2;
	payload += 4;
	size_t bytes = used - (payload - data), pos = 0;
	while (line < payload - 2) {
		char *end = strstr(line, "\r\n");
		if (!end || !strncasecmp(line, "Transfer-Encoding:", 18))
			goto done;
		if (!strncasecmp(line, "Content-Length:", 15) && strcmp(method, "HEAD") &&
		        strtoul(line + 15, NULL, 10) != bytes)
			goto done;
		size_t k = end - line;
		if (pos + k + 1 < cap) {
			memcpy(response + pos, line, k);
			pos += k;
			response[pos++] = '\n';
		}
		line = end + 2;
	}
	if (cap)
		response[pos] = 0;
	*out = bytes ? allocate(ctx, bytes) : NULL;
	if (bytes && !*out)
		goto done;
	if (bytes)
		memcpy(*out, payload, bytes);
	*length = bytes;
	result = NJ_OK;
done:
	free(data);
	disconnect(arg, c);
	return result;
}
void nano_network(nj_port *port) {
	port->socket_connect = open_socket;
	port->socket_read = read_socket;
	port->socket_write = write_socket;
	port->socket_close = disconnect;
	port->http_request = request;
}
