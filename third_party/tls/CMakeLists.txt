# SPDX-License-Identifier: MIT
#
# third_party/tls: Mbed TLS (third_party/mbedtls, Apache-2.0; THIRD_PARTY.md) as FW89 builds it,
# with FW89's configuration (fw89_mbedtls_config.h, as MBEDTLS_CONFIG_FILE): a TLS 1.2/1.3
# client with X.509 verification for the SDK's fw89_tls_* calls (sdk/src/tls.c: the browser's
# HTTPS, doc/browser.md), and the server side that only debug images link (the test HTTP
# server's --tls mode). The configuration is FW89's; the sources are the submodule's, compiled
# as they are (nothing under third_party/ gets the layer check or -Werror), and the linker
# drops what an image doesn't reference. The host tests build the same library from this file
# (test/host). The files are those the configuration enables: Mbed TLS's own build compiles
# all of library/, each file guarded by its feature macros.
#
# fw89_tls_roots(OUTVAR) names a C file in the build directory with the root bundle
# (assets/tls/cacert.pem as DER arrays, by tools/tls/gen_roots.py); the caller compiles it.
set(MBEDTLS "${FW89_ROOT}/third_party/mbedtls")

function(fw89_tls_roots outvar)
	set(c "${CMAKE_CURRENT_BINARY_DIR}/tls_roots.c")
	set(h "${CMAKE_CURRENT_BINARY_DIR}/tls_roots.h")
	add_custom_command(OUTPUT "${c}" "${h}"
		COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/tls/gen_roots.py" --out
			"${CMAKE_CURRENT_BINARY_DIR}"
		DEPENDS "${FW89_ROOT}/tools/tls/gen_roots.py" "${FW89_ROOT}/assets/tls/cacert.pem"
			"${FW89_ROOT}/assets/tls/PROVENANCE"
		COMMENT "Root certificates (assets/tls/cacert.pem)" VERBATIM)
	set(${outvar} "${c}" PARENT_SCOPE)
endfunction()

# The host tests add this directory more than once (test/host/browser, test/host/ui): one
# library; the function above runs each time, for the caller's build directory.
if(TARGET fw89_mbedtls)
	return()
endif()

add_library(fw89_mbedtls STATIC
	${MBEDTLS}/library/aes.c
	${MBEDTLS}/library/asn1parse.c
	${MBEDTLS}/library/asn1write.c
	${MBEDTLS}/library/bignum.c
	${MBEDTLS}/library/bignum_core.c
	${MBEDTLS}/library/bignum_mod.c
	${MBEDTLS}/library/bignum_mod_raw.c
	${MBEDTLS}/library/block_cipher.c
	${MBEDTLS}/library/cipher.c
	${MBEDTLS}/library/cipher_wrap.c
	${MBEDTLS}/library/constant_time.c
	${MBEDTLS}/library/ctr_drbg.c
	${MBEDTLS}/library/ecdh.c
	${MBEDTLS}/library/ecdsa.c
	${MBEDTLS}/library/ecp.c
	${MBEDTLS}/library/ecp_curves.c
	${MBEDTLS}/library/ecp_curves_new.c
	${MBEDTLS}/library/entropy.c
	${MBEDTLS}/library/gcm.c
	${MBEDTLS}/library/hkdf.c
	${MBEDTLS}/library/md.c
	${MBEDTLS}/library/oid.c
	${MBEDTLS}/library/pk.c
	${MBEDTLS}/library/pk_ecc.c
	${MBEDTLS}/library/pk_wrap.c
	${MBEDTLS}/library/pkparse.c
	${MBEDTLS}/library/platform_util.c
	${MBEDTLS}/library/psa_crypto.c
	${MBEDTLS}/library/psa_crypto_aead.c
	${MBEDTLS}/library/psa_crypto_cipher.c
	${MBEDTLS}/library/psa_crypto_client.c
	${MBEDTLS}/library/psa_crypto_driver_wrappers_no_static.c
	${MBEDTLS}/library/psa_crypto_ecp.c
	${MBEDTLS}/library/psa_crypto_ffdh.c
	${MBEDTLS}/library/psa_crypto_hash.c
	${MBEDTLS}/library/psa_crypto_mac.c
	${MBEDTLS}/library/psa_crypto_pake.c
	${MBEDTLS}/library/psa_crypto_random.c
	${MBEDTLS}/library/psa_crypto_rsa.c
	${MBEDTLS}/library/psa_crypto_se.c
	${MBEDTLS}/library/psa_crypto_slot_management.c
	${MBEDTLS}/library/psa_crypto_storage.c
	${MBEDTLS}/library/psa_util.c
	${MBEDTLS}/library/rsa.c
	${MBEDTLS}/library/rsa_alt_helpers.c
	${MBEDTLS}/library/sha1.c
	${MBEDTLS}/library/sha256.c
	${MBEDTLS}/library/sha512.c
	${MBEDTLS}/library/ssl_ciphersuites.c
	${MBEDTLS}/library/ssl_client.c
	${MBEDTLS}/library/ssl_msg.c
	${MBEDTLS}/library/ssl_tls.c
	${MBEDTLS}/library/ssl_tls12_client.c
	${MBEDTLS}/library/ssl_tls12_server.c
	${MBEDTLS}/library/ssl_tls13_client.c
	${MBEDTLS}/library/ssl_tls13_generic.c
	${MBEDTLS}/library/ssl_tls13_keys.c
	${MBEDTLS}/library/ssl_tls13_server.c
	${MBEDTLS}/library/threading.c
	${MBEDTLS}/library/version.c
	${MBEDTLS}/library/x509.c
	${MBEDTLS}/library/x509_crt.c
)
target_include_directories(fw89_mbedtls PUBLIC "${MBEDTLS}/include" "${MBEDTLS}/library"
	"${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(fw89_mbedtls PUBLIC MBEDTLS_CONFIG_FILE="fw89_mbedtls_config.h")
# The handshake's curve arithmetic is what a browser waits for, so the library is optimised in
# the debug builds too (their -Og took tens of seconds for a certificate chain).
target_compile_options(fw89_mbedtls PRIVATE -O2)
