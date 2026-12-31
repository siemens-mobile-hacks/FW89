/* SPDX-License-Identifier: MIT */
/* fw89/tls.h: Mbed TLS (third_party/mbedtls, built by third_party/tls with
 * third_party/tls/fw89_mbedtls_config.h) behind a small API. The socket's own timeouts pace
 * every call: Mbed TLS's "want read" after a recv that timed out is -EAGAIN for the caller,
 * which calls again when it wants more.
 *
 * The roots: the bundle of assets/tls/cacert.pem (tls_roots.c, generated at the build) and the
 * roots fw89_tls_add_trusted_root() added, parsed once into a chain the sessions share.
 *
 * Random numbers: one generator for the whole phone, the legacy TLS code's and PSA's (TLS 1.3
 * runs its key schedule and key exchange through PSA, which asks mbedtls_psa_external_get_random):
 * a CTR_DRBG seeded from /dev/urandom, NuttX's entropy pool (CONFIG_CRYPTO_RANDOM_POOL, fed by
 * the interrupt timings and the board's seed, os/nuttx/boards/pmb887x/src), with the clocks mixed
 * in.
 */
#include <fw89/random.h>
#include <fw89/system/tls.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/debug.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h> /* the socket callbacks' error codes, not its sockets */
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto_extra.h>

#include <fw89/tls.h>
#include <platform/rtc.h>

#include "tls_roots.h"

#define TRUSTED_MAX 16
#define CLOCK_SET 1577836800 /* 1 January 2020: before it no date can be checked */

struct trusted {
	uint8_t *der;
	size_t len;
};

struct fw89_tls {
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	struct roots *roots;
	struct {
		int fd;
		int err; /* errno of the socket call that failed */
		uint32_t received;
	} io;
	struct {
		unsigned char buf[512]; /* a flight of handshake records; larger ones go out alone */
		size_t len;
	} out;
	char host[MBEDTLS_SSL_MAX_HOST_NAME_LEN];
	int err;         /* the first failure, a negative errno; 0 while all is well */
	int code;        /* Mbed TLS's own; 0 for a refused certificate */
	uint32_t verify; /* the certificate's verification flags */
	enum fw89_tls_error error;
	bool opened;
#ifdef FW89_DIAGNOSTICS
	struct {
		uint32_t start; /* the handshake's first step; 0 before */
		uint32_t io;    /* ms spent in the socket calls */
		uint32_t busy;  /* ms in the current state's steps, the socket's waits left out */
		uint32_t total; /* the same for the whole handshake */
	} tr;
#endif
};

struct roots;
static struct trusted trusted[TRUSTED_MAX];
static unsigned trusted_n;
static pthread_mutex_t trusted_lock = PTHREAD_MUTEX_INITIALIZER;

/* The trusted roots as one chain, parsed once for all sessions (a second on the phone: 113
   certificates). A session takes the current chain and releases it when it ends; a root
   trusted later makes a new chain for the sessions that follow, and the old one is freed once
   its last session is gone. */
struct roots {
	mbedtls_x509_crt chain;
	unsigned users;
	unsigned version;
};
static struct roots *g_roots;
static void roots_put(struct roots *r);
static unsigned trusted_version = 1;

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static bool g_rng_ready;
static pthread_mutex_t g_rng_lock = PTHREAD_MUTEX_INITIALIZER;

/* --- Entropy and time ----------------------------------------------------------------------- */

static int urandom(void *ctx, unsigned char *out, size_t len, size_t *olen) {
	int fd = open("/dev/urandom", O_RDONLY);
	size_t n = 0;
	(void)ctx;
	if (fd < 0)
		return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
	while (n < len) {
		ssize_t r = read(fd, out + n, len - n);
		if (r <= 0)
			break;
		n += (size_t)r;
	}
	close(fd);
	*olen = n;
	return n == len ? 0 : MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
}

