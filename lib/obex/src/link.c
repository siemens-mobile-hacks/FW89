/* SPDX-License-Identifier: MIT */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <obex/link.h>
#include <obex/packet.h>

#define SQWE_IDLE 2 /* what AT^SQWE? gives on the stock EL71 and S75 before any AT^SQWE= */
#define BFB_RESENDS 3

static void out(struct obex_link *l, const void *p, size_t n) {
	if (n)
		l->cfg.ops.write(l->cfg.ops.ctx, p, n);
}

static void outs(struct obex_link *l, const char *s) {
	out(l, s, strlen(s));
}

/* --- speed (doc/hw/usart-speed.md) ------------------------------------------------------------ */

static void info(struct obex_link *l, const char *text);
static void send_frame(struct obex_link *l, uint8_t ch, const uint8_t *p, size_t n);

static int offered(const struct obex_link *l, uint32_t baud) {
	for (size_t i = 0; i < l->cfg.nspeeds; i++)
		if (l->cfg.speeds[i] == baud)
			return 1;
	return baud == l->cfg.baud;
}

/* After the answer has been written: the port to baud. At a speed other than the start one, input
   has to make sense within confirm_ms of its first byte (an AT line, a BFB frame, an OBEX request
   the server knows): right after the switch, and whenever input comes later, as it does from a
   client that starts over at another speed. A quiet port keeps its speed. */
static void switch_speed(struct obex_link *l, uint32_t baud) {
	if (baud != l->speed) {
		l->speed = baud;
		if (l->cfg.ops.speed)
			l->cfg.ops.speed(l->cfg.ops.ctx, baud);
	}
	l->unconfirmed = baud != l->cfg.baud;
	l->switched_at = l->last_rx;
}

static void fall_back(struct obex_link *l) {
	l->ipr = 0;
	switch_speed(l, l->cfg.baud);
}

static void confirmed(struct obex_link *l) {
	l->unconfirmed = 0;
}

static void input_at_speed(struct obex_link *l, uint32_t now_ms) {
	if (l->speed != l->cfg.baud && !l->unconfirmed) {
		l->unconfirmed = 1;
		l->switched_at = now_ms;
	}
}

static int printable(const char *s) {
	for (; *s; s++)
		if ((uint8_t)*s < 0x20 || (uint8_t)*s > 0x7E)
			return 0;
	return 1;
}

/* AT+IPR: "?", "=?", "=" (nothing changes) or "=<baud>", 0 for the start speed. */
static int ipr(struct obex_link *l, const char *arg) {
	char text[OBEX_LINE_MAX];
	uint32_t baud = 0;
	size_t len;

	if (!strcmp(arg, "?")) {
		snprintf(text, sizeof(text), "+IPR: %lu", (unsigned long)l->ipr);
		info(l, text);
		return 1;
	}
	if (!strcmp(arg, "=?")) {
		len = (size_t)snprintf(text, sizeof(text), "+IPR: (0");
		for (size_t i = 0; i < l->cfg.nspeeds && len < sizeof(text); i++)
			len += (size_t)snprintf(text + len, sizeof(text) - len, ",%lu",
			        (unsigned long)l->cfg.speeds[i]);
		if (len + 1 < sizeof(text))
			snprintf(text + len, sizeof(text) - len, ")");
		info(l, text);
		return 1;
	}
	if (arg[0] != '=')
		return 0;
	if (!arg[1])
		return 1;
	for (const char *p = arg + 1; *p; p++) {
		if (!isdigit((unsigned char)*p) || baud > 100000000)
			return 0;
		baud = baud * 10 + (uint32_t)(*p - '0');
	}
	if (baud && !offered(l, baud))
		return 0;
	l->ipr = baud;
	l->pending = baud ? baud : l->cfg.baud;
	return 1;
}

/* --- AT ----------------------------------------------------------------------------------------- */

static void info(struct obex_link *l, const char *text) {
	if (l->mode == OBEX_LINK_BFB) {
		char line[OBEX_LINE_MAX + 4];
		size_t len = (size_t)snprintf(line, sizeof(line), "\r\n%s\r\n", text);
		if (len >= sizeof(line))
			len = sizeof(line) - 1;
		for (size_t at = 0; at < len; at += BFB_FRAME_MAX)
			send_frame(l, BFB_CH_AT, (const uint8_t *)line + at,
			        len - at < BFB_FRAME_MAX ? len - at : BFB_FRAME_MAX);
		return;
	}
	if (l->verbose)
		outs(l, "\r\n");
	outs(l, text);
	outs(l, "\r\n");
}

