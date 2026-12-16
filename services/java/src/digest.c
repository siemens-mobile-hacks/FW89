/* SPDX-License-Identifier: MIT */
#include <kni.h>
#include <sni.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <string.h>

/* The configured software contexts contain no pointers. Store them in a
   GC-managed array between calls and use aligned local storage to run them. */
union hash_state {
	mbedtls_sha1_context sha1;
	mbedtls_sha256_context sha256;
};
_Static_assert(sizeof(union hash_state) <= 112, "MessageDigest.Hash.state capacity");

jboolean Java_java_security_MessageDigest_process(void) {
	jint size = KNI_GetParameterAsInt(1), off = KNI_GetParameterAsInt(4);
	jint len = KNI_GetParameterAsInt(5);
	jboolean finish = KNI_GetParameterAsBoolean(6);
	int rc = -1;
	KNI_StartHandles(2);
	KNI_DeclareHandle(state);
	KNI_DeclareHandle(data);
	KNI_GetParameterAsObject(2, state);
	KNI_GetParameterAsObject(3, data);
	int init = KNI_IsNullHandle(data);
	if ((size == 20 || size == 32) && !KNI_IsNullHandle(state) &&
	        KNI_GetArrayLength(state) >= (jint)sizeof(union hash_state) &&
	        (init ? !finish : off >= 0 && len >= 0 && off <= KNI_GetArrayLength(data) - len &&
	                                           (!finish || len == size))) {
		union hash_state ctx = {0};
		void *saved = SNI_GetRawArrayPointer(state);
		unsigned char *p = init ? NULL : (unsigned char *)SNI_GetRawArrayPointer(data) + off;
		if (!init)
			memcpy(&ctx, saved, sizeof(ctx));
		if (size == 20) {
			rc = init ? mbedtls_sha1_starts(&ctx.sha1)
			          : finish ? mbedtls_sha1_finish(&ctx.sha1, p)
			                   : mbedtls_sha1_update(&ctx.sha1, p, len);
		} else {
			rc = init ? mbedtls_sha256_starts(&ctx.sha256, 0)
			          : finish ? mbedtls_sha256_finish(&ctx.sha256, p)
			                   : mbedtls_sha256_update(&ctx.sha256, p, len);
		}
		if (!rc && !finish)
			memcpy(saved, &ctx, sizeof(ctx));
		if (size == 20)
			mbedtls_sha1_free(&ctx.sha1);
		else
			mbedtls_sha256_free(&ctx.sha256);
	}
	KNI_EndHandles();
	KNI_ReturnBoolean(rc == 0);
}
