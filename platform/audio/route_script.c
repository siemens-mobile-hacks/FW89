/* SPDX-License-Identifier: MIT */
/*
 * The stock audio-routing script's interpreter and executor, from doc/hw/audio-scripts.md (facts
 * 6-21 for the format and the opcodes, 14 and 16 for the request state and the ASP dry run).
 * tools/audio_scripts.py implements the same facts; test/host/tools/test_route_script.py runs
 * both on the owner's fullflash and requires the same PMIC writes and DSP commands.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "bluetooth_gain.h"
#include "route_script.h"

#define OP_NOCMD     0x00u
#define OP_AMP_GAIN  0x11u
#define OP_PP_AMP    0x12u
#define OP_CLICK     0x13u
#define OP_SWIT_MUX  0x14u
#define OP_ADC_SR    0x15u
#define OP_DAC_SR    0x16u
#define OP_MONO      0x19u
#define OP_STEREO    0x1Au
#define OP_SET_VOLT  0x1Du
#define OP_STORE21   0x21u
#define OP_STORE23   0x23u
#define OP_2S        0x25u
#define OP_SCALING   0x29u
#define OP_JTAB      0x2Bu
#define OP_WAIT      0x30u
#define OP_EXT_LSMIC 0x31u
#define OP_EXIT      0x32u
#define OP_JTAB_RST  0x33u
#define OP_EXT_LS    0x34u
#define OP_EXT_MIC   0x35u
#define OP_BANK      0x36u
#define OP_ASP       0x37u
#define OP_NOP39     0x39u /* the CX75's and M75's */
#define OP_CALL_TPL  0x3Eu
#define OP_CALL      0x3Fu

#define SGOLD_MASK 0x0602u
/* The header that tools/sgold/routes.py leaves of a branch no request of FW89's needs. */
#define LEFT_OUT 0x03FFu

#define MAX_ARGS 64u /* argc is 6 bits */

#define DSP_JTAB 43u
#define DSP_2S   37u
#define DSP_AFE  52u

/* Every PMIC register FW89 lets the script write: the audio block. */
#define REG_GAIN_0    0x40u
#define REG_GAIN_1    0x41u
#define REG_MONO      0x42u
#define REG_STEREO    0x43u
#define REG_GAIN_2    0x44u
#define REG_GAIN_3    0x45u
#define REG_CLICK     0x46u
#define REG_PP_1      0x48u
#define REG_SWIT_1    0x49u
#define REG_PP_ROUTE1 0x4Au
#define REG_PP_2      0x4Cu
#define REG_SWIT_2    0x4Du
#define REG_PP_ROUTE2 0x4Eu
#define REG_SWIT_4    0x4Fu
#define REG_GAIN_4_5  0x50u
#define REG_GAIN_6    0x51u
#define REG_GAIN_7_8  0x53u
#define REG_GAIN_9    0x54u
#define REG_SWIT_5    0x55u
#define REG_SWIT_3    0x57u
#define REG_RATE      0x59u
#define SUPPLY_VLPREG 0x12u
#define VLPREG_BIT    0x40u
#define VOTE_BIT      0x04u

struct cmd {
	uint16_t pos;
	uint8_t op;
	bool packed, absolute;
	uint8_t argc;
	uint16_t size; /* words, the command word included */
	uint16_t target;
};

/* A plain command: opcode, DSP command, pipe, words sent (fact 20). */
static const struct {
	uint8_t op, id, pipe, n;
} plain[] = {
        {0x22, 25, 2, 7},
        {0x24, 36, 1, 3},
        {0x28, 40, 1, 4},
        {0x29, 41, 1, 2},
        {0x2A, 42, 1, 1},
        {0x2C, 44, 1, 14},
        {0x2D, 45, 2, 4},
        {0x2E, 50, 2, 2},
        {0x2F, 49, 2, 4},
};

/* DConf2S words after the first two, by form (arg 1 & 0xF). */
static const uint8_t form_tail[8] = {9, 9, 18, 18, 18, 14, 14, 23};
static const uint8_t sgold_form_tail[4] = {9, 9, 18, 3};

static bool word(const struct rs_state *st, uint32_t i, uint16_t *v) {
	if (i >= st->s.n)
		return false;
	*v = st->s.w[i];
	return true;
}

static int bad(struct rs_state *st, const char *what, unsigned int a) {
	if (st->ops->note)
		st->ops->note(st->ctx, what, st->pos, a);
	return -EBADMSG;
}