static void result(struct obex_link *l, int ok) {
	if (l->quiet)
		return;
	if (l->verbose)
		outs(l, ok ? "\r\nOK\r\n" : "\r\nERROR\r\n");
	else
		outs(l, ok ? "0\r" : "4\r");
}

static void at_reset(struct obex_link *l) {
	l->echo = 1;
	l->quiet = 0;
	l->verbose = 1;
}

enum at_next { AT_OK, AT_ERROR, AT_RAW, AT_BFB };

/* An extended command: name (after its + or ^, upper case), then "?", "=?" or "=args". */
static enum at_next extended(struct obex_link *l, char prefix, const char *name, const char *arg) {
	const struct obex_ident *id = &l->cfg.ident;
	char text[64];
	int query = !strcmp(arg, "?"), test = !strcmp(arg, "=?"), set = arg[0] == '=' && !test;

	if (prefix == '+') {
		const char *answer = NULL;
		if (!strcmp(name, "CGMI") || !strcmp(name, "GMI"))
			answer = id->manufacturer;
		else if (!strcmp(name, "CGMM") || !strcmp(name, "GMM"))
			answer = id->model;
		else if (!strcmp(name, "CGMR") || !strcmp(name, "GMR"))
			answer = id->revision;
		else if (!strcmp(name, "CGSN") || !strcmp(name, "GSN")) {
			if (!id->serial)
				return AT_ERROR;
			answer = id->serial;
		} else if (!strcmp(name, "CMEE")) {
			if (query)
				info(l, "+CMEE: 0");
			else if (test)
				info(l, "+CMEE: (0-2)");
			return AT_OK;
		} else if (!strcmp(name, "CSCS")) {
			if (query)
				info(l, "+CSCS: \"GSM\"");
			else if (test)
				info(l, "+CSCS: (\"GSM\",\"UCS2\")");
			return AT_OK;
		} else if (!strcmp(name, "IPR"))
			return ipr(l, arg) ? AT_OK : AT_ERROR;
		else
			return AT_ERROR;
		if (test)
			return AT_OK;
		if (arg[0] || !answer)
			return AT_ERROR;
		info(l, answer);
		return AT_OK;
	}
	if (!strcmp(name, "SQWE") || !strcmp(name, "SBFB")) {
		int sqwe = name[1] == 'Q';
		if (query) {
			snprintf(text, sizeof(text), "^%s: %d", name, sqwe ? l->sqwe : 0);
			info(l, text);
			return AT_OK;
		}
		if (test) {
			snprintf(text, sizeof(text), "^%s: (0-3,5)", name);
			info(l, text);
			return AT_OK;
		}
		if (!set || arg[2])
			return AT_ERROR;
		switch (arg[1]) {
		case '0':
			/* The stock resets the port, its speed too, when this changes the mode (from 2 after
			   start or a cable change); from 0, after an escape, the speed stays. */
			if (sqwe && l->sqwe != 0) {
				l->sqwe = 0;
				l->ipr = 0;
				l->pending = l->cfg.baud;
			}
			return AT_OK;
		case '1':
			/* The stock firmware switches to BFC here, a service protocol FW89 does not speak;
			   AT^SBFB=1 gets OBEX in BFB frames, what the x55-era clients ask it for. */
			return sqwe ? AT_ERROR : AT_BFB;
		case '3':
			return sqwe ? AT_RAW : AT_ERROR;
		default:
			return AT_ERROR;
		}
	}
	if (!strcmp(name, "SIFS") && !arg[0]) {
		info(l, "^SIFS: WIRE");
		return AT_OK;
	}
	return AT_ERROR;
}

/* The commands after "AT". */
static enum at_next at_commands(struct obex_link *l, const char *p) {
	enum at_next next = AT_OK;