/* Timings and addresses: no entropy to speak of, but different from run to run. */
static int jitter(void *ctx, unsigned char *out, size_t len, size_t *olen) {
	struct timespec mono, real;
	uintptr_t p = (uintptr_t)&len;
	size_t n = 0;
	(void)ctx;
	clock_gettime(CLOCK_MONOTONIC, &mono);
	clock_gettime(CLOCK_REALTIME, &real);
	if (len >= 8) {
		memcpy(out, &mono.tv_nsec, 4);
		memcpy(out + 4, &real.tv_nsec, 4);
		n = 8;
	}
	if (len >= n + sizeof(p)) {
		memcpy(out + n, &p, sizeof(p));
		n += sizeof(p);
	}
	*olen = n;
	return 0;
}

/* Seeds the generator once. -ENOENT when /dev/urandom is missing: the configuration lacks the
 * entropy pool (os/nuttx/boards/pmb887x/configs/common/net.defconfig). With g_rng_lock held. */
static int rng_init(void) {
	int ret;

	if (g_rng_ready)
		return 0;
	mbedtls_entropy_init(&g_entropy);
	mbedtls_ctr_drbg_init(&g_drbg);
	mbedtls_entropy_add_source(&g_entropy, urandom, NULL, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
	mbedtls_entropy_add_source(&g_entropy, jitter, NULL, 0, MBEDTLS_ENTROPY_SOURCE_WEAK);
	ret = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
	                            (const unsigned char *)"FW89 TLS", 8);
	if (ret) {
		mbedtls_ctr_drbg_free(&g_drbg);
		mbedtls_entropy_free(&g_entropy);
		return ret == MBEDTLS_ERR_ENTROPY_SOURCE_FAILED ||
		               ret == MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED ||
		               ret == MBEDTLS_ERR_ENTROPY_NO_SOURCES_DEFINED ||
		               ret == MBEDTLS_ERR_ENTROPY_NO_STRONG_SOURCE ?
		               -ENOENT :
		               -EIO;
	}
	g_rng_ready = true;
	return 0;
}

/* The TLS sessions' f_rng: one generator between the phone's threads. */
static int rng_bytes(void *ctx, unsigned char *out, size_t len) {
	int ret;
	(void)ctx;
	pthread_mutex_lock(&g_rng_lock);
	ret = rng_init();
	if (!ret)
		ret = mbedtls_ctr_drbg_random(&g_drbg, out, len);
	pthread_mutex_unlock(&g_rng_lock);
	return ret;
}

int fw89_random_fill(void *buf, size_t len) {
	int ret;

	if (!buf)
		return -EINVAL;
	ret = rng_bytes(NULL, buf, len);

	if (!ret)
		return 0;
	pthread_mutex_lock(&g_rng_lock);
	ret = g_rng_ready ? -EIO : -ENOENT;
	pthread_mutex_unlock(&g_rng_lock);
	return ret;
}

/* PSA's random numbers (MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG): the same generator. */
psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx,
        uint8_t *out, size_t out_size, size_t *out_length) {
	(void)ctx;
	*out_length = out_size;
	return rng_bytes(NULL, out, out_size) ? PSA_ERROR_INSUFFICIENT_ENTROPY : PSA_SUCCESS;
}

/* mbedtls_platform_gmtime_r (MBEDTLS_PLATFORM_GMTIME_R_ALT): NuttX has no gmtime_r. Days to a
   civil date by Howard Hinnant's algorithm (public domain). */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf) {
	int64_t days = (int64_t)*tt / 86400, secs = (int64_t)*tt % 86400, z, era, y;
	unsigned doe, yoe, doy, mp, m, d;

	if (secs < 0) {
		secs += 86400;
		days--;
	}
	z = days + 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = (unsigned)(z - era * 146097);
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = (int64_t)yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	y += m <= 2;
	memset(tm_buf, 0, sizeof(*tm_buf));
	tm_buf->tm_year = (int)y - 1900;
	tm_buf->tm_mon = (int)m - 1;
	tm_buf->tm_mday = (int)d;
	tm_buf->tm_hour = (int)(secs / 3600);
	tm_buf->tm_min = (int)(secs / 60 % 60);
	tm_buf->tm_sec = (int)(secs % 60);
	tm_buf->tm_wday = (int)((days % 7 + 11) % 7); /* 1 January 1970 was a Thursday */
	return tm_buf;
}