/* The headers; SGOLD's older one, of the S66 and C6V, is a word shorter and has no volume entry. */
static const struct header {
	bool sgold;
	uint8_t words, scaling;
	uint8_t entries[RS_CHANGE - RS_ON + 1];
	struct {
		uint8_t at;
		uint16_t value;
	} format[4];
} headers[] = {
        {false, RS_HEADER_WORDS, 4, {RS_ON, RS_OFF, RS_JOIN, RS_LEAVE, RS_CHANGE},
                {{0x15, 2}, {0x16, 22}, {0x17, 1}, {0x18, 4}}},
        {true, 0x17, 4, {0x10, 0x11, 0, 0, 0x12},
                {{3, SGOLD_MASK}, {0x13, 3}, {0x15, 3}, {3, SGOLD_MASK}}},
        {true, 0x16, 3, {0x0F, 0x10}, {{2, SGOLD_MASK}, {0x11, 3}, {0x13, 3}, {0x14, 8}}},
};

static const struct header *find_header(const uint16_t *w, size_t n) {
	for (const struct header *h = headers; h < headers + sizeof(headers) / sizeof(headers[0]);
	        h++) {
		bool ok = n >= h->words && n <= 0x10000u;

		for (unsigned int i = 0; ok && i < 4; i++)
			ok = w[h->format[i].at] == h->format[i].value;
		for (unsigned int e = 0; ok && e < sizeof(h->entries); e++)
			ok = !h->entries[e] || (w[h->entries[e]] >= h->words && w[h->entries[e]] < n);
		if (ok)
			return h;
	}
	return NULL;
}

int rs_script_check(const uint16_t *w, size_t n) {
	return find_header(w, n) ? 0 : -EBADMSG;
}

void rs_init(struct rs_state *st, const uint16_t *w, size_t n, const struct rs_ops *ops, void *ctx,
        const uint8_t shadow[RS_PMIC_COUNT]) {
	const struct header *h = find_header(w, n);

	memset(st, 0, sizeof(*st));
	st->s.w = w;
	st->s.n = n;
	if (h) {
		st->sgold = h->sgold;
		st->selectors = h->sgold ? RS_SELECTORS : 15;
		st->scaling = h->scaling;
		memcpy(st->entries, h->entries, sizeof(st->entries));
	}
	st->ops = ops;
	st->ctx = ctx;
	memcpy(st->shadow, shadow, RS_PMIC_COUNT);
}

/* --- Decoding (facts 6-11) ------------------------------------------------------------------- */

static int decode(struct rs_state *st, uint32_t pos, struct cmd *c) {
	uint16_t w, tpl, m0, m1;

	if (!word(st, pos, &w))
		return bad(st, "position", pos);
	*c = (struct cmd){
	        .pos = (uint16_t)pos,
	        .op = (uint8_t)(w >> 9),
	        .packed = (w & 0x80) != 0,
	        .absolute = (w & 0x40) != 0,
	        .argc = (uint8_t)(w & 0x3F),
	};
	uint16_t nwords = c->packed ? (uint16_t)((c->argc + 1) / 2) : c->argc;

	if (c->op == OP_NOCMD) {
		c->size = 0;
	} else if (c->op == OP_CALL_TPL) {
		if (!word(st, pos + 1, &tpl) || !word(st, tpl, &m0) || !word(st, tpl + 1u, &m1))
			return bad(st, "template", pos);
		c->size = (uint16_t)(2 + __builtin_popcount((unsigned int)m0 | (unsigned int)m1 << 16));
	} else {
		c->size = (uint16_t)(nwords + 1);
		if (c->op == OP_CALL && !word(st, pos + 1, &c->target))
			return bad(st, "call", pos);
	}
	if (pos + c->size > st->s.n)
		return bad(st, "command length", pos);
	return 0;
}