	while (*p) {
		char c = (char)toupper((unsigned char)*p);
		if (c == ' ' || c == ';') {
			p++;
			continue;
		}
		if (c == '+' || c == '^') {
			char name[16], arg[64];
			size_t n = 0, a = 0;
			p++;
			while (isalnum((unsigned char)*p) && n < sizeof(name) - 1)
				name[n++] = (char)toupper((unsigned char)*p++);
			name[n] = 0;
			while (*p && *p != ';' && a < sizeof(arg) - 1)
				arg[a++] = *p++;
			arg[a] = 0;
			while (a && arg[a - 1] == ' ')
				arg[--a] = 0;
			if (*p && *p != ';')
				return AT_ERROR;
			next = extended(l, c, name, arg);
			if (next != AT_OK)
				return next;
			continue;
		}
		if (c == '&') {
			if (!isalpha((unsigned char)p[1]))
				return AT_ERROR;
			if (toupper((unsigned char)p[1]) == 'F')
				at_reset(l);
			p += 2;
			while (isdigit((unsigned char)*p))
				p++;
			continue;
		}
		if (c == 'S') {
			/* S registers: taken and forgotten. */
			p++;
			while (isdigit((unsigned char)*p))
				p++;
			if (*p == '?')
				return AT_ERROR;
			if (*p == '=') {
				p++;
				while (isdigit((unsigned char)*p))
					p++;
			}
			continue;
		}
		if (strchr("EQVZIHLMX", c)) {
			int v = 0, digits = 0;
			p++;
			while (isdigit((unsigned char)*p)) {
				v = v * 10 + (*p++ - '0');
				digits++;
				if (digits > 3)
					return AT_ERROR;
			}
			switch (c) {
			case 'E': if (v > 1) return AT_ERROR; l->echo = v; break;
			case 'Q': if (v > 1) return AT_ERROR; l->quiet = v; break;
			case 'V': if (v > 1) return AT_ERROR; l->verbose = v; break;
			case 'Z': at_reset(l); break;
			case 'I': info(l, l->cfg.ident.model ? l->cfg.ident.model : ""); break;
			default: break;
			}
			continue;
		}
		return AT_ERROR;
	}
	return next;
}

static void reset_line(struct obex_link *l) {
	l->line_len = 0;
	l->line_over = l->after_cr = l->esc = 0;
}

static void enter(struct obex_link *l, enum obex_link_mode mode) {
	l->mode = mode;
	l->got = l->need = 0;
	l->dropping = 0;
	l->esc_count = 0;
	bfb_frame_rx_init(&l->frame);
	bfb_packet_rx_init(&l->packet, l->rx, l->rx_cap);
	l->rx_seq = -1;
	l->tx_seq = 0;
	l->tx_first = 1;
	l->tx_pending = 0;
	if (mode == OBEX_LINK_AT) {
		obex_server_reset(l->cfg.server);
		reset_line(l);
	}
	if (l->cfg.ops.data_mode)
		l->cfg.ops.data_mode(l->cfg.ops.ctx, mode != OBEX_LINK_AT);
}

/* A whole AT command line: its answer, and the switch it asks for. */
static void at_line(struct obex_link *l, const char *cmd) {
	enum at_next next;
	uint32_t was = l->ipr;

	confirmed(l);
	l->pending = 0;
	next = at_commands(l, cmd + 2);
	l->at_count++;
	result(l, next != AT_ERROR);
	if (next == AT_ERROR)
		l->ipr = was;
	else if (l->pending)
		switch_speed(l, l->pending);
	l->pending = 0;
	if (next == AT_RAW) {
		l->sqwe = 3;
		enter(l, OBEX_LINK_RAW);
	} else if (next == AT_BFB)
		enter(l, OBEX_LINK_BFB);
}

/* The start of an AT command in a line: after any bytes that are not letters or digits, such as
   the "+++" or the binary probes a PC tool leaves before its first command. */
static const char *after_noise(const char *line) {
	while (*line && !isalnum((unsigned char)*line))
		line++;
	return line;
}

static const char *at_start(const char *line) {
	line = after_noise(line);
	return (line[0] == 'A' || line[0] == 'a') && (line[1] == 'T' || line[1] == 't') ? line : NULL;
}

enum obex_at_preview obex_link_at_coming(const struct obex_link *l, const uint8_t *p, size_t n) {
	char line[OBEX_LINE_MAX + 1];
	size_t len = l->line_len, i;

