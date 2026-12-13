/* SPDX-License-Identifier: MIT */
/*
 * The test HTTP server (httpd.c): one page on the loopback address, for the browser's tests
 * (doc/browser.md). Plain POSIX, so test/host/ui runs the same code for the host walk. With
 * tls, each connection is TLS (httpd_tls.c: Mbed TLS and the test certificate, debug images
 * and the host walks only).
 */
#pragma once

#include <stdbool.h>
#include <sys/types.h>

#define HTTPD_DEFAULT_PORT 80
#define HTTPD_TLS_DEFAULT_PORT 4443 /* the test server's https://, 443 is the real thing */

/* Serves on 127.0.0.1:port (0: any free port) from a thread of its own; 0, -EADDRINUSE while
 * it runs, another negative errno if the thread or the socket failed. With tls the server
 * speaks TLS on its connections (httpd_tls_accept). */
int httpd_start(unsigned port, bool tls);
/* Stops the thread and waits for it; 0, -ENOTCONN when it doesn't run. */
int httpd_stop(void);
/* The port it listens on (0 when stopped), whether with TLS, and the connections it served;
 * -ENOTCONN when stopped. */
int httpd_status(unsigned *port, bool *tls, unsigned *count);

/* Waits until ready, the idle timeout or a stop request. Returns poll's result,
 * zero on timeout or stop. */
int httpd_wait_fd(int fd, short events);

/* "fw89 httpd [start [PORT]] | start --tls [PORT] | stop | status". */
int httpd_cmd(int argc, char *argv[]);

/*
 * TLS for the server's connections (httpd_tls.c): Mbed TLS with the test certificate of
 * httpd_tls.h, for the browser's HTTPS on the phone alone. Debug images and the host walks
 * have it; release images get the stubs, so httpd_tls_accept answers NULL there.
 */
struct httpd_tls;
/* Makes the SDK's TLS client (fw89/tls.h) trust the test CA once: the browser then accepts
 * this server's certificate. */
void httpd_tls_trust(void);
/* Wraps an accepted socket in a TLS session after the handshake (the socket is made
 * non-blocking); NULL when the handshake failed or timed out (the socket stays open). */
struct httpd_tls *httpd_tls_accept(int fd);
/* As recv() and send() on the session: a short count, 0 at the peer's end, a negative errno.
 * Each waits for the socket up to the idle timeout. */
ssize_t httpd_tls_recv(struct httpd_tls *t, void *buf, size_t len);
ssize_t httpd_tls_send(struct httpd_tls *t, const void *buf, size_t len);
/* Sends close_notify and frees the session (not the socket). */
void httpd_tls_close(struct httpd_tls *t);