/* CallFunT (fact 11): the template's command with the masked args taken from the call site. */
static int expand(struct rs_state *st, const struct cmd *c, uint8_t *op, uint8_t *argc,
        uint16_t raw[MAX_ARGS], size_t *nraw) {
	uint16_t tpl, hi16, lo16, tw, v;
	uint8_t over[32];
	unsigned int nover = 0;

	if (!word(st, c->pos + 1u, &tpl) || !word(st, tpl, &hi16) || !word(st, tpl + 1u, &lo16) ||
	        !word(st, tpl + 2u, &tw))
		return bad(st, "template", c->pos);
	uint32_t mask = lo16 | (uint32_t)hi16 << 16;

	for (unsigned int i = 0; i < 32; i++)
		if (mask >> i & 1u)
			over[nover++] = (uint8_t)i;
	*op = (uint8_t)(tw >> 9);
	*argc = (uint8_t)(tw & 0x3F);

	uint32_t fixed = tpl + 3u, call = c->pos + 2u;
	unsigned int k = 0, n = 0;

	if (!c->packed) {
		for (unsigned int i = 0; i < *argc; i++) {
			bool from_call = k < nover && over[k] == i;

			if (!word(st, from_call ? call : fixed, &v))
				return bad(st, "template args", c->pos);
			raw[n++] = v;
			if (from_call) {
				call++;
				k++;
			} else {
				fixed++;
			}
		}
	} else {
		for (unsigned int i = 0; i < *argc;) {
			bool from_call = k < nover && over[k] == i;
			uint16_t hi, lo;

			if (from_call)
				k++;
			if (!word(st, from_call ? call : fixed, &hi))
				return bad(st, "template args", c->pos);
			i++;
			from_call = k < nover && over[k] == i;
			if (!word(st, from_call ? call : fixed, &lo))
				return bad(st, "template args", c->pos);
			if (from_call) {
				call++;
				k++;
			} else {
				fixed++;
			}
			raw[n++] = (uint16_t)((hi & 0xFF00u) | (lo & 0xFFu));
			i++;
		}
	}
	*nraw = n;
	return 0;
}

/* The args as the executor gets them (fact 8); DConfJTab gets its count and its numbered header
 * first (fact 12). */
static size_t unpack(struct rs_state *st, uint8_t op, const uint16_t *raw, size_t nraw,
        uint8_t argc, bool packed, uint16_t a[MAX_ARGS + 1]) {
	size_t n = 0;

	if (op == OP_JTAB) {
		if (nraw == 0)
			return 0;
		uint16_t hdr = raw[0];

		if (!st->absolute) {
			unsigned int g = hdr >> 13;

			hdr = (uint16_t)(hdr + st->counters[g]);
			st->counters[g] = (uint16_t)(st->counters[g] + 0x100u);
		}
		a[n++] = argc;
		a[n++] = hdr;
		for (size_t i = 1; i < argc && i < nraw; i++)
			a[n++] = raw[i];
		return n;
	}
	if (packed) {
		for (size_t i = 0; i < nraw && n < argc; i++) {
			a[n++] = raw[i] >> 8;
			if (n < argc)
				a[n++] = raw[i] & 0xFFu;
		}
		return n;
	}
	for (size_t i = 0; i < nraw && i < argc; i++)
		a[n++] = raw[i];
	return n;
}

/* --- The executor (facts 15-21) -------------------------------------------------------------- */

static uint8_t sh(const struct rs_state *st, uint8_t reg) {
	return st->shadow[reg - RS_PMIC_FIRST];
}

static int pmic(struct rs_state *st, uint8_t reg, unsigned int value) {
	st->shadow[reg - RS_PMIC_FIRST] = (uint8_t)value;
	return st->ops->pmic(st->ctx, reg, (uint8_t)value);
}

static int dsp(struct rs_state *st, unsigned int pipe, unsigned int id, const uint16_t *a,
        size_t na, size_t n) {
	uint16_t words[RS_DSP_MAX];

	for (size_t i = 0; i < n; i++)
		words[i] = i < na ? a[i] : 0;
	return st->ops->dsp(st->ctx, pipe, (uint16_t)id, words, n);
}

#define NEED(k)                                   \
	do {                                          \
		if (na < (k))                             \
			return bad(st, "argument count", op); \
	} while (0)

/* PASIC's vote on bit 2 of MONO_CONTROL and STEREO_CONTROL (fact 51). */
static void vote(struct rs_state *st, uint8_t reg, uint8_t value) {
	const uint8_t other = sh(st, reg == REG_MONO ? REG_STEREO : REG_MONO);

	if ((value & VOTE_BIT) && !(sh(st, reg) & VOTE_BIT) && !(other & VOTE_BIT) && !st->voted) {
		st->voted = true;
		if (st->ops->vote)
			st->ops->vote(st->ctx, true);
	} else if (!(value & VOTE_BIT) && !(other & VOTE_BIT) && st->voted) {
		st->voted = false;
		if (st->ops->vote)
			st->ops->vote(st->ctx, false);
	}
}