	if (l->mode != OBEX_LINK_AT || l->line_over)
		return OBEX_AT_NONE;
	memcpy(line, l->line, len);
	for (i = 0; i < n; i++) {
		uint8_t c = p[i];
		if (c == '\r' || c == '\n')
			break;
		if (c == 0x08 || c == 0x7F) {
			if (len)
				len--;
		} else if ((c >= 0x20 || c == '\t') && len < OBEX_LINE_MAX) {
			line[len++] = (char)c;
		}
	}
	line[len] = 0;
	if (at_start(line))
		return OBEX_AT_COMMAND;
	const char *start = after_noise(line);
	if (n && i == n && (*start == 'A' || *start == 'a') && !start[1])
		return OBEX_AT_PREFIX;
	return OBEX_AT_NONE;
}

/* Erases the typed line on the terminal and puts text in its place. */
static void replace_line(struct obex_link *l, const char *text) {
	while (l->line_len) {
		uint8_t gone = (uint8_t)l->line[--l->line_len];
		if (l->echo && gone >= 0x20 && gone < 0x7F)
			outs(l, "\b \b");
	}
	l->line_over = 0;
	for (; *text && l->line_len < OBEX_LINE_MAX; text++) {
		l->line[l->line_len++] = *text;
		if (l->echo && (uint8_t)*text >= 0x20 && (uint8_t)*text < 0x7F)
			out(l, text, 1);
	}
}

/* One byte in AT mode; 1 when a line that is not AT ended (it is in l->line). */
static int at_byte(struct obex_link *l, uint8_t c) {
	if (c == '\r' || c == '\n') {
		const char *cmd;
		if (c == '\n' && l->after_cr) {
			l->after_cr = 0;
			return 0;
		}
		l->after_cr = c == '\r';
		if (l->echo)
			outs(l, "\r");
		l->line[l->line_len] = 0;
		l->line_len = 0;
		if (l->line_over) {
			l->line_over = 0;
			if (l->echo)
				outs(l, "\n");
			return 0;
		}
		if ((cmd = at_start(l->line)) != NULL) {
			at_line(l, cmd);
			return 0;
		}
		if (l->echo)
			outs(l, "\n");
		for (const char *p = l->line; *p; p++)
			if (*p != ' ' && *p != '\t') {
				memcpy(l->prev, l->line, sizeof(l->prev));
				return 1;
			}
		return 0;
	}
	l->after_cr = 0;
	if (l->esc == 1) {
		l->esc = c == '[' || c == 'O' ? 2 : 0;
		if (l->esc)
			return 0;
	} else if (l->esc == 2) {
		if (c >= 0x40 && c <= 0x7E) {
			l->esc = 0;
			if (c == 'A' || c == 'B')
				replace_line(l, c == 'A' ? l->prev : "");
		}
		return 0;
	}
	if (c == 0x1B) {
		l->esc = 1;
		return 0;
	}
	if (c == 0x03) {
		l->line_len = 0;
		l->line_over = 0;
		if (l->echo)
			outs(l, "^C\r\n");
		return 0;
	}
	if (c == 0x08 || c == 0x7F) {
		if (l->line_len) {
			uint8_t gone = (uint8_t)l->line[--l->line_len];
			if (l->echo && gone >= 0x20 && gone < 0x7F)
				outs(l, "\b \b");
		}
		return 0;
	}
	if (c < 0x20 && c != '\t')
		return 0;
	if (l->line_len >= OBEX_LINE_MAX) {
		l->line_over = 1;
		return 0;
	}
	l->line[l->line_len++] = (char)c;
	/* Binary bytes are kept for the line but not echoed: a PC tool's probe in front of its first
	   command (obexftp's "FF 00 08 CB ATZ") must get back "ATZ\r", as from the stock firmware. */
	if (l->echo && c >= 0x20 && c < 0x7F)
		out(l, &c, 1);
	return 0;
}

/* --- raw OBEX ----------------------------------------------------------------------------------- */

static void respond(struct obex_link *l, const uint8_t *req, size_t n) {
	size_t len = obex_server_request(l->cfg.server, req, n, l->rsp, l->rsp_cap);

	/* Noise at a wrong speed can make up a packet, hardly one the server can read: not a request
	   it calls bad or doesn't implement. */
	if (len >= 3 && l->rsp[0] != OBEX_RSP_BAD_REQUEST && l->rsp[0] != OBEX_RSP_NOT_IMPLEMENTED)
		confirmed(l);
	if (l->mode == OBEX_LINK_RAW) {
		out(l, l->rsp, len);
		return;
	}
	l->tx_len = bfb_encode_packet(l->tx_first ? BFB_PACKET_FIRST : BFB_PACKET_NEXT, l->tx_seq, l->rsp, len,
	                              l->tx, l->tx_cap);
	l->tx_first = 0;
	l->tx_seq++;
	out(l, l->tx, l->tx_len);
	l->tx_pending = l->tx_len > 0;
	l->tx_tries = 0; /* the next poll starts the acknowledgement's time: the request may have taken long */
}

