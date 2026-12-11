/* SPDX-License-Identifier: MIT */
/* FW89's jconfigint.h for libjpeg-turbo 3.2.1 (src/jconfigint.h.in as upstream's CMake fills it
   in with GCC), one file for the ARM926 and the host: size_t's size comes from the compiler. */
#define BUILD  "fw89"
#define HIDDEN  __attribute__((visibility("hidden")))
#undef inline
#define INLINE  __inline__ __attribute__((always_inline))
#define THREAD_LOCAL
#define PACKAGE_NAME  "libjpeg-turbo"
#define VERSION  "3.2.1"
#define SIZEOF_SIZE_T  __SIZEOF_SIZE_T__
#define HAVE_BUILTIN_CTZL
#define FALLTHROUGH  __attribute__((fallthrough));
#ifndef BITS_IN_JSAMPLE
#define BITS_IN_JSAMPLE  8
#endif
#undef C_ARITH_CODING_SUPPORTED
#undef D_ARITH_CODING_SUPPORTED
#undef WITH_SIMD
#if BITS_IN_JSAMPLE == 8
#define D_ARITH_CODING_SUPPORTED 1
#define SIMD_ARCHITECTURE  NONE
#endif
