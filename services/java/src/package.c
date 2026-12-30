/* SPDX-License-Identifier: MIT */
/* The Java VM as the "javavm" library of the j2me package (D131): what
   services/java/src/vm_library.c calls for javad. */
#include <fw89/package.h>

FW89_LIBRARY("javavm", "1.0");
FW89_REQUIRES("core", "0.104");

FW89_EXPORT(vm_run);
FW89_EXPORT(vm_stop);
FW89_EXPORT(vm_shown);
FW89_EXPORT(midp_event_post);
FW89_EXPORT(midp_exit_post);
FW89_EXPORT(midp_exit_requested);
FW89_EXPORT(vm_last_ms);