/* Whether a certificate's dates can be checked: the RTC was set or kept its time (not the
   default date of a phone that never had one), and the time is from 2020 on. */
static bool clock_set(void) {
	return rtc_state() == RTC_STATE_OK && time(NULL) >= (time_t)CLOCK_SET;
}

/* --- The handshake's timeline (application images) ------------------------------------------------ */

#ifdef FW89_DIAGNOSTICS
static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static const char *state_name(int s) {
	static const char *const names[] = {
		"hello-request", "client-hello", "server-hello", "server-cert", "server-kex",
		"cert-request", "server-hello-done", "client-cert", "client-kex", "cert-verify",
		"client-ccs", "client-finished", "server-ccs", "server-finished", "flush", "wrapup",
		"ticket", "hvr", "hrr", "enc-ext", "eoed", "client-cert-verify", "ccs-after-finished",
		"ccs-before-hello2", "server-ccs", "ccs-after-hello", "ccs-after-hrr", "over",
	};

	return s >= 0 && (size_t)s < sizeof(names) / sizeof(names[0]) ? names[s] : "?";
}
#define TRACE_IO_START uint32_t io_t0 = now_ms()
#define TRACE_IO_END   (t->tr.io += now_ms() - io_t0)
#else
#define TRACE_IO_START
#define TRACE_IO_END
#endif

/* --- The socket ----------------------------------------------------------------------------- */

/*
 * Records go out together: Mbed TLS hands over each record of a flight on its own (TLS 1.3's
 * ChangeCipherSpec and Finished; TLS 1.2's key exchange, ChangeCipherSpec and Finished), and a send
 * each can make a packet each, which costs time over GPRS. They wait in the session until Mbed TLS
 * wants to read or the call that made them ends (flush()).
 */
static int send_raw(struct fw89_tls *t, const unsigned char *buf, size_t len) {
	TRACE_IO_START;
	ssize_t n = send(t->io.fd, buf, len, 0);

	TRACE_IO_END;
#ifdef FW89_DIAGNOSTICS
	if (!t->opened && t->tr.start)
		printf("tls: send %u B at +%u ms, taken in %u ms\n", (unsigned)len,
		       (unsigned)(io_t0 - t->tr.start), (unsigned)(now_ms() - io_t0));
#endif
	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
			return MBEDTLS_ERR_SSL_WANT_WRITE;
		t->io.err = errno;
		return MBEDTLS_ERR_NET_SEND_FAILED;
	}
	return (int)n;
}

/* The records waiting: 0 once they are all out, else Mbed TLS's code (WANT_WRITE when the
   socket's wait ended first; the rest still waits). */
static int flush(struct fw89_tls *t) {
	while (t->out.len) {
		int n = send_raw(t, t->out.buf, t->out.len);

		if (n < 0)
			return n;
		memmove(t->out.buf, t->out.buf + n, t->out.len - (size_t)n);
		t->out.len -= (size_t)n;
	}
	return 0;
}

static int tls_recv(void *ctx, unsigned char *buf, size_t len) {
	struct fw89_tls *t = ctx;
	int ret = flush(t);

	if (ret)
		return ret;
	TRACE_IO_START;
	ssize_t n = recv(t->io.fd, buf, len, 0);

	TRACE_IO_END;
	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
			return MBEDTLS_ERR_SSL_WANT_READ;
		t->io.err = errno;
		return MBEDTLS_ERR_NET_RECV_FAILED;
	}
	t->io.received += (uint32_t)n;
	return (int)n;
}

