/* SPDX-License-Identifier: MIT */
/* libvpx for newlib: its prototypes use unsigned int where newlib's uint32_t is unsigned long. */
#undef __UINT32_TYPE__
#define __UINT32_TYPE__ unsigned int
#undef __INT32_TYPE__
#define __INT32_TYPE__ int
