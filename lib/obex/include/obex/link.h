/* SPDX-License-Identifier: MIT */
/*
 * The serial port as a Siemens phone runs it for a PC (doc/obex.md, "The port"): an AT command
 * interpreter, from which AT^SQWE=3 switches to raw OBEX packets and AT^SBFB=1 to OBEX in BFB
 * frames, and back. Raw OBEX ends with the escape "+++" between two seconds of silence (one each
 * side); BFB with an AT^SBFB=0 frame.
 *
 * AT+IPR=<baud> and BFB's speed frame switch the port's speed after their answer, as the stock
 * does. The start speed comes back when the escape or AT^SBFB=0 ends OBEX mode, when AT^SQWE=0
 * changes the mode, when the cable goes and when nothing valid arrives at a new speed.
 *
 * In AT mode the link also keeps the console's line: it echoes what is typed (printable ASCII,
 * while ATE1) and hands every line that is not an AT command to its caller, so the debug console
 * and a PC tool share the port. Backspace and DEL erase a character, Ctrl-C drops the line, the up
 * arrow brings back the last line handed over and the down arrow clears the line; other escape
 * sequences (ESC [ or ESC O ...) are skipped. Everything goes through the caller's ops; nothing here blocks,
 * sleeps or reads a clock: bytes come in with the time they arrived, and obex_link_poll() is
 * called when none came for as long as it asked.
 */
#ifndef FW89_OBEX_LINK_H
#define FW89_OBEX_LINK_H

#include <stddef.h>
#include <stdint.h>

#include <obex/bfb.h>
#include <obex/server.h>

#define OBEX_LINE_MAX 384

enum obex_link_mode {
	OBEX_LINK_AT,
	OBEX_LINK_RAW, /* AT^SQWE=3 */
	OBEX_LINK_BFB, /* AT^SBFB=1 */
};

struct obex_link_ops {
	void *ctx;
	/* Bytes to the port, exactly these. */
	void (*write)(void *ctx, const uint8_t *p, size_t n);
	/* On entering (1) and leaving (0) OBEX mode: the port carries binary data in between. */
	void (*data_mode)(void *ctx, int on);
	/* The port to baud, once what was written before has left it at the old speed. */
	void (*speed)(void *ctx, uint32_t baud);
};

/* What AT+CGMI, AT+CGMM, AT+CGMR and AT+CGSN answer; serial NULL answers ERROR. */
struct obex_ident {
	const char *manufacturer;
	const char *model;
	const char *revision;
	const char *serial;
};

struct obex_link_config {
	struct obex_ident ident;
	struct obex_server *server;
	struct obex_link_ops ops;
	uint32_t guard_ms;  /* the silence around "+++" */
	uint32_t stall_ms;  /* a packet that stops arriving for this long is dropped */
	uint32_t ack_ms;    /* BFB: a packet not acknowledged in this time after the poll that follows
	                       it is sent again */
	uint32_t baud;      /* the port's speed at start, which every fallback returns to */
	/* The fixed speeds AT+IPR and the BFB speed frame grant, ascending (doc/hw/usart-speed.md);
	   none: only baud. */
	const uint32_t *speeds;
	size_t nspeeds;
	/* After a switch, a valid AT line, OBEX request or BFB frame must come within this time, or
	   the port falls back to baud. A raw OBEX request that is arriving gets the time its length
	   takes at the port's speed on top. */
	uint32_t confirm_ms;
};

struct obex_link {
	struct obex_link_config cfg;
	enum obex_link_mode mode;
	/* AT */
	char line[OBEX_LINE_MAX + 1];
	size_t line_len;
	int line_over, after_cr;
	/* Line editing: an escape sequence being skipped (1 after ESC, 2 inside one) and the last
	   line handed to the caller, which the up arrow brings back. */
	int esc;
	char prev[OBEX_LINE_MAX + 1];
	int echo, quiet, verbose, sqwe;
	uint32_t at_count; /* AT command lines answered so far */
	/* Speed: the port's now, AT+IPR's value (0 at the start speed) and, after a switch, when it
	   happened while nothing valid came at the new speed yet. */
	uint32_t speed, ipr, switched_at;
	int unconfirmed;
	uint32_t pending; /* the speed the line being answered switches to after its answer, or 0 */
	/* OBEX */
	uint8_t *rx, *rsp, *tx;
	size_t rx_cap, rsp_cap, tx_cap;
	size_t got, need;
	int dropping;
	uint32_t last_rx;
	int esc_count;
	/* BFB */
	struct bfb_frame_rx frame;
	struct bfb_packet_rx packet;
	int rx_seq;         /* the last data packet's sequence number, -1 before the first */
	uint8_t tx_seq;
	int tx_first;
	size_t tx_len;      /* the last packet sent, kept for a resend */
	int tx_pending, tx_tries; /* tries 0: sent, and not polled since */
	uint32_t tx_sent;
};

/* 0, or -1 when the buffers (the server's max_packet and BFB's framing) can't be allocated. */
int obex_link_init(struct obex_link *l, const struct obex_link_config *cfg);
void obex_link_free(struct obex_link *l);

/* Bytes from the port at now_ms. Returns how many it took: all of them, or fewer when a line
   that is not an AT command ended, which is then in *line (else *line is NULL) until the next
   call. */
size_t obex_link_input(struct obex_link *l, const uint8_t *p, size_t n, uint32_t now_ms, const char **line);

/* Preview the next input before its echo. A read may end between the A and T:
   quiet other writers briefly for that prefix, without accepting it as a command. */
enum obex_at_preview { OBEX_AT_NONE, OBEX_AT_PREFIX, OBEX_AT_COMMAND };
enum obex_at_preview obex_link_at_coming(const struct obex_link *l, const uint8_t *p, size_t n);

/* Nothing came in until now_ms: completes an escape, drops a stalled packet, resends a BFB packet,
   falls back from a speed nothing valid came at. Returns the ms until it wants to be called
   again, or -1 for not before the next input. */
int obex_link_poll(struct obex_link *l, uint32_t now_ms);

/* The cable went away: the session ends, the port goes back to AT mode at its start speed. */
void obex_link_unplugged(struct obex_link *l);

#endif