static int tls_send(void *ctx, const unsigned char *buf, size_t len) {
	struct fw89_tls *t = ctx;
	int ret;

	if (t->out.len + len > sizeof(t->out.buf)) {
		ret = flush(t);
		if (ret)
			return ret;
		if (len > sizeof(t->out.buf))
			return send_raw(t, buf, len);
	}
	memcpy(t->out.buf + t->out.len, buf, len);
	t->out.len += len;
	return (int)len;
}

/* --- Errors --------------------------------------------------------------------------------- */

/* Mbed TLS adds a low-level code, the cause, to a high-level one (mbedtls/error.h). */
static bool memory_failed(int code) {
	int cause = -(-code & 0x7F);
	if (cause == MBEDTLS_ERR_MPI_ALLOC_FAILED || cause == MBEDTLS_ERR_ASN1_ALLOC_FAILED)
		return true;
	return code == MBEDTLS_ERR_SSL_ALLOC_FAILED || code == MBEDTLS_ERR_X509_ALLOC_FAILED ||
	       code == MBEDTLS_ERR_ECP_ALLOC_FAILED || code == MBEDTLS_ERR_MD_ALLOC_FAILED ||
	       code == MBEDTLS_ERR_PK_ALLOC_FAILED || code == MBEDTLS_ERR_CIPHER_ALLOC_FAILED;
}

/* A failed call, ret being Mbed TLS's code, becomes the errno the caller sees; the first failure
   is the one reported. */
static int failed(struct fw89_tls *t, int ret) {
	if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
		return -EAGAIN;
	if (t->err)
		return t->err;
	t->code = ret;
	if (t->io.err) {
		/* A socket failure before the handshake is over is the handshake's (the peer closed
		   or reset it: a plain HTTP server there, a version it refuses). */
		t->error = t->opened ? FW89_TLS_ERROR_SOCKET : FW89_TLS_ERROR_HANDSHAKE;
		t->err = -t->io.err;
	} else if (memory_failed(ret)) {
		t->error = FW89_TLS_ERROR_MEMORY;
		t->err = -ENOMEM;
	} else if (!t->opened) {
		/* Before the handshake is over: the peer's alert, a version it doesn't speak, a
		   server that isn't TLS, a malformed message. */
		t->error = FW89_TLS_ERROR_HANDSHAKE;
		t->err = -EPROTO;
	} else {
		t->error = FW89_TLS_ERROR_INTERNAL;
		t->err = -EPROTO;
	}
	return t->err;
}

static enum fw89_tls_error certificate_error(uint32_t flags) {
	if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
		return FW89_TLS_ERROR_UNTRUSTED;
	if (flags & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE))
		return FW89_TLS_ERROR_EXPIRED;
	if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
		return FW89_TLS_ERROR_WRONG_HOST;
	return FW89_TLS_ERROR_CERTIFICATE;
}

/* The verification's callback: the flags stay in the session for fw89_tls_get_error(). */
static int verified(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags) {
	struct fw89_tls *t = ctx;
	(void)crt;
	(void)depth;
	if (*flags && !t->verify)
		t->verify = *flags;
	return *flags ? MBEDTLS_ERR_X509_CERT_VERIFY_FAILED : 0;
}

#ifdef FW89_TLS_DEBUG
/* --wrap doesn't reach here: the smoke test builds tls.c with -DFW89_TLS_DEBUG and a fprintf. */
static void fw89_tls_log(void *ctx, int level, const char *file, int line, const char *str) {
	(void)ctx;
	(void)level;
	fprintf(stderr, "%s:%d: %s", file, line, str);
}
#endif

/* --- Sessions ------------------------------------------------------------------------------- */

static void free_session(struct fw89_tls *t) {
	mbedtls_ssl_free(&t->ssl);
	mbedtls_ssl_config_free(&t->conf);
	pthread_mutex_lock(&trusted_lock);
	roots_put(t->roots);
	pthread_mutex_unlock(&trusted_lock);
	free(t);
}

