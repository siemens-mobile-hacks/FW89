/* SPDX-License-Identifier: MIT */
/*
 * FW89's configuration of Mbed TLS: third_party/tls/CMakeLists.txt builds third_party/mbedtls
 * with this file as MBEDTLS_CONFIG_FILE, so nothing of the default mbedtls_config.h is read. A
 * TLS client for the SDK's fw89_tls_* calls (sdk/src/tls.c: the browser's HTTPS, doc/browser.md),
 * and the server side, which only debug images link (the test server's "fw89 httpd start --tls").
 *
 * What it accepts: TLS 1.2 and 1.3, ECDHE with X25519, P-256 and P-384, ECDSA and RSA
 * (PKCS#1 v1.5 and PSS, from 2048 bits) certificates, AES-GCM, SHA-256/384/512. No DTLS, no
 * SSL 3.0/TLS 1.0/1.1, no CBC, no MD5, no static RSA or DHE key exchange, no PSK, no session
 * resumption, no ALPN, no client certificates. SHA-1 and P-521 are compiled in only for the
 * root bundle (sdk/src/tls.c keeps P-521 out of the key exchange; the certificate profile
 * refuses SHA-1 inside a chain, and no TLS signature is made with it). The peer's chain is
 * verified against a root bundle in memory (tls_roots.c, generated from assets/tls/cacert.pem)
 * with the dates checked against the system clock.
 *
 * PSA crypto: Mbed TLS 3.6's TLS 1.3 does its key schedule, transcript hashes and key exchange
 * through PSA, so the PSA core is in (MBEDTLS_PSA_CRYPTO_C); everything else runs on the
 * legacy modules. PSA keeps no persistent keys (no key storage, no ITS, no file system), and
 * its random numbers come from the same source as the rest (MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG:
 * sdk/src/tls.c). Mbed TLS 3.6's TLS 1.3 also requires MBEDTLS_SSL_KEEP_PEER_CERTIFICATE.
 *
 * Size: no network sockets of Mbed TLS's own (the SDK's calls feed a socket the app
 * connected), 16 KiB input and 4 KiB output records (a session's buffers), AES tables in
 * flash, and a small bignum window (RSA verification's table: 16 instead of 64 products the
 * size of the modulus).
 */
#pragma once

#define MBEDTLS_AES_C
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CONSTANT_TIME_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
/* The NIST curves' fast reductions and combined multiplication. Without it P-256 and P-384 go
 * through generic division: a certificate chain's ECDSA verifications were 6-9 times slower
 * (tens of seconds for a handshake on the phone: tlsbench on a real EL71, README there). */
#define MBEDTLS_ECP_NIST_OPTIM
/* The bignum multiply in ARM code (the library is built in ARM mode for it, FW89_ARM_CODE):
 * on a real EL71 it takes a quarter off an RSA verification and a third off X25519's. */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECP_DP_SECP521R1_ENABLED /* one root's key; never a key exchange */
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_NO_DEFAULT_ENTROPY_SOURCES /* sdk/src/tls.c adds the phone's sources */
#define MBEDTLS_NO_PLATFORM_ENTROPY        /* /dev/urandom is read there, not by Mbed TLS */
#define MBEDTLS_GCM_C
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_HKDF_C                       /* TLS 1.3's key schedule (through PSA) */
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PLATFORM_GMTIME_R_ALT /* NuttX has no gmtime_r: sdk/src/tls.c has it */
#define MBEDTLS_PLATFORM_UTIL_C
#define MBEDTLS_PSA_CRYPTO_C            /* TLS 1.3 needs it (above) */
#define MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG /* the phone's own source, not PSA's second DRBG */
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA1_C /* three roots' self-signatures; never a chain's */
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE /* Mbed TLS 3.6's TLS 1.3 requires it */
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_THREADING_C     /* the PSA core is shared between threads */
#define MBEDTLS_THREADING_PTHREAD
#define MBEDTLS_VERSION_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT /* RSA-PSS certificate and handshake signatures */
#define MBEDTLS_X509_USE_C

#define MBEDTLS_MPI_WINDOW_SIZE 4
