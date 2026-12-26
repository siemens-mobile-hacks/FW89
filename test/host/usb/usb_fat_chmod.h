/* SPDX-License-Identifier: MIT */
/* The firmware's FatFs, with f_chmod() for the PC's side of a test. */
#pragma once
#include <usb_fat.h>
#undef FF_USE_CHMOD
#define FF_USE_CHMOD 1