int fw89_tls_add_trusted_root(const uint8_t *der, size_t len) {
	mbedtls_x509_crt crt;
	int ret;

	if (!der || len < 16 || der[0] != 0x30)
		return -EINVAL;
	mbedtls_x509_crt_init(&crt);
	ret = mbedtls_x509_crt_parse_der(&crt, der, len);
	mbedtls_x509_crt_free(&crt);
	if (ret)
		return memory_failed(ret) ? -ENOMEM : -EINVAL;
	ret = 0;
	pthread_mutex_lock(&trusted_lock);
	if (trusted_n >= TRUSTED_MAX)
		ret = -ENOSPC;
	else {
		uint8_t *copy = malloc(len);
		if (!copy)
			ret = -ENOMEM;
		else {
			memcpy(copy, der, len);
			trusted[trusted_n].der = copy;
			trusted[trusted_n].len = len;
			trusted_n++;
			trusted_version++;
		}
	}
	pthread_mutex_unlock(&trusted_lock);
	return ret;
}

/* The bundle and the trusted roots as one chain. Each of them is known to parse (tools/tls checks
   the bundle, fw89_tls_add_trusted_root the others), so a failure is memory, whatever the code: a chain
   without that root would refuse its sites. */
static int parse_roots(struct roots *r) {
	const uint8_t *p = fw89_tls_roots_der;

	for (unsigned i = 0; i < fw89_tls_roots_count; i++) {
		size_t len = fw89_tls_roots_len[i];
		int ret = mbedtls_x509_crt_parse_der(&r->chain, p, len);
		if (ret)
			return -ENOMEM;
		p += len;
	}
	for (unsigned i = 0; i < trusted_n; i++)
		if (mbedtls_x509_crt_parse_der(&r->chain, trusted[i].der, trusted[i].len))
			return -ENOMEM;
	return 0;
}

/* With the lock held. */
static void roots_put(struct roots *r) {
	if (r && --r->users == 0) {
		mbedtls_x509_crt_free(&r->chain);
		free(r);
	}
}

/* With the lock held: the chain of the trusted roots as they are now, for the caller. */
static struct roots *roots_get(void) {
	struct roots *r = g_roots, *old = NULL;

	if (!r || r->version != trusted_version) {
		r = calloc(1, sizeof(*r));
		if (!r) {
			errno = ENOMEM;
			return NULL;
		}
		mbedtls_x509_crt_init(&r->chain);
		if (parse_roots(r)) {
			mbedtls_x509_crt_free(&r->chain);
			free(r);
			errno = ENOMEM;
			return NULL;
		}
		r->version = trusted_version;
		r->users = 1; /* the global's own reference: the chain outlives its sessions */
		old = g_roots;
		g_roots = r;
	}
	r->users++;
	roots_put(old); /* the global lets go of the chain that was replaced */
	return r;
}

/* The list replaces Mbed TLS's, so the TLS 1.3 suites must be in it too. */
static const int ciphersuites[] = {
	MBEDTLS_TLS1_3_AES_128_GCM_SHA256,
	MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
	MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
	MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
	0,
};

/* TLS 1.3's ClientHello carries a key share for the first group only; a server that prefers
 * another asks again (HelloRetryRequest), a round trip. X25519 first: P-256 is the cheaper on
 * the ARM926 (tlsbench on an EL71: 0.23 s for a key and a shared secret, X25519 0.37 s), but
 * servers prefer X25519 (example.com's asked for it again: 2.3 s more over GPRS). */
static const uint16_t groups[] = {
	MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
	MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
	0,
};