/* A request's first byte: the final bit, or a PUT or GET with more to come. A line that was cut or
   held low reads as 00. */
static int starts_request(uint8_t c) {
	return c == OBEX_OP_ABORT || (c & 0x7F) == OBEX_OP_PUT || (c & 0x7F) == OBEX_OP_GET ||
	       (c >= 0x80 && c <= 0x87);
}

/* A client opens a session after a pause, and with all of its request at once: what the link holds
   from before the pause was noise, or a client that left. */
#define REOPEN_MS 200

static int reopens(const struct obex_link *l, uint8_t c, uint32_t quiet) {
	return l->got && !l->cfg.server->connected && quiet >= REOPEN_MS &&
	       (c == OBEX_OP_CONNECT || c == OBEX_OP_DISCONNECT || c == OBEX_OP_ABORT);
}

static void raw_byte(struct obex_link *l, uint8_t c) {
	if (l->dropping) {
		if (++l->got == l->need) {
			uint8_t rsp[3] = {OBEX_RSP_TOO_LARGE, 0, 3};
			out(l, rsp, sizeof(rsp));
			l->got = l->need = 0;
			l->dropping = 0;
		}
		return;
	}
	/* Bytes that start no request are skipped: an AT command sent into OBEX mode, a stray echo. */
	if (l->got == 0 && !starts_request(c))
		return;
	l->rx[l->got++] = c;
	if (l->got < 3)
		return;
	if (l->got == 3) {
		l->need = obex_packet_length(l->rx, 3);
		if (l->need < 3) {
			/* No packet is that short: the first byte was noise. */
			l->rx[0] = l->rx[1];
			l->rx[1] = l->rx[2];
			l->got = 2;
			return;
		}
		if (l->need > l->rx_cap) {
			l->dropping = 1;
			return;
		}
	}
	if (l->got == l->need) {
		respond(l, l->rx, l->need);
		l->got = l->need = 0;
	}
}

/* --- BFB ---------------------------------------------------------------------------------------- */

static void send_frame(struct obex_link *l, uint8_t ch, const uint8_t *p, size_t n) {
	uint8_t f[3 + BFB_FRAME_MAX];
	size_t len = bfb_encode_frame(ch, p, n, f, sizeof(f));
	out(l, f, len);
}

static void bfb_at(struct obex_link *l, const uint8_t *p, size_t n) {
	static const uint8_t ok[] = "\r\nOK\r\n";
	char cmd[BFB_FRAME_MAX + 1];
	size_t len = 0;

	for (size_t i = 0; i < n; i++)
		if (p[i] != '\r' && p[i] != '\n')
			cmd[len++] = (char)p[i];
	cmd[len] = 0;
	if (!strcasecmp(cmd, "at^sbfb=0")) {
		send_frame(l, BFB_CH_AT, ok, sizeof(ok) - 1);
		enter(l, OBEX_LINK_AT);
		fall_back(l);
		return;
	}
	l->pending = 0;
	const char *at = at_start(cmd);
	if (at && at_commands(l, at + 2) == AT_OK) {
		send_frame(l, BFB_CH_AT, ok, sizeof(ok) - 1);
		if (l->pending)
			switch_speed(l, l->pending);
		l->pending = 0;
		return;
	}
	l->pending = 0;
	send_frame(l, BFB_CH_AT, (const uint8_t *)"\r\nERROR\r\n", 9);
}

/* "C0 <decimal baud> <3-byte check>". The codes node-sie-serial sends for 230400 and 460800 are
   230000 and 460000: a code within 1 % of an offered speed asks for that speed. The
   acknowledgement repeats the request after its opcode, as node-sie-serial checks; a refusal is the
   opcode alone. */