static int amp_gain(struct rs_state *st, unsigned int path, unsigned int gain) {
	int ret;

	switch (path) {
		case 0:
			return pmic(st, REG_GAIN_0, gain);
		case 1:
			return pmic(st, REG_GAIN_1, gain);
		case 2:
			return pmic(st, REG_GAIN_2, (sh(st, REG_GAIN_2) & 0xC0u) | gain);
		case 3:
			return pmic(st, REG_GAIN_3, gain);
		case 4:
		case 5:
			return pmic(st, REG_GAIN_4_5, gain | (path == 4 ? 0x80u : 0));
		case 6:
			if ((ret = pmic(st, REG_GAIN_6, gain)) < 0 || !(sh(st, REG_GAIN_4_5) & 0x80u))
				return ret;
			return pmic(st, REG_GAIN_4_5, sh(st, REG_GAIN_4_5) & 0x7Fu);
		case 7:
		case 8:
			return pmic(st, REG_GAIN_7_8, gain | (path == 7 ? 0x80u : 0));
		case 9:
			if ((ret = pmic(st, REG_GAIN_9, gain | 0x80u)) < 0 || !(sh(st, REG_GAIN_7_8) & 0x80u))
				return ret;
			return pmic(st, REG_GAIN_7_8, sh(st, REG_GAIN_7_8) & 0x7Fu);
		default:
			return bad(st, "ASetAmpG path", path);
	}
}

static int push_pull(struct rs_state *st, unsigned int path, unsigned int on, unsigned int src) {
	if (path >= 0xA && path <= 0xD) {
		const uint8_t reg = path < 0xC ? REG_PP_1 : REG_PP_2;
		const bool high = path == 0xB || path == 0xD;
		unsigned int v = sh(st, reg);

		if (on == 1) {
			if (src > 8 || src % 2)
				return bad(st, "ACtrlPPAm source", src);
			const unsigned int nib = 8 + src / 2;

			v = high ? (v & 0x0Fu) | nib << 4 : (v & 0xF0u) | nib;
		} else {
			v &= high ? 0x7Fu : 0xF7u;
		}
		return pmic(st, reg, v);
	}
	if ((path == 0xE || path == 0xF) && src <= 8)
		return pmic(st, path == 0xE ? REG_PP_ROUTE1 : REG_PP_ROUTE2, src);
	return bad(st, "ACtrlPPAm path", path);
}

