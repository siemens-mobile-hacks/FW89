/* SPDX-License-Identifier: MIT */
/*
 * A native's array argument (gfx_kni.c, midp.c). The natives are found by name alone, so the
 * class that declares them, and with it the type of an argument, may be a jar's own.
 */
#pragma once

#include <kni.h>
#include <sni.h>

/* What the object of a handle is (phoneME patch 0026): the letter of an array's elements (Z B C S
   I J F D, L for objects), T for a String, 0 for null and everything else. Allocates nothing. */
int jvm_fw89_kind(jobject handle);

/* The array of handle arr when its elements are of kind, their number in *len; NULL when it is of
   another type, null or empty. */
static inline void *java_array(jobject arr, int kind, jint *len) {
	*len = jvm_fw89_kind(arr) == kind ? KNI_GetArrayLength(arr) : 0;
	return *len > 0 ? SNI_GetRawArrayPointer(arr) : NULL;
}