static void bfb_speed(struct obex_link *l, const uint8_t *p, uint8_t n) {
	uint8_t f[BFB_FRAME_MAX];
	uint32_t code = 0, baud = 0;

	for (uint8_t i = 1; i < n && isdigit(p[i]) && code < 100000000; i++)
		code = code * 10 + (uint32_t)(p[i] - '0');
	for (size_t i = 0; i <= l->cfg.nspeeds; i++) {
		uint32_t s = i < l->cfg.nspeeds ? l->cfg.speeds[i] : l->cfg.baud;
		if (code && (code > s ? code - s : s - code) <= s / 100)
			baud = s;
	}
	if (!baud) {
		f[0] = BFB_SPEED_REFUSED;
		send_frame(l, BFB_CH_CONFIG, f, 1);
		return;
	}
	f[0] = BFB_SPEED_ACK;
	memcpy(f + 1, p + 1, (size_t)n - 1);
	send_frame(l, BFB_CH_CONFIG, f, n);
	l->ipr = baud == l->cfg.baud ? 0 : baud;
	switch_speed(l, baud);
}

static void bfb_frame(struct obex_link *l, uint8_t ch, const uint8_t *p, uint8_t n) {
	confirmed(l);
	switch (ch) {
	case BFB_CH_CORE:
		if (n >= 1 && p[0] == BFB_CORE_PING) {
			uint8_t ack[2] = {BFB_CORE_PING, BFB_CORE_PING_ACK};
			send_frame(l, BFB_CH_CORE, ack, sizeof(ack));
		}
		return;
	case BFB_CH_CONFIG:
		if (n >= 2 && p[0] == BFB_SPEED)
			bfb_speed(l, p, n);
		return;
	case BFB_CH_AT:
		bfb_at(l, p, n);
		return;
	case BFB_CH_DATA:
		switch (bfb_packet_rx_frame(&l->packet, p, n)) {
		case BFB_PKT_ACK:
			l->tx_pending = 0;
			return;
		case BFB_PKT_DONE: {
			static const uint8_t ack[2] = {0x01, 0xFE};
			size_t len = (size_t)l->rx[3] << 8 | l->rx[4];
			send_frame(l, BFB_CH_DATA, ack, sizeof(ack));
			/* A resend of the last packet, whose acknowledgement got lost: not run twice. */
			if (l->rx[2] == l->rx_seq)
				return;
			l->rx_seq = l->rx[2];
			/* A new request acknowledges the last answer too. */
			l->tx_pending = 0;
			respond(l, l->rx + 5, len);
			return;
		}
		default:
			return;
		}
	default:
		return;
	}
}

/* --- the link ----------------------------------------------------------------------------------- */

int obex_link_init(struct obex_link *l, const struct obex_link_config *cfg) {
	size_t max = cfg->server->cfg.max_packet;

	memset(l, 0, sizeof(*l));
	l->cfg = *cfg;
	if (!l->cfg.guard_ms)
		l->cfg.guard_ms = 1000;
	if (!l->cfg.stall_ms)
		l->cfg.stall_ms = 5000;
	if (!l->cfg.ack_ms)
		l->cfg.ack_ms = 1000;
	if (!l->cfg.confirm_ms)
		l->cfg.confirm_ms = 3000;
	l->speed = l->cfg.baud;
	l->rx_cap = max + BFB_PACKET_OVERHEAD;
	l->rsp_cap = max;
	l->tx_cap = bfb_encoded_size(max);
	l->rx = malloc(l->rx_cap);
	l->rsp = malloc(l->rsp_cap);
	l->tx = malloc(l->tx_cap);
	if (!l->rx || !l->rsp || !l->tx) {
		obex_link_free(l);
		return -1;
	}
	at_reset(l);
	l->sqwe = SQWE_IDLE;
	l->mode = OBEX_LINK_AT;
	l->rx_seq = -1;
	bfb_frame_rx_init(&l->frame);
	return 0;
}

void obex_link_free(struct obex_link *l) {
	free(l->rx);
	free(l->rsp);
	free(l->tx);
	l->rx = l->rsp = l->tx = NULL;
}

