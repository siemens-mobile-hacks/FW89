/* SPDX-License-Identifier: MIT */
/*
 * obexd: the serial port as a Siemens phone runs it for a PC (doc/obex.md). It answers AT
 * commands, serves the phone's folders over OBEX after AT^SQWE=3 (or AT^SBFB=1) and hands every
 * other line to the debug console. While a PC talks to the port the console's log is muted.
 *
 * One thread reads the port: the application command loop through obexd_readline(), or in
 * minimal targets obexd's own thread (obexd_start_thread()).
 */
#ifndef FW89_OBEXD_H
#define FW89_OBEXD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Opens the port; board is platform_board_name() ("el71", "s75", "s68", "c81"). 0 or -errno. */
int obexd_init(const char *board);

/* The next console line that is not an AT command, without its line end; AT commands and OBEX
   sessions in between are served. Returns 1 for a line, 0 on timeout or -1 on failure. */
int obexd_readline(char *buf, size_t size, int timeout_ms);
/* Ends the reader's current wait at once (it returns 0, as at its timeout): another thread has
   work for it (the UI's terminal queued a command). Never blocks. */
void obexd_wake(void);

/* Changes on each successful receive, including while the session is open. */
unsigned obexd_serial_reads(void);
/* Whether a PC's AT dialogue or OBEX session has the port: nobody drives its lines between two
   requests.
   False again when an open session has been silent for a minute. */
bool obexd_session(void);
/* USB took the connector. The reader must drop the previous serial session. */
void obexd_serial_detached(void);

/* Like obexd_readline(), but gives up after timeout_ms: 1 for a line, 0 for none. */
int obexd_wait_line(int timeout_ms);

/* Release builds: a thread that serves the port and ignores the other lines. 0 or -errno. */
int obexd_start_thread(void);

/* The last OBEX request that failed on the file system since the start, as the log line
   "obex: <it>" said it when the log was unmuted after the session: "PUT /data/x failed: EIO
   (Internal Server Error)". 1, or 0 when none has. */
int obexd_last_failure(char *buf, size_t size);

#ifdef FW89_DIAGNOSTICS
/* Called only by the owner of obexd_readline. */
bool obexd_binary_active(void);
void obexd_binary(void (*serve_port)(int,const uint32_t*,size_t),bool negotiate);
#endif

#endif
