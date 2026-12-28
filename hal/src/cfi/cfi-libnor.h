/* SPDX-License-Identifier: MIT */
#pragma once

/*
 * libnor 951ff60 has inline volatile accesses, with no bus hooks. Include the pinned
 * command drivers here so every access goes through the same guarded EBU path as the probe.
 * Pass CPU addresses as offsets: all die bases are aligned to the command and abort masks.
 * Keep the driver layer only. The polling layer would reset a still-busy die on timeout
 * and enter AMD protection modes outside the DYB guard.
 */
#include <libnor/nor.h>
#ifdef __arm__
/* Let --gc-sections discard unused entry points (including OTP) individually. */
#define CFI_STR_(n) #n
#define CFI_STR(n) CFI_STR_(n)
#undef __nor_xip
#define __nor_xip __attribute__((section(".ramfunc.nor." CFI_STR(__COUNTER__)), long_call))
#endif

#include "libnor/nor.c"
#include "libnor/nor-intel.c"
#include "libnor/nor-amd.c"