size_t obex_link_input(struct obex_link *l, const uint8_t *p, size_t n, uint32_t now_ms, const char **line) {
	size_t i;

	*line = NULL;
	for (i = 0; i < n; i++) {
		uint8_t c = p[i];
		uint32_t quiet = now_ms - l->last_rx;

		input_at_speed(l, now_ms);
		l->last_rx = now_ms;
		switch (l->mode) {
		case OBEX_LINK_AT:
			if (at_byte(l, c)) {
				if (printable(l->line))
					confirmed(l);
				*line = l->line;
				return i + 1;
			}
			break;
		case OBEX_LINK_RAW:
			/* "+++" after a second of silence is held back until it is clear whether the second
			   after it is silent too (the escape) or not (OBEX data, fed on). */
			if (c == '+' && l->esc_count < 3 && (l->esc_count > 0 || quiet >= l->cfg.guard_ms)) {
				l->esc_count++;
				break;
			}
			/* Without a session a letter starts no request but a console line: a client that
			   left without the escape (no DTR, as on a pty) leaves the console usable. */
			if (!l->esc_count && !l->got && !l->dropping && !l->cfg.server->connected &&
			    ((c | 0x20) >= 'a' && (c | 0x20) <= 'z')) {
				enter(l, OBEX_LINK_AT);
				if (at_byte(l, c)) {
					if (printable(l->line))
						confirmed(l);
					*line = l->line;
					return i + 1;
				}
				break;
			}
			while (l->esc_count) {
				l->esc_count--;
				raw_byte(l, '+');
			}
			if (reopens(l, c, quiet)) {
				l->got = l->need = 0;
				l->dropping = 0;
			}
			raw_byte(l, c);
			break;
		case OBEX_LINK_BFB: {
			uint8_t ch, len;
			const uint8_t *payload;
			if (bfb_frame_rx_byte(&l->frame, c, &ch, &payload, &len))
				bfb_frame(l, ch, payload, len);
			break;
		}
		}
	}
	return i;
}

static int mode_poll(struct obex_link *l, uint32_t now_ms);

/* How long input may take to make sense: longer while a request arrives, by the time its length
   takes at this speed. A length over the link's limit gets none: at a wrong speed it is noise. */
static uint32_t confirm_time(const struct obex_link *l) {
	uint32_t ms = l->cfg.confirm_ms;

	if (l->mode == OBEX_LINK_RAW && l->need && !l->dropping)
		ms += (uint32_t)l->need * 10000u / l->speed;
	return ms;
}

int obex_link_poll(struct obex_link *l, uint32_t now_ms) {
	int wait = mode_poll(l, now_ms);

	if (l->unconfirmed) {
		uint32_t since = now_ms - l->switched_at, limit = confirm_time(l);
		if (since >= limit) {
			fall_back(l);
			return wait;
		}
		if (wait < 0 || limit - since < (uint32_t)wait)
			wait = (int)(limit - since);
	}
	return wait;
}

void obex_link_unplugged(struct obex_link *l) {
	if (l->mode != OBEX_LINK_AT)
		enter(l, OBEX_LINK_AT);
	else
		reset_line(l);
	/* As the stock after a cable change: mode 2, the speed back to the start one. */
	l->sqwe = SQWE_IDLE;
	fall_back(l);
}

static int mode_poll(struct obex_link *l, uint32_t now_ms) {
	uint32_t quiet = now_ms - l->last_rx;

	switch (l->mode) {
	case OBEX_LINK_AT:
		return -1;
	case OBEX_LINK_RAW:
		if (l->esc_count == 3) {
			if (quiet >= l->cfg.guard_ms) {
				/* The stock: AT^SQWE? 0 and the start speed after the escape. */
				enter(l, OBEX_LINK_AT);
				l->sqwe = 0;
				fall_back(l);
				return -1;
			}
			return (int)(l->cfg.guard_ms - quiet);
		}
		if (l->esc_count || l->got) {
			if (quiet >= l->cfg.stall_ms) {
				l->esc_count = 0;
				l->got = l->need = 0;
				l->dropping = 0;
				return -1;
			}
			return (int)(l->cfg.stall_ms - quiet);
		}
		return -1;
	case OBEX_LINK_BFB:
		if (!l->tx_pending)
			return -1;
		if (!l->tx_tries) {
			l->tx_tries = 1;
			l->tx_sent = now_ms;
		}
		if (now_ms - l->tx_sent >= l->cfg.ack_ms) {
			if (l->tx_tries >= BFB_RESENDS) {
				l->tx_pending = 0;
				return -1;
			}
			out(l, l->tx, l->tx_len);
			l->tx_tries++;
			l->tx_sent = now_ms;
		}
		return (int)(l->cfg.ack_ms - (now_ms - l->tx_sent));
	}
	return -1;
}
