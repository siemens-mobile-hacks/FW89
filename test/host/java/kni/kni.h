/* SPDX-License-Identifier: MIT */
/*
 * The part of phoneME's KNI that FW89's natives use, for the host tests of the real sources
 * (test_natives.c). A handle points to a slot with the object, as in the VM. Whatever allocates
 * on the Java heap there (KNI_FindClass, a new string or array) moves every array here and frees
 * its old memory, so AddressSanitizer catches an address kept over such a call.
 */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* NuttX's initializer of an unnamed semaphore, for midp.c: glibc has none. */
#define SEM_INITIALIZER(count) {{(count)}}

typedef int32_t jint;
typedef int64_t jlong;
typedef uint8_t jboolean;
typedef uint16_t jchar;
typedef int8_t jbyte;
typedef int16_t jshort;
typedef float jfloat;
typedef jint jsize;

struct object {
	char kind; /* the class's letter: B S C I F J, L an object array, T a string */
	jint len;
	void *data;
};
typedef struct object *jobject;
typedef jobject jclass, jstring, jarray, jobjectArray;

union kni_param {
	jint i;
	jlong j;
	struct object *o;
};
/* The native's parameters, one-based as KNI has them. */
extern union kni_param kni_params[32];

struct object *kni_object(jobject handle);
jobject kni_declare(jobject *slot, int *left);

#define KNI_StartHandles(n) \
	{                       \
		int kni_left = (n); \
		(void)kni_left
#define KNI_DeclareHandle(h)   \
	jobject h##_slot = NULL;   \
	jobject h = kni_declare(&h##_slot, &kni_left)
#define KNI_EndHandles() }
#define KNI_EndHandlesAndReturnObject(h) \
	return kni_object(h);                \
	}
#define KNI_IsNullHandle(h)  (kni_object(h) == NULL)
#define KNI_ReleaseHandle(h) (*(jobject *)(void *)(h) = NULL)

#define KNI_GetParameterAsInt(n)     (kni_params[n].i)
#define KNI_GetParameterAsLong(n)    (kni_params[n].j)
#define KNI_GetParameterAsBoolean(n) ((jboolean)kni_params[n].i)
#define KNI_GetParameterAsObject(n, h) (*(jobject *)(void *)(h) = kni_params[n].o)
#define KNI_ReturnVoid()     return
#define KNI_ReturnInt(x)     return (x)
#define KNI_ReturnLong(x)    return (x)
#define KNI_ReturnBoolean(x) return (x)

void KNI_FindClass(const char *name, jclass c);
jboolean KNI_IsInstanceOf(jobject h, jclass c);
jboolean KNI_IsSameObject(jobject a, jobject b);
jsize KNI_GetArrayLength(jarray h);
jsize KNI_GetStringLength(jstring h);
void KNI_GetStringRegion(jstring h, jsize off, jsize n, jchar *out);
void KNI_NewStringUTF(const char *s, jstring h);
void KNI_SetObjectArrayElement(jobjectArray h, jsize i, jobject from);
jint KNI_ThrowNew(const char *name, const char *message);
