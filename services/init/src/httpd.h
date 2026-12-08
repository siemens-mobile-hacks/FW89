/* SPDX-License-Identifier: MIT */
/*
 * The test HTTP server (httpd.c): one page on the loopback address, for the browser's tests
 * (doc/browser.md). Plain POSIX, so test/host/ui runs the same code for the host walk.
 */
#pragma once

#include <stdbool.h>

#define HTTPD_DEFAULT_PORT 80

/* Serves on 127.0.0.1:port (0: any free port) from a thread of its own; 0, -EADDRINUSE while
 * it runs, another negative errno if the thread or the socket failed. */
int httpd_start(unsigned port);
/* Stops the thread and waits for it; 0, -ENOTCONN when it doesn't run. */
int httpd_stop(void);
/* The port it listens on (0 when stopped) and the connections it served; -ENOTCONN when
 * stopped. */
int httpd_status(unsigned *port, unsigned *count);

/* "fw89 httpd [start [PORT]] | stop | status". */
int httpd_cmd(int argc, char *argv[]);
