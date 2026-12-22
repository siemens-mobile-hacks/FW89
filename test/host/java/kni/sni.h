/* SPDX-License-Identifier: MIT */
/* SNI for the host tests of the natives (kni.h). */
#pragma once

#include <kni.h>

#define SNI_STRING_ARRAY 2

typedef struct {
	void *thread_id;
	void *reentry_data;
} JVMSPI_BlockedThreadInfo;

void *SNI_GetRawArrayPointer(jarray h);
void SNI_NewArray(jint type, jint size, jarray h);
void *SNI_GetReentryData(int *size);
void *SNI_AllocateReentryData(int size);
void SNI_BlockThread(void);
void SNI_UnblockThread(void *thread);
