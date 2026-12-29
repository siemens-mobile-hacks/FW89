// SPDX-License-Identifier: MIT
#include "adb.h"
#include <mbedtls/rsa.h>

bool adb_signature(const uint8_t modulus[256], const uint8_t token[20], const uint8_t sig[256]) {
	const uint8_t e[] = {1, 0, 1};
	mbedtls_rsa_context rsa;
	mbedtls_rsa_init(&rsa);
	bool ok = !mbedtls_rsa_import_raw(&rsa, modulus, 256, NULL, 0, NULL, 0, NULL, 0, e, sizeof e) &&
	          !mbedtls_rsa_complete(&rsa) && !mbedtls_rsa_check_pubkey(&rsa) &&
	          mbedtls_rsa_get_len(&rsa) == 256 &&
	          !mbedtls_rsa_pkcs1_verify(&rsa, MBEDTLS_MD_SHA1, 20, token, sig);
	mbedtls_rsa_free(&rsa);
	return ok;
}
