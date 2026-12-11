/* SPDX-License-Identifier: MIT */
/*
 * A TLS client on a socket the app connected (doc/browser.md): for apps that do HTTP or another
 * protocol themselves (apps/browser/fetch.c). Mbed TLS (third_party/mbedtls, Apache-2.0) does
 * the TLS: 1.2 and 1.3 with ECDHE, ECDSA and RSA certificates, verified against the root
 * bundle of assets/tls/cacert.pem and whatever fw89_tls_trust() added, with the dates checked
 * against the clock. A clock that was never set (the RTC says so) or is before 2020 counts as
 * not set: the connection fails rather than
 * skipping the dates.
 *
 * The socket stays the app's: the calls send and receive through it and honour its timeouts
 * (SO_RCVTIMEO, SO_SNDTIMEO), so an app's poll loop with Cancel keeps working; TLS starts no
 * thread. Nothing here is for the UI thread: call it from the app's own thread.
 *
 *   fw89_tls *t = fw89_tls_new(host);   once per connection
 *   fw89_tls_open(t, fd)                0 once connected and verified; -EAGAIN: no data yet,
 *                                       call again; another negative errno: failed
 *   fw89_tls_read(t, buf, cap)          > 0: bytes; 0: the peer closed; -EAGAIN: nothing yet
 *   fw89_tls_write(t, buf, len)         the bytes written (fewer than len when the socket had
 *                                       enough: write the rest), a negative errno
 *   fw89_tls_close(t)                   also when open failed; the socket is the caller's
 *   fw89_tls_error(t), fw89_tls_error_text(t, buf, len)   why it failed, before the close
 *   fw89_tls_received(t)                bytes taken from the socket so far: progress while a
 *                                       record is still arriving
 *
 * A failure of TLS itself (a certificate refused, a handshake the server can't do) is -EPROTO
 * with fw89_tls_error(t) saying which; a socket error keeps its errno (-ECONNRESET, ...).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct fw89_tls fw89_tls;

enum fw89_tls_error {
	FW89_TLS_OK = 0,
	FW89_TLS_ERR_HANDSHAKE, /* the server speaks no TLS we accept: an old protocol, no common
	                         cipher, a broken handshake */
	FW89_TLS_ERR_UNTRUSTED, /* the certificate's issuer is not among the trusted roots */
	FW89_TLS_ERR_EXPIRED,   /* expired, or not yet valid */
	FW89_TLS_ERR_HOSTNAME,  /* the certificate is for another host */
	FW89_TLS_ERR_CERT,      /* any other certificate error */
	FW89_TLS_ERR_CLOCK,     /* the clock is not set (the RTC never was, or before 2020): no date can be checked */
	FW89_TLS_ERR_IO,        /* the socket failed: the call's errno says how */
	FW89_TLS_ERR_MEMORY,    /* -ENOMEM */
	FW89_TLS_ERR_INTERNAL,  /* the library failed otherwise: its code is in the error text */
};

/* A root certificate the phone trusts in addition to the bundle, from now until it restarts
   (kept in RAM: no setting yet): DER X.509. 0, -EINVAL when it is no certificate, -ENOMEM. */
int fw89_tls_trust(const uint8_t *der, size_t len);

/* A client for host, the name or IP literal the certificate must be for (copied). NULL and
   errno (-ENOMEM, -EINVAL when host is empty or too long). */
fw89_tls *fw89_tls_new(const char *host);

/* The handshake on fd, a connected socket, until it needs data from it: 0 done, -EAGAIN call
   again, a negative errno when it failed (the same one on every further call). */
int fw89_tls_open(fw89_tls *t, int fd);
/* Decrypted bytes, at most cap; 0 at the peer's end; -EAGAIN when none came in time. */
int fw89_tls_read(fw89_tls *t, void *buf, size_t cap);
/* Sends len bytes as far as the socket took them. */
int fw89_tls_write(fw89_tls *t, const void *buf, size_t len);
/* Tells the peer when the handshake completed, then frees t. */
void fw89_tls_close(fw89_tls *t);
enum fw89_tls_error fw89_tls_error(const fw89_tls *t);
/* A line for the log: the error above in English, with Mbed TLS's own code or the certificate
   flags. */
void fw89_tls_error_text(const fw89_tls *t, char *buf, size_t len);
/* The bytes read from the socket since fw89_tls_new, whole records or not. fw89_tls_open and
   fw89_tls_read return nothing until a record is complete, and a record can be 16 KiB, which a
   slow link (GPRS: a few hundred bytes a second) takes a minute to bring: a caller's "no answer
   for so long" timeout counts a change here as an answer. */
uint32_t fw89_tls_received(const fw89_tls *t);

/* len random bytes from the TLS client's source (NuttX's random pool): 0, -EINVAL without a
   buffer, -ENOENT when the phone has no random source, -EIO when it failed. */
int fw89_tls_random(uint8_t *buf, size_t len);
