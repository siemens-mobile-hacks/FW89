/* SPDX-License-Identifier: MIT */
/*
 * TLS for the test HTTP server (httpd.h, "fw89 httpd start --tls PORT"): Mbed TLS as a server
 * with the test certificate of httpd_tls.h (test/fixtures/tls/phone, made by
 * test/fixtures/tls/gen.py --embedded), for the browser's https:// to the phone itself
 * (doc/browser.md). Debug images and the host walks have it; release images get the stubs
 * below, so --tls fails there and the linker drops Mbed TLS's server side and the key.
 *
 * The key is in the repository on purpose: it is test material, and nothing trusts that CA
 * but the image's own TLS client, which httpd_tls_trust() tells (fw89_tls_trust). The
 * handshake and the record layer run on the server thread, on the accepted socket made
 * non-blocking: each wait for the socket is at most HTTPD_TLS_IDLE_MS.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "httpd.h"

#ifndef FW89_DEBUG

void httpd_tls_trust(void) {}

struct httpd_tls *httpd_tls_accept(int fd) {
	(void)fd;
	return NULL;
}

ssize_t httpd_tls_recv(struct httpd_tls *t, void *buf, size_t len) {
	(void)t;
	(void)buf;
	(void)len;
	return -EOPNOTSUPP;
}

ssize_t httpd_tls_send(struct httpd_tls *t, const void *buf, size_t len) {
	(void)t;
	(void)buf;
	(void)len;
	return -EOPNOTSUPP;
}

void httpd_tls_close(struct httpd_tls *t) {
	(void)t;
}

#else /* FW89_DEBUG */

#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h> /* the socket callbacks' error codes, not its sockets */
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <fw89/tls.h>

#include "httpd_tls.h"

#define HTTPD_TLS_IDLE_MS 5000

struct httpd_tls {
	int fd;
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	mbedtls_x509_crt ca, cert;
	mbedtls_pk_context pk;
};

/* The server's random numbers: the SDK's source (fw89_tls_random), the client's own. */
static int rng(void *ctx, unsigned char *out, size_t len) {
	(void)ctx;
	return fw89_tls_random(out, len) ? MBEDTLS_ERR_ENTROPY_SOURCE_FAILED : 0;
}

static int send_bio(void *ctx, const unsigned char *buf, size_t len) {
	struct httpd_tls *t = ctx;
	ssize_t r = send(t->fd, buf, len, 0);

	if (r < 0)
		return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE
		                                               : MBEDTLS_ERR_NET_SEND_FAILED;
	return (int)r;
}

static int recv_bio(void *ctx, unsigned char *buf, size_t len) {
	struct httpd_tls *t = ctx;
	ssize_t r = recv(t->fd, buf, len, 0);

	if (r < 0)
		return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ
		                                               : MBEDTLS_ERR_NET_RECV_FAILED;
	if (r == 0)
		return MBEDTLS_ERR_SSL_CONN_EOF;
	return (int)r;
}

/* Waits for the socket to be readable or writable; 1 when it is, 0 at the timeout. */
static int wait_fd(struct httpd_tls *t, short events) {
	struct pollfd pfd = {.fd = t->fd, .events = events};

	return poll(&pfd, 1, HTTPD_TLS_IDLE_MS);
}

void httpd_tls_trust(void) {
	static bool done;

	if (!done) {
		fw89_tls_trust(httpd_tls_ca, sizeof(httpd_tls_ca));
		done = true;
	}
}

struct httpd_tls *httpd_tls_accept(int fd) {
	struct httpd_tls *t = calloc(1, sizeof(*t));
	int flags = fcntl(fd, F_GETFL), ret;

	if (!t)
		return NULL;
	t->fd = fd;
	fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	mbedtls_x509_crt_init(&t->ca);
	mbedtls_x509_crt_init(&t->cert);
	mbedtls_pk_init(&t->pk);
	mbedtls_ssl_config_init(&t->conf);
	mbedtls_ssl_init(&t->ssl);
	ret = mbedtls_x509_crt_parse_der(&t->ca, httpd_tls_ca, sizeof(httpd_tls_ca));
	if (!ret)
		ret = mbedtls_x509_crt_parse_der(&t->cert, httpd_tls_cert, sizeof(httpd_tls_cert));
	if (!ret)
		ret = mbedtls_pk_parse_key(&t->pk, httpd_tls_key, sizeof(httpd_tls_key), NULL, 0, rng, NULL);
	if (!ret)
		ret = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_SERVER,
		                                  MBEDTLS_SSL_TRANSPORT_STREAM,
		                                  MBEDTLS_SSL_PRESET_DEFAULT);
	if (!ret) {
		mbedtls_ssl_conf_rng(&t->conf, rng, NULL);
		mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_NONE);
		mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, NULL);
		ret = mbedtls_ssl_conf_own_cert(&t->conf, &t->cert, &t->pk);
	}
	if (!ret)
		ret = mbedtls_ssl_setup(&t->ssl, &t->conf);
	if (!ret)
		mbedtls_ssl_set_bio(&t->ssl, t, send_bio, recv_bio, NULL);
	for (;;) {
		ret = mbedtls_ssl_handshake(&t->ssl);
		if (!ret)
			break;
		if (ret == MBEDTLS_ERR_SSL_WANT_READ && wait_fd(t, POLLIN) > 0)
			continue;
		if (ret == MBEDTLS_ERR_SSL_WANT_WRITE && wait_fd(t, POLLOUT) > 0)
			continue;
		break; /* failed, or the peer fell silent */
	}
	if (ret) {
		printf("httpd: tls handshake failed (-0x%04x)\n", -ret);
		fflush(stdout);
		httpd_tls_close(t);
		return NULL;
	}
	return t;
}

ssize_t httpd_tls_recv(struct httpd_tls *t, void *buf, size_t len) {
	for (;;) {
		int ret = mbedtls_ssl_read(&t->ssl, buf, len);
		if (ret >= 0)
			return ret;
		if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
			return 0;
		if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
			if (wait_fd(t, POLLIN) > 0)
				continue;
			return -ETIMEDOUT;
		}
		return -EIO;
	}
}

ssize_t httpd_tls_send(struct httpd_tls *t, const void *buf, size_t len) {
	for (;;) {
		int ret = mbedtls_ssl_write(&t->ssl, buf, len);

		if (ret >= 0)
			return ret;
		if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			if (wait_fd(t, POLLOUT) > 0)
				continue;
			return -ETIMEDOUT;
		}
		return -EIO;
	}
}

void httpd_tls_close(struct httpd_tls *t) {
	if (!t)
		return;
	mbedtls_ssl_close_notify(&t->ssl);
	mbedtls_ssl_free(&t->ssl);
	mbedtls_ssl_config_free(&t->conf);
	mbedtls_x509_crt_free(&t->cert);
	mbedtls_x509_crt_free(&t->ca);
	mbedtls_pk_free(&t->pk);
	free(t);
}

#endif /* FW89_DEBUG */