int fw89_tls_create(const char *host, fw89_tls **out) {
	struct fw89_tls *t;
	size_t n = host ? strlen(host) : 0;
	int ret;

	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!n || n >= sizeof(t->host))
		return -EINVAL;
	t = calloc(1, sizeof(*t));
	if (!t)
		return -ENOMEM;
	memcpy(t->host, host, n + 1);
	t->io.fd = -1;
	mbedtls_ssl_init(&t->ssl);
	mbedtls_ssl_config_init(&t->conf);
	pthread_mutex_lock(&g_rng_lock);
	ret = rng_init();
	pthread_mutex_unlock(&g_rng_lock);
	if (ret) {
		t->err = ret;
		t->error = ret == -ENOENT ? FW89_TLS_ERROR_INTERNAL : FW89_TLS_ERROR_SOCKET;
	} else {
		ret = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT,
		                                  MBEDTLS_SSL_TRANSPORT_STREAM,
		                                  MBEDTLS_SSL_PRESET_DEFAULT);
		if (!ret) {
			mbedtls_ssl_conf_rng(&t->conf, rng_bytes, NULL);
#ifdef FW89_TLS_DEBUG
			mbedtls_ssl_conf_dbg(&t->conf, fw89_tls_log, NULL);
#endif
			mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
			mbedtls_ssl_conf_verify(&t->conf, verified, t);
			mbedtls_ssl_conf_ciphersuites(&t->conf, ciphersuites);
			mbedtls_ssl_conf_groups(&t->conf, groups);
			pthread_mutex_lock(&trusted_lock);
			t->roots = roots_get();
			pthread_mutex_unlock(&trusted_lock);
			if (!t->roots) {
				t->error = FW89_TLS_ERROR_MEMORY;
				t->err = ret = -ENOMEM;
			}
		}
		if (!ret) {
			mbedtls_ssl_conf_ca_chain(&t->conf, &t->roots->chain, NULL);
			ret = mbedtls_ssl_setup(&t->ssl, &t->conf);
		}
		if (!ret) {
			mbedtls_ssl_set_bio(&t->ssl, t, tls_send, tls_recv, NULL);
			ret = mbedtls_ssl_set_hostname(&t->ssl, t->host);
		}
		if (ret)
			failed(t, ret);
	}
	if (t->err) {
		ret = t->err;
		free_session(t);
		return ret;
	}
	*out = t;
	return 0;
}

#ifdef FW89_DIAGNOSTICS
/* mbedtls_ssl_handshake()'s loop, with a line per state done: when (from the first step), the
   time computing in it (the socket's waits left out: other threads' time is in it), and the
   bytes taken from the socket by then. */
static int handshake(struct fw89_tls *t) {
	int ret = 0;

	while (!mbedtls_ssl_is_handshake_over(&t->ssl)) {
		int state = t->ssl.MBEDTLS_PRIVATE(state);
		uint32_t t0 = now_ms(), io0 = t->tr.io, busy;

		if (!t->tr.start)
			t->tr.start = t0 ? t0 : 1u;

		ret = mbedtls_ssl_handshake_step(&t->ssl);
		busy = (now_ms() - t0) - (t->tr.io - io0);
		t->tr.busy += busy;
		t->tr.total += busy;
		if (t->ssl.MBEDTLS_PRIVATE(state) != state) {
			printf("tls: %s done at +%u ms, busy %u ms, rx %u B\n", state_name(state),
			       (unsigned)(now_ms() - t->tr.start), (unsigned)t->tr.busy,
			       (unsigned)t->io.received);
			t->tr.busy = 0;
		}
		if (ret)
			return ret;
	}
	printf("tls: handshake %s %s in %u ms, busy %u ms, rx %u B\n", mbedtls_ssl_get_version(&t->ssl),
	       mbedtls_ssl_get_ciphersuite(&t->ssl), (unsigned)(now_ms() - t->tr.start),
	       (unsigned)t->tr.total, (unsigned)t->io.received);
	return 0;
}
#else
#define handshake(t) mbedtls_ssl_handshake(&(t)->ssl)
#endif

int fw89_tls_handshake(fw89_tls *t, int fd) {
	int ret;

	if (t->err)
		return t->err;
	t->io.fd = fd;
	t->io.err = 0;
	if (t->opened) {
		ret = flush(t);
		return ret ? failed(t, ret) : 0;
	}
	if (!clock_set()) {
		t->error = FW89_TLS_ERROR_CLOCK_NOT_SET;
		t->err = -EPROTO;
		return t->err;
	}
	ret = handshake(t);
	if (ret == 0) {
		t->opened = true;
		ret = flush(t); /* the client's last flight */
		return ret ? failed(t, ret) : 0;
	}
	if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || t->verify) {
		t->error = certificate_error(t->verify);
		t->err = -EPROTO;
		return t->err;
	}
	return failed(t, ret);
}