static int execute(struct rs_state *st, uint8_t op, const uint16_t *a, size_t na) {
	static const uint8_t direct[][2] = {
	        {0x17, 0x5A},
	        {0x18, 0x56},
	        {0x19, REG_MONO},
	        {0x1A, REG_STEREO},
	        {0x1B, 0x4B},
	        {0x1C, 0x52},
	        {0x1E, 0x5B},
	        {0x1F, 0x5C},
	};
	static const uint8_t mux[6] = {0, REG_SWIT_1, REG_SWIT_2, REG_SWIT_3, REG_SWIT_4, REG_SWIT_5};

	for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
		if (plain[i].op != op)
			continue;
		if (st->sgold) {
			/* Its 2D has eight words on pipe 1; 2E and 2F are errors there. */
			if (op == 0x2E || op == 0x2F)
				return bad(st, "opcode", op);
			return op == 0x2D ? dsp(st, 1, plain[i].id, a, na, 8)
			                  : dsp(st, plain[i].pipe, plain[i].id, a, na, plain[i].n);
		}
		uint16_t w[RS_DSP_MAX] = {0};

		for (size_t k = 0; k < plain[i].n && k < na; k++)
			w[k] = a[k];
		if (op == 0x2D || op == 0x2F)
			w[2] = 0;
		return dsp(st, plain[i].pipe, plain[i].id, w, plain[i].n, plain[i].n);
	}
	for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]); i++) {
		if (direct[i][0] != op)
			continue;
		NEED(1);
		if (op == OP_MONO || op == OP_STEREO)
			vote(st, direct[i][1], (uint8_t)a[0]);
		return pmic(st, direct[i][1], a[0] & 0xFFu);
	}
	switch (op) {
		case OP_AMP_GAIN:
			NEED(2);
			if (a[0] == 0 && a[1] != 0x39)
				return 0;
			return amp_gain(st, a[0], a[1] & 0xFFu);
		case OP_PP_AMP:
			NEED(3);
			return push_pull(st, a[0], a[1], a[2]);
		case OP_CLICK: {
			NEED(3);
			int ret = pmic(st, REG_GAIN_2, (sh(st, REG_GAIN_2) & 0x3Fu) | (a[0] & 3u) << 6);

			return ret < 0 ? ret : pmic(st, REG_CLICK, (a[2] & 0x1Fu) | (a[1] & 3u) << 5);
		}
		case OP_SWIT_MUX: {
			NEED(2);
			if (a[0] < 1 || a[0] > 5)
				return bad(st, "ASwitMux path", a[0]);
			unsigned int v = a[1] & 0xFFu;

			if (mux[a[0]] == REG_SWIT_2)
				v |= sh(st, REG_SWIT_2) & VLPREG_BIT;
			return pmic(st, mux[a[0]], v);
		}
		case OP_ADC_SR:
			NEED(1);
			return pmic(st, REG_RATE, (sh(st, REG_RATE) & 0xF0u) | (a[0] & 0xFu));
		case OP_DAC_SR:
			NEED(1);
			return pmic(st, REG_RATE, (sh(st, REG_RATE) & 0x0Fu) | (a[0] & 0xFu) << 4);
		case OP_SET_VOLT:
			NEED(2);
			/* Only supply 12 occurs in the scripts (fact 19). */
			if (a[0] != SUPPLY_VLPREG)
				return bad(st, "ASetVolt supply", a[0]);
			if (st->ops->supply)
				return st->ops->supply(st->ctx, a[1] != 0);
			return pmic(st, REG_SWIT_2,
			        a[1] ? sh(st, REG_SWIT_2) | VLPREG_BIT : sh(st, REG_SWIT_2) & ~VLPREG_BIT);
		case OP_2S:
			NEED(2);
			if (st->sgold) {
				if (a[1] >= sizeof(sgold_form_tail))
					return bad(st, "DConf2S form", a[1]);
				return dsp(st, 1, DSP_2S, a, na, 2u + sgold_form_tail[a[1]]);
			}
			if ((a[1] & 0xFu) >= sizeof(form_tail))
				return bad(st, "DConf2S form", a[1]);
			return dsp(st, 1, DSP_2S, a, na, 2u + form_tail[a[1] & 0xFu]);
		case OP_JTAB: {
			NEED(1);
			int count = a[0];

			if (st->jtab_negate)
				count = -count;
			st->jtab_negate = false;
			uint16_t w[RS_DSP_MAX];
			size_t n = 0, k = (size_t)(count < 0 ? -count : count);

			if (k + 1 > RS_DSP_MAX)
				return bad(st, "DConfJTab length", k);
			w[n++] = (uint16_t)count;
			for (size_t i = 1; i <= k && i < na; i++)
				w[n++] = a[i];
			return st->ops->dsp(st->ctx, 1, DSP_JTAB, w, n);
		}
		case 0x3A:
		case 0x3B:
		case 0x3C:
		case 0x3D: {
			NEED(2);
			if (st->sgold)
				return bad(st, "opcode", op);
			const uint16_t w[3] = {(uint16_t)(op - 0x3A + 3), a[0], a[1]};

			return st->ops->dsp(st->ctx, 1, DSP_AFE, w, 3);
		}
		case OP_STORE21:
		case OP_STORE23:
			if (st->ops->note)
				st->ops->note(st->ctx, op == OP_STORE21 ? "store21" : "store23", na ? a[0] : 0,
				        na > 2 ? a[2] : 0);
			return 0;
		case OP_WAIT:
			NEED(1);
			return st->ops->wait_ms(st->ctx, a[0]);
		case OP_EXT_LSMIC:
		case OP_EXT_LS:
		case OP_EXT_MIC:
			NEED(1);
			return st->ops->ext(st->ctx, op, a[0]);
		case OP_EXIT:
			if (st->ops->note)
				st->ops->note(st->ctx, "exit", st->pos, na ? a[0] : 0);
			return -ECANCELED;
		case OP_BANK:
		case OP_ASP:
		case OP_NOP39:
			return 0;
		default:
			return bad(st, "opcode", op);
	}
}

/* One decoded command of a branch: really (the request) or for the ASP dry run (fact 16), which
 * decodes every command, executes none and keeps opcode 37's argument. */
