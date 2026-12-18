/* SPDX-License-Identifier: MIT */
#pragma once

/* Moves syslog to whole writes on /dev/console (fw89_syslog.c). */
void fw89_syslog_initialize(void);

/* One syslog() line in one syslog_write(): syslog() itself writes a line in SYSLOG_BUFSIZE
   (64-byte) pieces, and another thread's output can land between two of them. FMT ends in "\n";
   a line over 255 bytes is cut and keeps its LF. 256 bytes of stack: task context only. */
void fw89_syslog_line(int priority, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