int fw89_tls_read(fw89_tls *t, void *buf, size_t cap) {
	int ret;

	if (t->err)
		return t->err;
	t->io.err = 0;
	ret = mbedtls_ssl_read(&t->ssl, buf, cap);
	if (ret >= 0 || ret == MBEDTLS_ERR_SSL_WANT_READ) {
		int r = flush(t); /* an answer of its own: an alert, a key update */

		if (r && r != MBEDTLS_ERR_SSL_WANT_WRITE)
			return failed(t, r);
	}
	if (ret >= 0)
		return ret;
	if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
		return 0;
	return failed(t, ret);
}

int fw89_tls_write(fw89_tls *t, const void *buf, size_t len) {
	int ret;

	if (t->err)
		return t->err;
	if (!len)
		return 0;
	t->io.err = 0;
	ret = mbedtls_ssl_write(&t->ssl, buf, len);
	if (ret >= 0) {
		int r = flush(t);

		/* Taken: what the socket hasn't yet goes out first at the next call. */
		if (r && r != MBEDTLS_ERR_SSL_WANT_WRITE)
			return failed(t, r);
		return ret;
	}
	return failed(t, ret);
}

void fw89_tls_destroy(fw89_tls *t) {
	if (!t)
		return;
	if (t->opened && !t->err) {
		mbedtls_ssl_close_notify(&t->ssl);
		(void)flush(t);
	}
	free_session(t);
}

enum fw89_tls_error fw89_tls_get_error(const fw89_tls *t) {
	return t->error;
}

uint32_t fw89_tls_received_bytes(const fw89_tls *t) {
	return t->io.received;
}

void fw89_tls_get_error_text(const fw89_tls *t, char *buf, size_t len) {
	static const char *const names[] = {
		[FW89_TLS_ERROR_NONE] = "",
		[FW89_TLS_ERROR_HANDSHAKE] = "handshake failed",
		[FW89_TLS_ERROR_UNTRUSTED] = "untrusted certificate",
		[FW89_TLS_ERROR_EXPIRED] = "certificate expired or not yet valid",
		[FW89_TLS_ERROR_WRONG_HOST] = "certificate is for another host",
		[FW89_TLS_ERROR_CERTIFICATE] = "certificate refused",
		[FW89_TLS_ERROR_CLOCK_NOT_SET] = "clock not set",
		[FW89_TLS_ERROR_SOCKET] = "socket error",
		[FW89_TLS_ERROR_MEMORY] = "out of memory",
		[FW89_TLS_ERROR_INTERNAL] = "TLS library error",
	};
	char flags[256];
	size_t n;

	if (t->verify) {
		/* Mbed TLS writes one line per flag: a comma-separated list in brackets. */
		char text[200] = "", *line = flags, *next;
		size_t o = 0;

		mbedtls_x509_crt_verify_info(flags, sizeof(flags), "", t->verify);
		while ((next = strchr(line, '\n')) != NULL) {
			*next = '\0';
			int r = snprintf(text + o, sizeof(text) - o, "%s%s", o ? ", " : "", line);
			if (r < 0 || (size_t)r >= sizeof(text) - o)
				break; /* the rest doesn't fit */
			o += (size_t)r;
			line = next + 1;
		}
		snprintf(buf, len, "%s (%s)", names[t->error], text);
		return;
	}
	n = (size_t)snprintf(buf, len, "%s", names[t->error]);
	if (n >= len)
		return;
	if (t->err && t->err != -EPROTO) /* the socket's errno */
		snprintf(buf + n, len - n, " (%d)", -t->err);
	else if (t->code) /* or Mbed TLS's code */
		snprintf(buf + n, len - n, " (0x%X)", -t->code);
}