static int run_cmd(struct rs_state *st, const struct cmd *c) {
	uint16_t raw[MAX_ARGS], a[MAX_ARGS + 1];
	size_t nraw = 0, na;
	uint8_t op = c->op, argc = c->argc;
	int ret;

	st->pos = c->pos;
	if (op == OP_JTAB_RST) {
		uint16_t hdr;

		if (st->dry)
			return 0;
		if (!word(st, c->pos + 1u, &hdr))
			return bad(st, "JTabReset", 0);
		memset(st->counters, 0, 6 * sizeof(st->counters[0]));
		const uint16_t args[2] = {1, hdr};

		return execute(st, OP_JTAB, args, 2);
	}
	if (op == OP_CALL_TPL) {
		if ((ret = expand(st, c, &op, &argc, raw, &nraw)) < 0)
			return ret;
	} else {
		nraw = c->size - 1u;
		for (size_t i = 0; i < nraw; i++)
			raw[i] = st->s.w[c->pos + 1u + i];
	}
	na = unpack(st, op, raw, nraw, argc, c->packed, a);
	if (st->dry) {
		if (op == OP_ASP)
			st->asp_value = na ? a[0] : 0;
		return 0;
	}
	if (op == OP_SCALING) {
		const unsigned int set = st->scaling + (na && a[0] ? 6u : 0u);

		a[0] = st->s.w[set];
		a[1] = st->s.w[set + 1];
		na = 2;
	} else if (op == OP_JTAB && na > 1) {
		a[1] = (uint16_t)(a[1] + st->bank);
		if (st->absolute)
			st->jtab_negate = true;
	} else if (op == OP_BANK) {
		st->bank = na && a[0] == 1 ? 0x80u : 0;
	}
	return execute(st, op, a, na);
}

/* The branch the node's selector picks (facts 6-7): the position of its first command and the
 * command count. */
static int select_branch(struct rs_state *st, uint32_t node, const uint8_t sel[RS_SELECTORS],
        uint32_t *pos, unsigned int *count) {
	uint16_t w, h;

	st->pos = (uint16_t)node;
	if (!word(st, node, &w))
		return bad(st, "node", node);
	const unsigned int selector = w >> 9, branches = w & 0x3Fu;

	if (selector > st->selectors)
		return bad(st, "selector", selector);
	if (st->sgold && !st->dry && (selector == RS_SG_VOL_SPEECH || selector == RS_SG_VOL_PLAYER))
		st->volume_node = node;
	const unsigned int v = selector ? sel[selector - 1] : 0;

	if (v >= branches)
		return bad(st, "branch", v);
	uint32_t p = node + 1;

	for (unsigned int i = 0;; i++) {
		if (!word(st, p, &h))
			return bad(st, "branch header", p);
		const unsigned int n = h >> 10, size = n == 0 ? 1 : h & 0x3FFu;

		if (i == v) {
			if (h == LEFT_OUT)
				return bad(st, "branch left out", v);
			*pos = p + 1;
			*count = n;
			return 0;
		}
		if (size == 0)
			return bad(st, "branch length", p);
		p += size;
	}
}

/* Back to the callers whose branches are done (fact 10). */
static void unwind(struct rs_walk *k) {
	while (k->depth && k->done == k->count) {
		k->depth--;
		k->pos = k->stack[k->depth].pos;
		k->count = k->stack[k->depth].count;
		k->done = k->stack[k->depth].done;
	}
}

/*
 * Runs the walk in st->walk until the entry node's branch is done (0), a command fails (< 0) or
 * a wait suspends it (RS_SUSPEND: st->walk stays active and rs_resume() goes on after the wait).
 */
static int walk_on(struct rs_state *st) {
	struct rs_walk *k = &st->walk;
	int ret;

	for (;;) {
		if (k->selecting) {
			uint32_t pos;
			unsigned int count;

			if ((ret = select_branch(st, k->pos, k->sel, &pos, &count)) < 0)
				goto out;
			k->pos = pos;
			k->count = (uint8_t)count;
			k->done = 0;
			k->selecting = false;
			unwind(k);
		}
		while (k->done < k->count) {
			struct cmd c;

			if (++st->steps > RS_MAX_STEPS) {
				ret = bad(st, "runaway", st->steps);
				goto out;
			}
			if ((ret = decode(st, k->pos, &c)) < 0)
				goto out;
			k->done++;
			if (!st->dry)
				st->absolute = c.absolute;
			if (c.op == OP_CALL) {
				if (k->depth == RS_STACK) {
					ret = bad(st, "call depth", k->depth);
					goto out;
				}
				k->stack[k->depth++] = (struct rs_frame){k->pos + c.size, k->count, k->done};
				k->pos = c.target;
				k->selecting = true;
				break;
			}
			if (c.op != OP_NOCMD) {
				k->pos += c.size;
				ret = run_cmd(st, &c);
			} else {
				ret = 0;
			}
			unwind(k);
			if (ret == RS_SUSPEND)
				return ret;
			if (ret < 0)
				goto out;
		}
		if (!k->selecting) {
			ret = 0;
			goto out;
		}
	}
out:
	k->active = false;
	return ret;
}

