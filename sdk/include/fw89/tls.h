/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fw89_tls fw89_tls;

enum fw89_tls_error {
	FW89_TLS_ERROR_NONE = 0,
	FW89_TLS_ERROR_HANDSHAKE,
	FW89_TLS_ERROR_UNTRUSTED,
	FW89_TLS_ERROR_EXPIRED,
	FW89_TLS_ERROR_WRONG_HOST,
	FW89_TLS_ERROR_CERTIFICATE,
	FW89_TLS_ERROR_CLOCK_NOT_SET,
	FW89_TLS_ERROR_SOCKET,
	FW89_TLS_ERROR_MEMORY,
	FW89_TLS_ERROR_INTERNAL
};

/* Worker only. Copies the host name and prepares trust data before the socket connects. Returns 0
 * or negative errno. Destroy once after a successful create. */
int fw89_tls_create(const char *host, fw89_tls **out);

/* Worker only. Destroys the session even if the handshake failed. The caller retains the socket and
 * closes it separately. */
void fw89_tls_destroy(fw89_tls *tls);

/* Returns the last error category while the session is live. Query before destroy. */
enum fw89_tls_error fw89_tls_get_error(const fw89_tls *tls);

/* Writes diagnostic text for a live session. Always terminates a nonempty buffer, truncating on a
 * character boundary. Do not branch on this text. */
void fw89_tls_get_error_text(const fw89_tls *tls, char *buffer, size_t size);

/* Worker only. Completes and verifies on the connected socket. Retry -EAGAIN with the same socket.
 * Other negative results end this handshake. */
int fw89_tls_handshake(fw89_tls *tls, int socket);

/* Worker only. Returns decrypted bytes, 0 for peer closure, -EAGAIN to retry or another negative
 * errno. */
int fw89_tls_read(fw89_tls *tls, void *buffer, size_t capacity);

/* Counts bytes received on the socket, including partial records. Use unsigned deltas to detect
 * progress. */
uint32_t fw89_tls_received_bytes(const fw89_tls *tls);

/* Worker only. Returns bytes accepted, possibly a short write. Retry the remaining suffix. On
 * -EAGAIN retry the same pending bytes. */
int fw89_tls_write(fw89_tls *tls, const void *data, size_t size);

#ifdef __cplusplus
}
#endif