static int walk(struct rs_state *st, uint32_t node, const uint8_t sel[RS_SELECTORS]) {
	struct rs_walk *k = &st->walk;

	memset(k, 0, sizeof(*k));
	memcpy(k->sel, sel, RS_SELECTORS);
	k->pos = node;
	k->selecting = true;
	k->active = true;
	st->steps = 0;
	return walk_on(st);
}

bool rs_suspended(const struct rs_state *st) {
	return st->walk.active;
}

int rs_resume(struct rs_state *st) {
	return st->walk.active ? walk_on(st) : 0;
}

/* fact 16: the device codes of fact 24 that take ASP 1. */
static bool asp_device(int device) {
	return device == 1 || device == 2 || device == 3 || device == 7 || device == 8;
}

int rs_request(struct rs_state *st, unsigned int entry, uint8_t sel[RS_SELECTORS], int device) {
	int ret;

	if (entry < RS_ON || entry > RS_CHANGE)
		return -EINVAL;
	const uint8_t at = st->entries[entry - RS_ON];
	const uint32_t node = at ? st->s.w[at] : entry == RS_CHANGE ? st->volume_node : 0;

	if (!node)
		return -EINVAL;
	if (st->walk.active)
		return -EBUSY;
	memset(st->counters, 0, 6 * sizeof(st->counters[0]));
	st->bank = 0;
	st->absolute = false;
	st->jtab_negate = false;
	if (entry != RS_CHANGE && !st->sgold) {
		uint8_t dry[RS_SELECTORS];

		memcpy(dry, sel, RS_SELECTORS);
		dry[RS_SEL_ASP - 1] = 2;
		st->asp_value = 0;
		st->dry = true;
		ret = walk(st, st->s.w[RS_CHANGE], dry);
		st->dry = false;
		if (ret < 0)
			return ret;
		if (st->asp_value > 1)
			return bad(st, "ASPVal", st->asp_value);
		const bool zero = st->asp_value == 0;

		if (device != RS_ASP_GIVEN)
			sel[RS_SEL_ASP - 1] = asp_device(device) ? 1 : zero && !st->asp_zero ? 2 : 0;
		st->asp_zero = zero;
	}
	return walk(st, node, sel);
}

int rs_simulate(const struct rs_state *st, unsigned int entry, uint8_t sel[RS_SELECTORS],
        int device, const struct rs_ops *ops, void *ctx) {
	struct rs_state copy = *st;

	copy.walk.active = false;
	copy.ops = ops;
	copy.ctx = ctx;
	return rs_request(&copy, entry, sel, device);
}

/* Wireless output has no analog volume stage. Interpret DSetVol as a
 * Q14 gain, never submit it to the speaker or the modem. */
static int wireless_volume(void *ctx, unsigned pipe, uint16_t id, const uint16_t *w, size_t n) {
	(void)pipe;
	if (id != 40 || n != 4 || w[0] > 0x4000)
		return -EBADMSG;
	*(uint16_t *)ctx = w[0] * 2u;
	return 0;
}

uint16_t audio_wireless_gain(unsigned level) {
	static const struct rs_ops ops = {.dsp = wireless_volume};
	static const uint8_t shadow[RS_PMIC_COUNT];
	struct rs_state st;
	uint8_t sel[RS_SELECTORS] = {0};
	uint16_t gain = 0;
	if (level > 20)
		return 0;
	sel[RS_SEL_VOLUME - 1] = level;
	rs_init(&st, wireless_gain_script, sizeof(wireless_gain_script) / 2, &ops, &gain, shadow);
	return rs_request(&st, RS_CHANGE, sel, RS_ASP_GIVEN) ? 0 : gain;
}
